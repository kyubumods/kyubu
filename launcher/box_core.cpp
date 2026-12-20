#include "box_core.h"

#include <windows.h>

#include <sstream>

#include "common.h"
#include "config_edit.h"
#include "sha256.h"

namespace kyubox {

const std::vector<std::wstring> kWritable = {
    L"Save", L"kyubu\\config", L"kyubu\\logs", L"kyubu\\data", L"kyubu\\cache-box", L"kyubu\\tmp",
};
const std::vector<std::wstring> kWritableFiles = {
    L"kyubu\\bans.toml",   // written by the server's ban and unban
};

Options parse_options(const std::vector<std::wstring>& args) {
    Options o;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::wstring& a = args[i];
        if (a == L"--local") o.local = true;
        else if (a == L"--router") o.router = true;
        else if (a == L"--remove") o.remove = true;
        else if (a == L"--state" && i + 1 < args.size()) o.state = args[++i];
        else if (a == L"--port" && i + 1 < args.size()) {
            const std::wstring& v = args[++i];
            unsigned long port = 0;
            if (v.empty() || v.size() > 5 || v.find_first_not_of(L"0123456789") != std::wstring::npos ||
                (port = std::stoul(v)) < 1 || port > 65535) {
                o.error = "--port takes a number from 1 to 65535";
                return o;
            }
            o.port = (uint16_t)port;
        } else {
            o.error = "unknown option " + kyubu::narrow(a) + " (there are --port <number>, --router, --local, --state <file> and --remove)";
            return o;
        }
    }
    if (o.local && o.router) o.error = "--local and --router do not go together";
    return o;
}

std::wstring profile_name(const std::wstring& folder) {
    std::wstring f = folder;
    while (!f.empty() && (f.back() == L'\\' || f.back() == L'/')) f.pop_back();
    CharLowerBuffW(f.data(), (DWORD)f.size());
    const std::string utf8 = kyubu::narrow(f);
    const std::string hex = kyubu::Sha256::hex_of(utf8.data(), utf8.size());
    return L"kyubu.server." + kyubu::widen(hex.substr(0, 16));   // a profile's name holds 64 characters
}

namespace {

bool has_second_name(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) return true;   // cannot tell: refuse
    BY_HANDLE_FILE_INFORMATION info{};
    const BOOL ok = GetFileInformationByHandle(h, &info);
    CloseHandle(h);
    return !ok || info.nNumberOfLinks > 1;
}

bool under_writable(const std::wstring& relative) {
    for (auto& f : kWritableFiles)
        if (_wcsicmp(relative.c_str(), f.c_str()) == 0) return true;
    for (auto& w : kWritable)
        if (relative.size() > w.size() && relative[w.size()] == L'\\' && _wcsnicmp(relative.c_str(), w.c_str(), w.size()) == 0) return true;
    return false;
}

std::string walk(const std::wstring& root, const std::wstring& relative, int depth) {
    if (depth > 64) return kyubu::narrow(relative) + " is nested too deep";
    const std::wstring dir = relative.empty() ? root : root + L"\\" + relative;
    WIN32_FIND_DATAW f{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return "cannot list " + kyubu::narrow(dir);
    std::string problem;
    do {
        if (!wcscmp(f.cFileName, L".") || !wcscmp(f.cFileName, L"..")) continue;
        const std::wstring rel = relative.empty() ? f.cFileName : relative + L"\\" + f.cFileName;
        if (f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            problem = kyubu::narrow(rel) + " is a link to somewhere else";
        else if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            problem = walk(root, rel, depth + 1);
        else if (under_writable(rel) && has_second_name(root + L"\\" + rel))
            problem = kyubu::narrow(rel) + " also has another name (a hard link)";
    } while (problem.empty() && FindNextFileW(h, &f));
    FindClose(h);
    return problem;
}

std::vector<std::string> words(const std::string& line) {
    std::istringstream in(line);
    std::vector<std::string> out;
    for (std::string w; in >> w;) out.push_back(w);
    return out;
}

// Programs, scripts, shortcuts, installers, settings files and disk images.
const wchar_t* const kRunnable[] = {
    L"ahk", L"appinstaller", L"application", L"appref-ms", L"appx", L"appxbundle", L"au3", L"bat", L"chm", L"cmd", L"com",
    L"cpl", L"desktopthemepack", L"diagcab", L"exe", L"gadget", L"hlp", L"hta", L"img", L"inf", L"iso", L"jar", L"js",
    L"jse", L"library-ms", L"lnk", L"msc", L"msi", L"msix", L"msixbundle", L"msp", L"mst", L"msu", L"pif", L"pl", L"ps1",
    L"ps1xml", L"psd1", L"psm1", L"py", L"pyw", L"pyz", L"pyzw", L"rb", L"rdp", L"reg", L"scf", L"scr", L"sct",
    L"search-ms", L"searchconnector-ms", L"settingcontent-ms", L"sh", L"theme", L"themepack", L"url", L"vb", L"vbe", L"vbs",
    L"vhd", L"vhdx", L"website", L"ws", L"wsc", L"wsf", L"wsh", L"xlam", L"xll",
};

// Past MAX_PATH, and names ending in a dot or a space kept as they are.
std::wstring long_path(const std::wstring& path) {
    return path.size() > 1 && path[1] == L':' ? L"\\\\?\\" + path : path;
}

// The new path, or "" when it could not be renamed.
std::wstring block(const std::wstring& dir, const std::wstring& name) {
    const std::wstring stem = name.substr(0, 240);   // a name holds 255 characters
    for (int i = 0; i < 1000; ++i) {
        const std::wstring to = dir + L"\\" + stem + (i ? L"." + std::to_wstring(i) : L"") + L".blocked";
        if (MoveFileW((dir + L"\\" + name).c_str(), to.c_str())) return to;
        if (GetLastError() != ERROR_ALREADY_EXISTS) break;
    }
    return L"";
}

// Writes the file's Zone.Identifier over, whatever is in it: zone 3 is the internet. The file's time stays.
bool mark(const std::wstring& path) {
    if (has_second_name(path)) return false;   // the other name may be anywhere
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) return false;
    if (attributes & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(path.c_str(), attributes & ~FILE_ATTRIBUTE_READONLY);
    const DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    HANDLE file = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES, share, nullptr, OPEN_EXISTING, 0, nullptr);
    FILETIME written{};
    const bool timed = file != INVALID_HANDLE_VALUE && GetFileTime(file, nullptr, nullptr, &written);
    static const char kZone[] = "[ZoneTransfer]\r\nZoneId=3\r\n";
    HANDLE stream = CreateFileW((path + L":Zone.Identifier").c_str(), GENERIC_WRITE, share, nullptr, OPEN_ALWAYS, 0, nullptr);
    bool ok = false;
    if (stream != INVALID_HANDLE_VALUE) {
        DWORD n = 0;
        ok = WriteFile(stream, kZone, sizeof kZone - 1, &n, nullptr) && n == sizeof kZone - 1 && SetEndOfFile(stream);
        CloseHandle(stream);
    }
    if (timed) SetFileTime(file, nullptr, nullptr, &written);
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    if (attributes & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(path.c_str(), attributes);
    return ok;
}

}  // namespace

bool runs_when_opened(const std::wstring& name) {
    std::wstring n = name;
    while (!n.empty() && (n.back() == L' ' || n.back() == L'.')) n.pop_back();   // Windows may drop these on opening
    CharLowerBuffW(n.data(), (DWORD)n.size());
    if (n == L"desktop.ini") return true;   // read when its folder is shown
    const size_t dot = n.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    const std::wstring extension = n.substr(dot + 1);
    // "name.{class id}" opens as that Windows component
    if (extension.size() > 1 && extension.front() == L'{' && extension.back() == L'}') return true;
    for (const wchar_t* r : kRunnable)
        if (extension == r) return true;
    return false;
}

Disarmed disarm(const std::wstring& folder) {
    Disarmed out;
    const std::wstring root = long_path(folder) + L"\\";
    std::vector<std::wstring> dirs;   // relative, still to do
    for (auto& w : kWritable) {
        const DWORD a = GetFileAttributesW((root + w).c_str());
        if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) && !(a & FILE_ATTRIBUTE_REPARSE_POINT)) dirs.push_back(w);
    }
    while (!dirs.empty()) {
        const std::wstring dir = dirs.back();
        dirs.pop_back();
        // listed in full first: a rename during the listing could show a file twice
        std::vector<std::pair<std::wstring, DWORD>> found;
        WIN32_FIND_DATAW f{};
        HANDLE h = FindFirstFileW((root + dir + L"\\*").c_str(), &f);
        if (h == INVALID_HANDLE_VALUE) {
            out.failed.push_back(dir);
            continue;
        }
        do {
            if (wcscmp(f.cFileName, L".") && wcscmp(f.cFileName, L"..")) found.emplace_back(f.cFileName, f.dwFileAttributes);
        } while (FindNextFileW(h, &f));
        FindClose(h);
        for (auto& [name, attributes] : found) {
            const std::wstring relative = dir + L"\\" + name;
            std::wstring path = root + relative;
            if (runs_when_opened(name)) {
                const std::wstring to = block(root + dir, name);
                if (to.empty()) {
                    out.failed.push_back(relative);
                    continue;
                }
                out.renamed.push_back(relative);
                path = to;
            }
            if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;   // tree_problem refuses the folder over it
            if (attributes & FILE_ATTRIBUTE_DIRECTORY) dirs.push_back(path.substr(root.size()));
            else if (!mark(path)) out.failed.push_back(relative);
        }
    }
    for (auto& w : kWritableFiles)
        if (GetFileAttributesW((root + w).c_str()) != INVALID_FILE_ATTRIBUTES && !mark(root + w)) out.failed.push_back(w);
    return out;
}

std::string tree_problem(const std::wstring& folder) {
    const DWORD a = GetFileAttributesW(folder.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return "cannot read the server folder";
    if (a & FILE_ATTRIBUTE_REPARSE_POINT) return "the server folder is a link to somewhere else";
    return walk(folder, L"", 0);
}

std::string printable(const char* data, size_t n) {
    std::string out(data, n);
    for (char& c : out) {
        const auto u = (unsigned char)c;
        if ((u < 0x20 && c != '\r' && c != '\n' && c != '\t') || u == 0x7F) c = '?';
    }
    return out;
}

std::vector<std::string> Messages::feed(const char* data, size_t n) {
    std::vector<std::string> out;
    for (size_t i = 0; i < n; ++i) {
        if (data[i] == '\n') {
            if (!too_long_) out.push_back(partial_);
            partial_.clear();
            too_long_ = false;
        } else if (partial_.size() >= kLimit) {
            too_long_ = true;
        } else {
            partial_.push_back(data[i]);
        }
    }
    return out;
}

Typed typed_line(const std::string& line) {
    Typed t;
    const std::vector<std::string> w = words(line);
    if (w.size() == 3 && w[0] == "kyubu") {
        t.ours = true;
        const kyubu::LoaderKey* k = kyubu::find_loader_key(w[1]);
        if (!k) { t.reply = "no such key '" + w[1] + "' (type kyubu for the list)"; return t; }
        if (k->client_only) { t.reply = std::string(k->key) + " is a game setting: Server.exe has no window or keys to use it"; return t; }
        std::string value = w[2];
        if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
        std::string error;
        t.literal = kyubu::loader_key_literal(*k, value, &error);
        if (t.literal.empty()) { t.reply = error; return t; }
        t.section = k->section;
        t.key = k->key;
        t.reply = t.section + "." + t.key + " = " + value + " (saved; takes effect after restart)";
        return t;
    }
    if (w.size() == 3 && w[0] == "mods" && (w[1] == "enable" || w[1] == "disable")) {
        t.ours = true;
        // a mod id as manifests allow it; it goes into config.toml as a section name
        if (w[2].size() > 32 || w[2].find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") != std::string::npos) {
            t.reply = "no mod '" + w[2] + "' (type mods for the list)";
            return t;
        }
        t.section = "mods." + w[2];
        t.key = "enabled";
        t.literal = w[1] == "enable" ? "true" : "false";
        t.reply = w[2] + " " + w[1] + "d (saved; it changes after restart)";
    }
    return t;
}

}  // namespace kyubox
