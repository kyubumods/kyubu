// KyubuServer.exe: runs the Server.exe beside it in a sandbox (sandbox.h). It stays outside, holds the server's port and
// hands each accepted connection in, shows the server's output and passes on what is typed. With --router it keeps the
// port on the router too (ServerX's portmap.hpp).
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "box_core.h"
#include "common.h"
#include "config_edit.h"
#include "sandbox.h"
#include "upnp.hpp"

using namespace kyubox;

namespace {

constexpr DWORD kTakeWaitMs = 30000;     // for the server to take a connection handed to it
constexpr DWORD kListenWaitMs = 90000;   // for it to say it is listening
constexpr DWORD kCloseWaitMs = 4500;     // Windows ends a program 5 s after its window is closed

// One start of Server.exe.
struct Instance {
    Child child;
    std::atomic<bool> listening{false};
    std::atomic<bool> restart{false};
    std::atomic<uint32_t> taken{0};
    HANDLE taken_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE listening_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ~Instance() {
        sandbox_close(&child);
        CloseHandle(taken_event);
        CloseHandle(listening_event);
    }
};

std::mutex g_mu;                        // g_now, and writes to the server's input
std::shared_ptr<Instance> g_now;
std::atomic<bool> g_stopping{false};    // the person asked for an end: no restart
HANDLE g_done;                          // set when the launcher has nothing left to do
std::wstring g_folder;

std::shared_ptr<Instance> current() {
    std::lock_guard<std::mutex> g(g_mu);
    return g_now;
}

void print_raw(const std::string& text) {
    DWORD n = 0;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text.data(), (DWORD)text.size(), &n, nullptr);
}
void say(const std::string& text) { print_raw("[launcher] " + text + "\r\n"); }

void send_line(const std::string& line) {
    std::lock_guard<std::mutex> g(g_mu);
    if (!g_now) { say("the server is not running"); return; }
    const std::string text = line + "\n";
    DWORD n = 0;
    WriteFile(g_now->child.input, text.data(), (DWORD)text.size(), &n, nullptr);
}

void apply_setting(const Typed& t) {
    if (!t.literal.empty()) {
        const std::string path = kyubu::narrow(g_folder + L"\\kyubu\\config.toml");
        const auto old = kyubu::read_file(path);
        const std::string text = old ? std::string(old->begin(), old->end()) : std::string();
        if (!kyubu::write_text(path, kyubu::toml_set_in_section(text, t.section, t.key, t.literal))) {
            say("cannot write " + path);
            return;
        }
    }
    say(t.reply);
}

void read_keyboard() {
    std::string line;
    char buf[512];
    DWORD n = 0;
    while (ReadFile(GetStdHandle(STD_INPUT_HANDLE), buf, sizeof buf, &n, nullptr) && n) {
        for (DWORD i = 0; i < n; ++i) {
            if (buf[i] != '\n') { line.push_back(buf[i]); continue; }
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const Typed t = typed_line(line);
            if (t.ours) apply_setting(t);
            else {
                const std::string word = line.substr(0, line.find(' '));
                if (word == "q" || word == "Q" || word == "stop" || word == "quit" || word == "exit") g_stopping = true;
                send_line(line);
            }
            line.clear();
        }
    }
}

void relay_output(std::shared_ptr<Instance> it) {
    char buf[4096];
    DWORD n = 0;
    while (ReadFile(it->child.output, buf, sizeof buf, &n, nullptr) && n) print_raw(printable(buf, n));
}

void read_messages(std::shared_ptr<Instance> it) {
    Messages lines;
    char buf[1024];
    DWORD n = 0;
    while (ReadFile(it->child.messages, buf, sizeof buf, &n, nullptr) && n) {
        for (auto& m : lines.feed(buf, n)) {
            if (m == "listening") { it->listening = true; SetEvent(it->listening_event); }
            else if (m == "taken") { it->taken++; SetEvent(it->taken_event); }
            else if (m == "restart") it->restart = true;
        }
    }
}

// Each connection is accepted here and its socket sent into the server. Nothing a client sends is read out here.
void hand_over(SOCKET listener) {
    std::shared_ptr<Instance> counted;
    uint32_t sent = 0;
    for (;;) {
        SOCKET c = accept(listener, nullptr, nullptr);
        if (c == INVALID_SOCKET) {
            if (g_stopping || WSAGetLastError() == WSAENOTSOCK) return;
            Sleep(100);
            continue;
        }
        const std::shared_ptr<Instance> it = current();
        if (it != counted) { counted = it; sent = 0; }
        WSAPROTOCOL_INFOW info{};
        DWORD n = 0;
        if (it && it->listening && !WSADuplicateSocketW(c, it->child.pid, &info) &&
            WriteFile(it->child.connections, &info, sizeof info, &n, nullptr)) {
            ++sent;
            // our copy stays open until the server has its own
            HANDLE wait[] = {it->taken_event, it->child.process};
            while (it->taken < sent && WaitForMultipleObjects(2, wait, FALSE, kTakeWaitMs) == WAIT_OBJECT_0) {}
        }
        closesocket(c);
    }
}

BOOL WINAPI on_console_event(DWORD event) {
    g_stopping = true;
    send_line("q");
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) WaitForSingleObject(g_done, kCloseWaitMs);
    return TRUE;
}

bool exists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

// The server draws its seed on its first start and keeps it in server.cfg, which the sandbox cannot make.
void ensure_seed() {
    const std::string path = kyubu::narrow(g_folder + L"\\server.cfg");
    if (kyubu::file_exists(path)) return;
    LARGE_INTEGER c{};
    QueryPerformanceCounter(&c);
    kyubu::write_text(path, std::to_string(1 + (unsigned long)((c.QuadPart ^ GetCurrentProcessId()) % 999999)));
}

// Extracted mod files of the last start: made again from mods\, so nothing left there carries over.
void empty_folder(const std::wstring& dir) {
    WIN32_FIND_DATAW f{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!wcscmp(f.cFileName, L".") || !wcscmp(f.cFileName, L"..")) continue;
        const std::wstring p = dir + L"\\" + f.cFileName;
        if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!(f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) empty_folder(p);
            RemoveDirectoryW(p.c_str());
        } else {
            DeleteFileW(p.c_str());
        }
    } while (FindNextFileW(h, &f));
    FindClose(h);
}

void say_names(const std::vector<std::wstring>& names) {
    constexpr size_t kShown = 10;
    for (size_t i = 0; i < names.size() && i < kShown; ++i) {
        const std::string name = kyubu::narrow(names[i]);   // the server chose it
        say("  " + printable(name.data(), name.size()));
    }
    if (names.size() > kShown) say("  and " + std::to_string(names.size() - kShown) + " more");
}

// What the server left in the folders it may write, made harmless (box_core.h). Only while no server runs.
void disarm_left() {
    const Disarmed left = disarm(g_folder);
    if (!left.renamed.empty()) {
        say("renamed to end in .blocked, as opening them could run something (a mod or a break-in made them; do not open them):");
        say_names(left.renamed);
    }
    if (!left.failed.empty()) {
        say("could not be made harmless, do not open:");
        say_names(left.failed);
    }
}

int run(const Options& o, PSID sid) {
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    // The port is taken before the server starts, so a port in use is said at once; it opens when the server is ready.
    SOCKET listener = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED);
    SetHandleInformation((HANDLE)listener, HANDLE_FLAG_INHERIT, 0);
    const BOOL exclusive = TRUE;
    setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&exclusive, sizeof exclusive);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    // with a made-up router (upnp.hpp) the server is a test, which only this PC joins
    const bool this_pc = o.local || !serverx::test_router_url().empty();
    a.sin_addr.s_addr = htonl(this_pc ? INADDR_LOOPBACK : INADDR_ANY);
    a.sin_port = htons(o.port);
    if (listener == INVALID_SOCKET || bind(listener, (sockaddr*)&a, sizeof a)) {
        say("port " + std::to_string(o.port) + " is in use: is a server already running?");
        return 1;
    }

    // The router port (--router), and the file (--state) that holds what was asked of the router, to take it back after a
    // crash. Both stay out here: the sandbox reaches neither the router nor the file.
    std::unique_ptr<serverx::Upnp> gateway;
    std::unique_ptr<serverx::PortMap> ports;
    if (o.router || !o.state.empty()) {
        gateway = std::make_unique<serverx::Upnp>();
        ports = std::make_unique<serverx::PortMap>(*gateway, o.port, o.state.empty() ? std::wstring() : o.state + L".port");
    }
    if (!o.state.empty()) DeleteFileW(o.state.c_str());

    g_done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    SetConsoleCtrlHandler(on_console_event, TRUE);
    std::thread(read_keyboard).detach();

    bool open = false;
    int result = 0;
    serverx::MapState mapped = serverx::MapState::Off;
    auto keep_port = [&] {
        if (!ports->keep(GetTickCount64()) || ports->state() == mapped) return;
        mapped = ports->state();
        say(serverx::map_text(mapped, o.port));
    };
    for (;;) {
        disarm_left();   // the last run may have ended with its window closed
        const std::string problem = tree_problem(g_folder);   // nothing of the sandbox runs now
        if (!problem.empty()) {
            say("not starting: " + problem + ". Remove it, then start again.");
            result = 1;
            break;
        }
        std::string error;
        if (!sandbox_allow(g_folder, sid, &error)) { say(error); result = 1; break; }
        empty_folder(g_folder + L"\\kyubu\\cache-box");
        empty_folder(g_folder + L"\\kyubu\\tmp");
        ensure_seed();

        auto it = std::make_shared<Instance>();
        if (!sandbox_start(g_folder, sid, &it->child, &error)) { say(error); result = 1; break; }
        std::thread output(relay_output, it), messages(read_messages, it);
        {
            std::lock_guard<std::mutex> g(g_mu);
            g_now = it;
        }

        HANDLE wait[] = {it->listening_event, it->child.process};
        const DWORD first = WaitForMultipleObjects(2, wait, FALSE, kListenWaitMs);
        if (first == WAIT_OBJECT_0) {
            if (!open) {
                if (listen(listener, SOMAXCONN)) {
                    say("cannot open port " + std::to_string(o.port) + " (error " + std::to_string(WSAGetLastError()) + ")");
                    g_stopping = true;
                    send_line("q");
                    result = 1;
                } else {
                    open = true;
                    std::thread(hand_over, listener).detach();
                    say("players join on port " + std::to_string(o.port) + (this_pc ? " (from this PC only)" : ""));
                    if (o.router) keep_port();
                    else if (ports) ports->clean();   // a mapping an earlier run could not take back
                }
            }
        } else if (first == WAIT_TIMEOUT) {
            say("the server has not opened its port: players cannot join. Type q to stop it; see kyubu\\logs\\latest.log.");
        }
        while (WaitForSingleObject(it->child.process, 60'000) == WAIT_TIMEOUT)
            if (open && o.router) keep_port();   // renews the lease when due
        DWORD code = 0;
        GetExitCodeProcess(it->child.process, &code);
        {
            std::lock_guard<std::mutex> g(g_mu);
            g_now = nullptr;
        }
        CloseHandle(it->child.job);   // nothing else holds the pipes open: the readers end
        it->child.job = nullptr;
        output.join();
        messages.join();
        disarm_left();
        if (it->restart && !g_stopping) { say("starting the server again"); continue; }
        if (code != 0 && !g_stopping) {
            char hex[16];
            std::snprintf(hex, sizeof hex, "0x%08lX", code);
            say(std::string("the server ended with ") + hex + "; see kyubu\\logs");
            result = 1;
        }
        break;
    }
    if (ports) ports->close();
    if (!o.state.empty()) DeleteFileW(o.state.c_str());
    SetEvent(g_done);
    return result;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    // A crash in the server must not leave a window nobody can see waiting for a click: inherited by it.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    const Options o = parse_options({argv + 1, argv + argc});
    if (!o.error.empty()) { say(o.error); return 1; }

    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_folder = path;
    g_folder.resize(g_folder.find_last_of(L'\\'));

    // Only a folder Server_setup made: opening up the game folder would let the sandbox change the game's own saves.
    if (!exists(g_folder + L"\\kyubu\\server-folder.json") || !exists(g_folder + L"\\Server.exe") ||
        !exists(g_folder + L"\\zlib1_vanilla.dll")) {
        say("this program belongs in a Kyubu server folder: run Server_setup.cmd in your game folder to make one");
        return 1;
    }
    const std::wstring name = profile_name(g_folder);
    HANDLE one = CreateMutexW(nullptr, FALSE, (L"Local\\" + name).c_str());
    if (one && GetLastError() == ERROR_ALREADY_EXISTS) { say("this server is already running"); return 1; }

    std::string error;
    PSID sid = sandbox_sid(name, &error);
    if (!sid) { say(error); return 1; }
    if (o.remove) {
        const bool ok = sandbox_revoke(g_folder, sid, &error);
        sandbox_forget(name);
        say(ok ? "the sandbox's profile and permissions are removed" : error);
        return ok ? 0 : 1;
    }
    const int result = run(o, sid);
    FreeSid(sid);
    return result;
}
