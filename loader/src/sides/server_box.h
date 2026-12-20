// Server.exe under the server launcher (launcher/, docs/sides-and-networking.md "The sandboxed server"). The launcher runs it
// in a Windows AppContainer with no network: the launcher listens, and sends each accepted socket down a pipe for this
// process to take where the game calls accept. KYUBU_BOX="<connections>,<messages>" holds the two pipe handles; the
// server writes one line each to the launcher: "listening", "taken" (after each socket) and "restart".
#pragma once
#include <winsock2.h>

#include <string_view>

#include "common.h"

namespace kyubu {

inline constexpr const char* kBoxEnv = "KYUBU_BOX";

// This process runs in an AppContainer (the launcher's sandbox, or anyone else's).
bool in_app_container();
// Two non-zero decimal handle values, "12,34".
bool parse_box_env(const char* text, uintptr_t* connections, uintptr_t* messages);

// Boot, Server.exe only: true when the launcher started this process.
bool server_box_start();
bool server_boxed();
// One line to the launcher; nothing without one.
void server_box_tell(const char* line);
// Says in the console and the log whether this server is sandboxed, and whether the sandbox really is one.
void server_box_report();

// Stand-ins for the game's accept and bind under the launcher. accept waits for the next socket the launcher sends; bind
// keeps the game's own listener on this PC and on any free port, so the server's port stays the launcher's.
SOCKET WSAAPI server_box_accept(SOCKET listener, sockaddr* addr, int* len);
int WSAAPI server_box_bind(SOCKET s, const sockaddr* addr, int len);

void server_box_reset_for_test();

}  // namespace kyubu
