// The server guard (Server.exe only, `[server] guard`, on by default): what a client sends is checked before the game acts on it
// (server_guard_core.h has the checks). It rides on the loader's import hooks of accept, recv and closesocket (game_hooks.cpp):
// a refused connection is shut down and the game's read fails, which the game takes as the client leaving. A new connection
// has kHelloTimeoutMs to send its hello. The guard also replaces the chat relay's push (Net::chatRelayPushSite) with a call that
// skips a slot with no connection.
//
// If a part cannot be installed the server still starts; the console and the log say it is not protected, and
// server_guard_active() answers false.
#pragma once
#include "common.h"

namespace kyubu {

// To the log and to the server's console window.
void server_say(KyubuLogLevel level, const std::string& text);

// Boot, Server.exe: `imports_ok` says whether game_hooks.cpp hooked accept, recv and closesocket.
void server_guard_install(bool imports_ok);
bool server_guard_active();
// Why it is not active ("" when it is).
std::string server_guard_why_not();

// From the import hooks (s is the SOCKET), when the guard is on. A new socket from accept: false when it must be closed at once.
bool server_guard_on_accept(uintptr_t s);
// Before the game's recv: false when this socket was refused (the hook returns SOCKET_ERROR without reading).
bool server_guard_may_read(uintptr_t s);
// After it: r is recv's result. Returns r, or SOCKET_ERROR (with WSAECONNABORTED set) when the bytes are refused.
int server_guard_on_recv(uintptr_t s, const char* buf, int r);
void server_guard_on_close(uintptr_t s);
// The channel transport read one Kyubu packet of `bytes` on s (its own recv, which the hook does not see): counted in the
// connection's budget. False when the connection must end (it is then dropped).
bool server_guard_on_frame(uintptr_t s, uint32_t bytes);

// Tests: forget every connection and address.
void server_guard_reset_for_test();

}  // namespace kyubu
