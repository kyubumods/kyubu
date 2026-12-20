// Hooks into the game that produce loader events (frame, render, input, world, network, exit).
#pragma once
#include "common.h"

namespace kyubu {

void install_client_hooks();
void install_server_hooks();
void install_common_hooks();

// World session tracking
const std::string& current_world();
bool world_loaded();

HWND game_window();

// Server: the client socket this thread last received from (0: none), for hooks inside a connection's thread; and the end of a
// client's connection (false: not a client socket).
uintptr_t net_recv_socket();
bool net_disconnect_client(uintptr_t socket);
// Server: every open connection, joined or not.
std::vector<uintptr_t> net_server_clients();

// True on the thread that loaded the loader: the game's main thread, which runs its frame loop and draws.
bool on_main_thread();
// Tests only: counts the calling thread as the main thread (no hooks are installed in a test process); false takes that back.
void claim_main_thread_for_test(bool claim);

}  // namespace kyubu
