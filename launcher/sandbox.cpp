#include "sandbox.h"

#include <aclapi.h>
#include <sddl.h>

#include <vector>

#include "box_core.h"
#include "common.h"

namespace kyubox {

namespace {

// Not in the headers at the loader's _WIN32_WINNT.
constexpr DWORD_PTR kAttrMitigation = 0x00020007;
constexpr DWORD_PTR kAttrSecurityCapabilities = 0x00020009;
struct Capabilities {   // SECURITY_CAPABILITIES
    PSID sid;
    SID_AND_ATTRIBUTES* list;
    DWORD count, reserved;
};
// An AppContainer has strict handle checks on, and the game's server waits on a closed handle when a player leaves: an
// ordinary process gets an error code there, a strict one dies. So: off, as outside the sandbox.
constexpr DWORD64 kStrictHandleChecksOff = 2ULL << 24;

std::string failed(const std::string& what) { return what + " failed (error " + std::to_string(GetLastError()) + ")"; }

template <typename F>
F userenv(const char* name) {
    static HMODULE u = LoadLibraryExW(L"userenv.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return u ? reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(u, name))) : nullptr;
}

std::wstring sid_text(PSID sid) {
    LPWSTR t = nullptr;
    if (!ConvertSidToStringSidW(sid, &t)) return {};
    std::wstring out = t;
    LocalFree(t);
    return out;
}

// One entry for the sandbox on `path` and everything under it, in place of any it had there.
bool set_access(const std::wstring& path, PSID sid, DWORD rights, ACCESS_MODE mode, std::string* error) {
    PACL old = nullptr, neu = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    std::wstring p = path;
    DWORD r = GetNamedSecurityInfoW(p.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &old, nullptr, &sd);
    if (r == ERROR_SUCCESS) {
        EXPLICIT_ACCESS_W e{};
        e.grfAccessPermissions = rights;
        e.grfAccessMode = mode;
        e.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
        e.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        e.Trustee.TrusteeType = TRUSTEE_IS_UNKNOWN;
        e.Trustee.ptstrName = (LPWSTR)sid;
        r = SetEntriesInAclW(1, &e, old, &neu);
        if (r == ERROR_SUCCESS) r = SetNamedSecurityInfoW(p.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, neu, nullptr);
    }
    if (neu) LocalFree(neu);
    if (sd) LocalFree(sd);
    if (r != ERROR_SUCCESS && error) *error = "cannot set permissions on " + kyubu::narrow(path) + " (error " + std::to_string(r) + ")";
    return r == ERROR_SUCCESS;
}

// A window station and desktop only this user and the sandbox can use: without one the sandbox can copy the screen.
bool own_desktop(PSID sid, std::wstring* name, HWINSTA* station, HDESK* desktop, std::string* error) {
    HANDLE token = nullptr;
    char user[256];
    DWORD got = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) || !GetTokenInformation(token, TokenUser, user, sizeof user, &got)) {
        *error = failed("reading the user");
        return false;
    }
    CloseHandle(token);
    const std::wstring sddl = L"D:(A;;GA;;;" + sid_text(((TOKEN_USER*)user)->User.Sid) + L")(A;;GA;;;" + sid_text(sid) + L")S:(ML;;NW;;;LW)";
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, FALSE};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sa.lpSecurityDescriptor, nullptr)) {
        *error = failed("making the window station's permissions");
        return false;
    }
    HWINSTA mine = GetProcessWindowStation();
    *station = CreateWindowStationW(nullptr, 0, WINSTA_ALL_ACCESS, &sa);
    *desktop = nullptr;
    if (*station && SetProcessWindowStation(*station)) {
        *desktop = CreateDesktopW(L"server", nullptr, nullptr, 0, GENERIC_ALL, &sa);
        SetProcessWindowStation(mine);
    }
    wchar_t station_name[128] = {};
    DWORD len = 0;
    const bool ok = *desktop && GetUserObjectInformationW(*station, UOI_NAME, station_name, sizeof station_name, &len);
    if (!ok) *error = failed("making a window station for the server");
    else *name = std::wstring(station_name) + L"\\server";
    LocalFree(sa.lpSecurityDescriptor);
    return ok;
}

// Only what the server needs: the player's own variables (names, paths, keys a program keeps there) stay outside.
std::wstring environment(const std::wstring& folder, const std::wstring& extra) {
    std::wstring out;
    const std::wstring tmp = folder + L"\\kyubu\\tmp";
    auto add = [&](const std::wstring& name, const std::wstring& value) {
        out += name + L"=" + value;
        out.push_back(L'\0');
    };
    auto pass = [&](const wchar_t* name) {
        wchar_t v[1024];
        const DWORD n = GetEnvironmentVariableW(name, v, 1024);
        if (n && n < 1024) add(name, v);
    };
    wchar_t windows[MAX_PATH] = {};
    GetWindowsDirectoryW(windows, MAX_PATH);
    // sorted by name, as Windows wants a block
    add(L"KYUBU_BOX", extra);
    pass(L"LOCALAPPDATA");   // Windows needs it to start a sandbox, and puts the sandbox's own folder in its place
    pass(L"NUMBER_OF_PROCESSORS");
    add(L"PATH", std::wstring(windows) + L"\\System32;" + windows);
    pass(L"PROCESSOR_ARCHITECTURE");
    pass(L"SystemDrive");
    add(L"SystemRoot", windows);
    add(L"TEMP", tmp);
    add(L"TMP", tmp);
    add(L"windir", windows);
    out.push_back(L'\0');
    return out;
}

void close(HANDLE& h) {
    if (h) CloseHandle(h);
    h = nullptr;
}

}  // namespace

PSID sandbox_sid(const std::wstring& name, std::string* error) {
    using Create = HRESULT(WINAPI*)(PCWSTR, PCWSTR, PCWSTR, PSID_AND_ATTRIBUTES, DWORD, PSID*);
    using Derive = HRESULT(WINAPI*)(PCWSTR, PSID*);
    auto create = userenv<Create>("CreateAppContainerProfile");
    auto derive = userenv<Derive>("DeriveAppContainerSidFromAppContainerName");
    if (!create || !derive) {
        *error = "this Windows has no AppContainer (Windows 8 or newer is needed)";
        return nullptr;
    }
    PSID sid = nullptr;
    HRESULT hr = create(name.c_str(), name.c_str(), L"Sandbox of a Kyubu server", nullptr, 0, &sid);
    if (hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) hr = derive(name.c_str(), &sid);
    if (FAILED(hr)) {
        *error = "cannot make the sandbox's profile (0x" + std::to_string((unsigned long)hr) + ")";
        return nullptr;
    }
    return sid;
}

void sandbox_forget(const std::wstring& name) {
    using Delete = HRESULT(WINAPI*)(PCWSTR);
    if (auto del = userenv<Delete>("DeleteAppContainerProfile")) del(name.c_str());
}

bool sandbox_allow(const std::wstring& folder, PSID sid, std::string* error) {
    if (!set_access(folder, sid, FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, SET_ACCESS, error)) return false;
    for (auto& w : kWritable) {
        const std::wstring dir = folder + L"\\" + w;
        if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
            *error = failed("making " + kyubu::narrow(dir));
            return false;
        }
        if (!set_access(dir, sid, FILE_GENERIC_READ | FILE_GENERIC_WRITE | FILE_GENERIC_EXECUTE | DELETE, SET_ACCESS, error)) return false;
    }
    for (auto& w : kWritableFiles) {
        const std::wstring file = folder + L"\\" + w;
        HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_NEW, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        else if (GetLastError() != ERROR_FILE_EXISTS) {
            *error = failed("making " + kyubu::narrow(file));
            return false;
        }
        if (!set_access(file, sid, FILE_GENERIC_READ | FILE_GENERIC_WRITE, SET_ACCESS, error)) return false;
    }
    return true;
}

bool sandbox_revoke(const std::wstring& folder, PSID sid, std::string* error) {
    bool ok = set_access(folder, sid, 0, REVOKE_ACCESS, error);
    for (auto& w : kWritable) {
        const std::wstring dir = folder + L"\\" + w;
        if (GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES) ok = set_access(dir, sid, 0, REVOKE_ACCESS, error) && ok;
    }
    for (auto& w : kWritableFiles) {
        const std::wstring file = folder + L"\\" + w;
        if (GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES) ok = set_access(file, sid, 0, REVOKE_ACCESS, error) && ok;
    }
    return ok;
}

bool sandbox_start(const std::wstring& folder, PSID sid, Child* child, std::string* error) {
    *child = Child{};
    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    HANDLE in_r = nullptr, out_w = nullptr, conn_r = nullptr, msg_w = nullptr;
    std::vector<char> attributes;
    LPPROC_THREAD_ATTRIBUTE_LIST list = nullptr;
    auto done = [&](bool ok) {
        close(in_r);   // the server's ends: it has its own copies now
        close(out_w);
        close(conn_r);
        close(msg_w);
        if (list) DeleteProcThreadAttributeList(list);
        if (!ok) sandbox_close(child);
        return ok;
    };

    if (!CreatePipe(&in_r, &child->input, &inherit, 0) || !CreatePipe(&child->output, &out_w, &inherit, 0) ||
        !CreatePipe(&conn_r, &child->connections, &inherit, 0) || !CreatePipe(&child->messages, &msg_w, &inherit, 0)) {
        *error = failed("making the pipes");
        return done(false);
    }
    for (HANDLE h : {child->input, child->output, child->connections, child->messages}) SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0);

    std::wstring desktop;
    if (!own_desktop(sid, &desktop, &child->station, &child->desktop, error)) return done(false);

    Capabilities caps{sid, nullptr, 0, 0};   // no capability: it cannot connect out, not even to the router
    DWORD64 mitigation = kStrictHandleChecksOff;
    HANDLE handles[] = {in_r, out_w, conn_r, msg_w};   // nothing else of the launcher's goes to the server
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 3, 0, &size);
    attributes.resize(size);
    list = (LPPROC_THREAD_ATTRIBUTE_LIST)attributes.data();
    if (!InitializeProcThreadAttributeList(list, 3, 0, &size)) {
        list = nullptr;
        *error = failed("InitializeProcThreadAttributeList");
        return done(false);
    }
    if (!UpdateProcThreadAttribute(list, 0, kAttrSecurityCapabilities, &caps, sizeof caps, nullptr, nullptr) ||
        !UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof handles, nullptr, nullptr) ||
        !UpdateProcThreadAttribute(list, 0, kAttrMitigation, &mitigation, sizeof mitigation, nullptr, nullptr)) {
        *error = failed("setting up the sandbox");
        return done(false);
    }

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.lpDesktop = desktop.data();
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = in_r;
    si.StartupInfo.hStdOutput = out_w;
    si.StartupInfo.hStdError = out_w;
    si.lpAttributeList = list;
    const std::wstring exe = folder + L"\\Server.exe";
    std::wstring cmd = L"\"" + exe + L"\"";
    std::wstring env = environment(folder, std::to_wstring((unsigned long)(uintptr_t)conn_r) + L"," + std::to_wstring((unsigned long)(uintptr_t)msg_w));
    PROCESS_INFORMATION pi{};
    // No console at all: a program sharing the player's console could type into their shell.
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                        EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED | DETACHED_PROCESS | CREATE_UNICODE_ENVIRONMENT,
                        env.data(), folder.c_str(), &si.StartupInfo, &pi)) {
        *error = failed("starting Server.exe in the sandbox");
        return done(false);
    }
    child->process = pi.hProcess;
    child->pid = pi.dwProcessId;

    child->job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    limits.BasicLimitInformation.ActiveProcessLimit = 1;   // it starts no programs
    JOBOBJECT_BASIC_UI_RESTRICTIONS ui{JOB_OBJECT_UILIMIT_HANDLES | JOB_OBJECT_UILIMIT_READCLIPBOARD | JOB_OBJECT_UILIMIT_WRITECLIPBOARD |
                                       JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS | JOB_OBJECT_UILIMIT_DISPLAYSETTINGS |
                                       JOB_OBJECT_UILIMIT_GLOBALATOMS | JOB_OBJECT_UILIMIT_DESKTOP | JOB_OBJECT_UILIMIT_EXITWINDOWS};
    const bool limited = child->job && SetInformationJobObject(child->job, JobObjectExtendedLimitInformation, &limits, sizeof limits) &&
                         SetInformationJobObject(child->job, JobObjectBasicUIRestrictions, &ui, sizeof ui) &&
                         AssignProcessToJobObject(child->job, pi.hProcess);
    if (!limited) {
        *error = failed("limiting the server");
        TerminateProcess(pi.hProcess, 1);   // never run without the limits
        CloseHandle(pi.hThread);
        return done(false);
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    return done(true);
}

void sandbox_close(Child* child) {
    close(child->job);   // ends the server if it still runs
    close(child->process);
    close(child->input);
    close(child->output);
    close(child->connections);
    close(child->messages);
    if (child->desktop) CloseDesktop(child->desktop);
    if (child->station) CloseWindowStation(child->station);
    child->desktop = nullptr;
    child->station = nullptr;
}

}  // namespace kyubox
