#pragma once
#include "common.h"

#include <map>

namespace kyubu {

// kyubu/config.toml
//   [server]  guard = true, allow_shared = false, password = ""  (text in quotes; a client needs it to join)
//   [loader]  dev_mode = false, asset_trace = false, log_level = "info", console_key = "grave"
//   [abilities] placeholder = true   (false: slot 4 stays empty unless a mod claims it)
//               skill_tree = true    (the skill tree teaches the fourth ability, whose rank is the character's skills[9]; false: rank 1 from the start, from the ranks file)
//   [crash]   on_mod_crash = "ask" | "disable" | "ignore"
//   [mods.<id>] enabled = true
//   [dev]     zone_capture = ""   (a folder, under kyubu/ unless absolute: write each generated zone there, before the mods'
//                                  structures; empty: off), zone_capture_structures = ["draconix:den"] (only zones these may
//                                  touch, with a zone's margin round them; []: every zone)
struct Config {
    bool dev_mode = false;
    bool asset_trace = false;
    std::string log_level = "info";
    std::string console_key = "grave";
    std::string on_mod_crash = "ask";
    bool server_guard = true;                  // [server] guard: Server.exe checks what clients send (sides/server_guard.h)
    std::string server_password;               // [server] password: a client needs it to join ("" none; game/join_gate.h)
    std::string server_password_problem;       // why a password that was meant cannot be read: the server then lets nobody in
    bool allow_shared_server = false;          // [server] allow_shared: Server.exe may start from a folder that is not a server folder, unasked
    bool ability_placeholder = true;
    bool ability_skill_tree = true;
    std::map<std::string, bool> mod_enabled;   // explicit entries only
    std::string zone_capture;                  // [dev]
    std::vector<std::string> zone_capture_structures{"draconix:den"};
    std::vector<std::string> errors;           // parse problems, logged at boot

    bool is_enabled(const std::string& id) const {
        auto it = mod_enabled.find(id);
        return it == mod_enabled.end() ? true : it->second;
    }

    static Config load(const std::string& path);
    // Rewrites only [mods.<id>] enabled in the file, preserving everything else.
    static bool set_mod_enabled(const std::string& path, const std::string& id, bool enabled);
};

}  // namespace kyubu
