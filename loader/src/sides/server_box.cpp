#include "server_box.h"

#include <ws2tcpip.h>

#include <cstdio>
#include <mutex>

#include "loader.h"
#include "log.h"

namespace kyubu {

namespace {

struct Box {
    HANDLE connections = nullptr;   // WSAPROTOCOL_INFOW of each accepted socket, from the launcher
    HANDLE messages = nullptr;      // lines to the launcher
    std::mutex mu;                  // writers of `messages`
};
Box& B() {
    static Box* b = new Box();
    return *b;
}

// To the log and to the server's console.
void say(KyubuLogLevel level, const std::string& text) {
    if (level >= KY_LOG_ERROR) KERROR("%s", text.c_str());
    else if (level >= KY_LOG_WARN) KWARN("%s", text.c_str());
    else KINFO("%s", text.c_str());
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!out || out == INVALID_HANDLE_VALUE) return;
    const std::string line = "[Kyubu] " + text + "\r\n";
    DWORD n = 0;
    WriteFile(out, line.data(), (DWORD)line.size(), &n, nullptr);
}

// The game prints with its C runtime, which keeps output to a pipe back until a block is full.
void unbuffer_game_output() {
    HMODULE crt = GetModuleHandleA("msvcr110.dll");
    if (!crt) return;
    using Iob = char*(__cdecl*)();
    using SetVbuf = int(__cdecl*)(void*, char*, int, size_t);
    auto iob = (Iob)GetProcAddress(crt, "__iob_func");
    auto set_vbuf = (SetVbuf)GetProcAddress(crt, "setvbuf");
    if (!iob || !set_vbuf) return;
    constexpr size_t kFileSize = 32;   // sizeof(FILE) in msvcr110, 32-bit: stdin, stdout, stderr follow each other
    set_vbuf(iob() + kFileSize, nullptr, 0x0004 /* _IONBF */, 0);
}

// The sandbox must not be able to change the program files: a file it could make there might be run outside it later.
bool can_write_program_folder() {
    const std::string probe = join_path(L().game_dir, "kyubu-write-test.tmp");
    HANDLE h = CreateFileW(widen(probe).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

// Waits until the launcher has sent a socket, or the game has closed its listener: the server ends by closing it and then
// waiting for the thread that is in accept, so this wait has to notice.
bool wait_for_socket(SOCKET listener, DWORD size) {
    for (;;) {
        DWORD there = 0;
        if (!PeekNamedPipe(B().connections, nullptr, 0, nullptr, &there, nullptr)) return false;   // the launcher is gone
        if (there >= size) return true;
        BOOL listening = FALSE;
        int len = sizeof listening;
        if (getsockopt(listener, SOL_SOCKET, SO_ACCEPTCONN, (char*)&listening, &len) != 0) return false;
        Sleep(20);
    }
}

bool read_all(HANDLE h, void* out, DWORD size) {
    auto* p = (char*)out;
    while (size) {
        DWORD n = 0;
        if (!ReadFile(h, p, size, &n, nullptr) || n == 0) return false;
        p += n;
        size -= n;
    }
    return true;
}

}  // namespace

bool in_app_container() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    DWORD value = 0, got = 0;
    const BOOL ok = GetTokenInformation(token, (TOKEN_INFORMATION_CLASS)29 /* TokenIsAppContainer */, &value, sizeof value, &got);
    CloseHandle(token);
    return ok && value != 0;
}

bool parse_box_env(const char* text, uintptr_t* connections, uintptr_t* messages) {
    if (!text) return false;
    unsigned long a = 0, b = 0;
    char extra = 0;
    if (std::sscanf(text, "%lu,%lu%c", &a, &b, &extra) != 2 || !a || !b) return false;
    *connections = a;
    *messages = b;
    return true;
}

bool server_box_start() {
    char value[64] = {};
    const DWORD n = GetEnvironmentVariableA(kBoxEnv, value, sizeof value);
    uintptr_t connections = 0, messages = 0;
    if (n == 0 || n >= sizeof value || !parse_box_env(value, &connections, &messages)) return false;
    SetEnvironmentVariableA(kBoxEnv, nullptr);
    B().connections = (HANDLE)connections;
    B().messages = (HANDLE)messages;
    unbuffer_game_output();
    return true;
}

bool server_boxed() { return B().connections != nullptr; }

void server_box_tell(const char* line) {
    Box& b = B();
    if (!b.messages) return;
    const std::string text = std::string(line) + "\n";
    std::lock_guard<std::mutex> g(b.mu);
    DWORD n = 0;
    WriteFile(b.messages, text.data(), (DWORD)text.size(), &n, nullptr);
}

void server_box_report() {
    if (!in_app_container()) {
        say(KY_LOG_WARN, "server sandbox: OFF. This server runs with your own rights, so a flaw in it or in one of its mods "
                         "could reach your files. Start it with \"Start Server.cmd\" to sandbox it.");
        return;
    }
    if (can_write_program_folder()) {
        say(KY_LOG_ERROR, "server sandbox: the sandbox can change the server's program files, so it does not protect you. "
                          "Check the permissions of the server folder.");
        return;
    }
    say(KY_LOG_INFO, "server sandbox: on. This server cannot read your files outside the server folder or connect out.");
}

SOCKET WSAAPI server_box_accept(SOCKET listener, sockaddr* addr, int* len) {
    for (;;) {
        WSAPROTOCOL_INFOW info;
        if (!wait_for_socket(listener, sizeof info) || !read_all(B().connections, &info, sizeof info)) {
            WSASetLastError(WSAENOTSOCK);   // what accept says once its socket is closed
            return INVALID_SOCKET;
        }
        SOCKET c = WSASocketW(FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, &info, 0, WSA_FLAG_OVERLAPPED);
        const int err = c == INVALID_SOCKET ? WSAGetLastError() : 0;
        server_box_tell("taken");   // the launcher may close its own copy now
        if (c == INVALID_SOCKET) {
            say(KY_LOG_WARN, "server sandbox: a connection from the launcher could not be taken (error " + std::to_string(err) + ")");
            continue;
        }
        if (addr && len) getpeername(c, addr, len);
        return c;
    }
}

int WSAAPI server_box_bind(SOCKET s, const sockaddr*, int) {
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return ::bind(s, (const sockaddr*)&local, sizeof local);
}

void server_box_reset_for_test() {
    B().connections = nullptr;
    B().messages = nullptr;
}

}  // namespace kyubu
