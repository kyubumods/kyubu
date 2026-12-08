// A dedicated server should run from its own folder (docs/install.md, "Dedicated server"): Server_setup.cmd makes one and marks
// it with kyubu/server-folder.json. Server.exe started anywhere else, such as the game's own folder, would share that
// folder's mods, settings and worlds, so the loader says so once and asks whether to go on.
#pragma once
#include "common.h"

namespace kyubu {

inline constexpr const char* kServerMarkerFile = "server-folder.json";   // in <folder>/kyubu/
inline constexpr const char* kSharedServerEnv = "KYUBU_SHARED_SERVER";   // "1": start without asking (set by a Yes, so a restart does not ask again)
inline constexpr const wchar_t* kSharedServerArg = L"--kyubu-shared-server";

struct SharedServerInputs {
    bool server_host = false;     // this process is Server.exe
    bool has_marker = false;      // the folder is a server folder made by Server_setup
    bool flag = false;            // --kyubu-shared-server on the command line
    bool env = false;             // KYUBU_SHARED_SERVER=1
    bool allow_config = false;    // [server] allow_shared = true in kyubu/config.toml
    bool developer = false;       // dev mode or test mode: harnesses and replays start servers in game copies
    bool interactive = true;      // a desktop is there to show a message on
};
enum class SharedServer { None, WarnOnly, Ask };

// None: nothing to say. WarnOnly: log the warning, start. Ask: show the message.
SharedServer shared_server_decision(const SharedServerInputs& in);

// The message of the box and of the log line.
std::string shared_server_text();

// Boot, Server.exe only: applies the decision. False when the player chose not to start (the caller ends the process).
bool shared_server_check();

}  // namespace kyubu
