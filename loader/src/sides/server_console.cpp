#include "server_console.h"

#include <fcntl.h>

#include <deque>
#include <mutex>

#include "console.h"
#include "events.h"
#include "log.h"

namespace kyubu {

std::vector<std::string> LineSplitter::feed(const char* data, size_t n) {
    std::vector<std::string> out;
    for (size_t i = 0; i < n; ++i) {
        if (data[i] == '\n') {
            if (!partial_.empty() && partial_.back() == '\r') partial_.pop_back();
            out.push_back(std::move(partial_));
            partial_.clear();
        } else {
            partial_.push_back(data[i]);
        }
    }
    return out;
}

LineRoute route_line(const std::string& line, const std::function<bool(const std::string&)>& is_command) {
    const std::string t = trim(line);
    if (t.empty()) return LineRoute::Game;
    const std::string word = t.substr(0, t.find_first_of(" \t"));
    if (is_command && is_command(word)) return LineRoute::Command;
    if (t == "q" || t == "Q") return LineRoute::Game;
    return LineRoute::Command;
}

namespace {

struct State {
    std::mutex mu;
    std::deque<std::string> queue;
    HANDLE real_in = nullptr;      // the process's own standard input
    HANDLE game_write = nullptr;   // the write end of the pipe the game reads
    bool started = false;
};
State& S() {
    static State* s = new State();
    return *s;
}

void write_game(const std::string& text) {
    State& s = S();
    if (!s.game_write) return;
    DWORD n = 0;
    WriteFile(s.game_write, text.data(), (DWORD)text.size(), &n, nullptr);
}

// The server was told to end. It runs on until the last player leaves, so a mod that must act now is told now.
void say_quit() {
    Events::get().emit("server.quit", KY_SIDE_SERVER, nullptr, 0, false, true);
}

// The CRT of the game (msvcr110.dll) opened fd 0 on the old handle before this runs; point it at the pipe too.
void retarget_crt_stdin(HANDLE pipe_read) {
    HMODULE crt = GetModuleHandleA("msvcr110.dll");
    if (!crt) return;
    using OpenOsf = int(__cdecl*)(intptr_t, int);
    using Dup2 = int(__cdecl*)(int, int);
    using Close = int(__cdecl*)(int);
    auto open_osf = (OpenOsf)GetProcAddress(crt, "_open_osfhandle");
    auto dup2 = (Dup2)GetProcAddress(crt, "_dup2");
    auto close_fd = (Close)GetProcAddress(crt, "_close");
    if (!open_osf || !dup2 || !close_fd) { KWARN("server console: msvcr110 lacks _open_osfhandle/_dup2/_close"); return; }
    HANDLE copy = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), pipe_read, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS)) return;
    int fd = open_osf((intptr_t)copy, _O_RDONLY | 0x4000 /* _O_TEXT */);
    if (fd < 0) { CloseHandle(copy); return; }
    dup2(fd, 0);
    close_fd(fd);
}

void print_line(const std::string& s) {
    KINFO("server console: %s", s.c_str());
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!out || out == INVALID_HANDLE_VALUE) return;
    std::string text = s + "\r\n";
    DWORD n = 0;
    WriteFile(out, text.data(), (DWORD)text.size(), &n, nullptr);
}

DWORD WINAPI pump(LPVOID) {
    State& s = S();
    LineSplitter splitter;
    char buf[512];
    auto is_command = [](const std::string& w) {
        for (auto& n : Console::get().names())
            if (n == w) return true;
        return false;
    };
    for (;;) {
        DWORD n = 0;
        if (!ReadFile(s.real_in, buf, sizeof buf, &n, nullptr) || n == 0) break;
        for (auto& line : splitter.feed(buf, n)) {
            if (route_line(line, is_command) == LineRoute::Game) {
                // The game says "Enter Q to quit" but only accepts a lower-case q: it gets what it means.
                write_game(trim(line) == "Q" ? "q\n" : line + "\n");
                if (lower(trim(line)) == "q") say_quit();
            } else {
                std::lock_guard<std::mutex> g(s.mu);
                s.queue.push_back(line);
            }
        }
    }
    // End of input: the game sees the end too, as it did before.
    if (s.game_write) { CloseHandle(s.game_write); s.game_write = nullptr; }
    return 0;
}

}  // namespace

bool server_console_start() {
    State& s = S();
    if (s.started) return true;
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    if (!in || in == INVALID_HANDLE_VALUE) { KINFO("server console: no standard input; typed commands are off"); return false; }
    HANDLE r = nullptr, w = nullptr;
    if (!CreatePipe(&r, &w, nullptr, 0)) { KWARN("server console: CreatePipe failed (%lu)", GetLastError()); return false; }
    // The CRT's _dup2 below closes the handle fd 0 holds, which is this one: the reader keeps its own copy.
    HANDLE copy = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), in, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
        KWARN("server console: cannot keep the standard input (%lu); typed commands are off", GetLastError());
        CloseHandle(r);
        CloseHandle(w);
        return false;
    }
    s.real_in = copy;
    s.game_write = w;
    SetStdHandle(STD_INPUT_HANDLE, r);
    retarget_crt_stdin(r);
    HANDLE t = CreateThread(nullptr, 0, pump, nullptr, 0, nullptr);
    if (!t) { KWARN("server console: the reader thread did not start (%lu)", GetLastError()); return false; }
    CloseHandle(t);
    s.started = true;
    KINFO("server console: typed commands are on (type help; Q still quits)");
    return true;
}

void server_console_drain_with(size_t max, const std::function<void(const std::string&, const std::string&)>& each) {
    State& s = S();
    for (size_t i = 0; i < max; ++i) {
        std::string line;
        {
            std::lock_guard<std::mutex> g(s.mu);
            if (s.queue.empty()) return;
            line = s.queue.front();
            s.queue.pop_front();
        }
        Console::get().execute(line, [&](const std::string& out) { each(line, out); });
    }
}

void server_console_drain(size_t max) {
    server_console_drain_with(max, [](const std::string&, const std::string& out) { print_line(out); });
}

bool server_console_quit_game() {
    State& s = S();
    if (!s.game_write) return false;
    write_game("q\n");
    say_quit();
    return true;
}

bool server_console_can_quit_game() { return S().game_write != nullptr; }

HANDLE server_console_inheritable_input() {
    State& s = S();
    if (!s.real_in) return nullptr;
    HANDLE out = nullptr;
    return DuplicateHandle(GetCurrentProcess(), s.real_in, GetCurrentProcess(), &out, 0, TRUE, DUPLICATE_SAME_ACCESS) ? out : nullptr;
}

void server_console_push_for_test(const std::string& line) {
    State& s = S();
    std::lock_guard<std::mutex> g(s.mu);
    s.queue.push_back(line);
}
size_t server_console_pending_for_test() {
    State& s = S();
    std::lock_guard<std::mutex> g(s.mu);
    return s.queue.size();
}
void server_console_reset_for_test() {
    State& s = S();
    std::lock_guard<std::mutex> g(s.mu);
    s.queue.clear();
}

}  // namespace kyubu
