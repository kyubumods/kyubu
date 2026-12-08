// Typed commands in Server.exe's console window (docs/sides-and-networking.md, "The server console").
//
// The game reads standard input itself: a thread waits for `Q` ("Enter Q to quit"). Two readers would split the lines, so at
// boot the loader gives the game a pipe as its standard input and reads the real one itself. Each line is either a console
// command, which runs on the server's tick, or goes on to the game unchanged (`Q`, an empty line).
#pragma once
#include "common.h"

#include <functional>

namespace kyubu {

// Bytes in, whole lines out ("\n" or "\r\n" ends one; a partial line waits for the next call).
class LineSplitter {
public:
    std::vector<std::string> feed(const char* data, size_t n);
    bool pending() const { return !partial_.empty(); }
private:
    std::string partial_;
};

enum class LineRoute { Command, Game };
// Where a typed line goes. `is_command(first word)` says whether a console command of that name exists. An empty line and
// the word q or Q (the game's quit key; it only accepts a lower-case q, so Q is sent as q) go to the game unless a command
// has that name; everything else is a command line, so a typo gets "unknown command" instead of vanishing into the game.
LineRoute route_line(const std::string& line, const std::function<bool(const std::string&)>& is_command);

// Boot, Server.exe only: takes over standard input and starts the reader thread. False when there is no input to take over.
bool server_console_start();
// The server's tick: runs up to `max` queued lines through the console, printing to the console window and the log.
void server_console_drain(size_t max = 8);
// Writes `Q` for the game's own reader: it ends the server the way typing Q does. False before server_console_start.
bool server_console_quit_game();
// True once the console has been taken over (quit_game can work).
bool server_console_can_quit_game();
// A copy of the real standard input that a child process may inherit (null before the takeover): the caller closes it.
HANDLE server_console_inheritable_input();

// Registers kyubu, mods (with enable/disable), stop and restart (server_commands.cpp).
void register_server_commands();

// Tests: queue a line as if typed, and run the queue with this printer instead of the window.
void server_console_push_for_test(const std::string& line);
size_t server_console_pending_for_test();
void server_console_drain_with(size_t max, const std::function<void(const std::string& line, const std::string& out)>& each);
void server_console_reset_for_test();

}  // namespace kyubu
