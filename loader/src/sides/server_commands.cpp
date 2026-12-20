// Console commands for running a server: `kyubu` (the loader's config.toml), `mods enable|disable`, `stop`, `restart`, and
// `players`, `kick`, `ban`, `bans`, `unban` (server_access.h). They are registered on every host (the first two are just as
// useful in the game's console); the others answer on Server.exe only.
#include <winsock2.h>

#include <algorithm>
#include <cstring>
#include <fstream>

#include "config_edit.h"
#include "console.h"
#include "game_hooks.h"
#include "handles.h"
#include "net_transport.h"
#include "server_access.h"
#include "world.h"
#include "host.h"
#include "loader.h"
#include "log.h"
#include "modmanager.h"
#include "server_console.h"

namespace kyubu {

namespace {

std::string current_value(const LoaderKey& k) {
    const Config& c = L().config;
    const std::string n = k.key;
    if (n == "log_level") return c.log_level;
    if (n == "dev_mode") return c.dev_mode ? "true" : "false";
    if (n == "asset_trace") return c.asset_trace ? "true" : "false";
    if (n == "console_key") return c.console_key;
    if (n == "on_mod_crash") return c.on_mod_crash;
    if (n == "guard") return c.server_guard ? "true" : "false";
    if (n == "allow_shared") return c.allow_shared_server ? "true" : "false";
    return "?";
}

bool write_config(const std::string& text) { return write_text(L().config_path, text); }

std::string read_config_text() {
    auto d = read_file(L().config_path);
    return d ? std::string(d->begin(), d->end()) : std::string();
}

void apply_now(const LoaderKey& k, const std::string& value) {
    if (std::string(k.key) == "log_level") {
        L().config.log_level = value;
        const KyubuLogLevel min = value == "debug" ? KY_LOG_DEBUG : value == "warn" ? KY_LOG_WARN : value == "error" ? KY_LOG_ERROR : KY_LOG_INFO;
        Log::get().set_min_level(L().dev_mode ? KY_LOG_DEBUG : min);
    }
}

void cmd_kyubu(const std::string& args, const std::function<void(const std::string&)>& print) {
    const bool server = L().host.host == KY_HOST_SERVER;
    std::vector<std::string> w;
    for (auto& part : split(args, ' ')) if (!trim(part).empty()) w.push_back(trim(part));
    if (w.size() > 2) { print("usage: kyubu | kyubu <key> | kyubu <key> <value>"); return; }
    if (w.empty()) {
        print("kyubu/config.toml (" + L().config_path + "):");
        for (auto& k : loader_keys()) {
            if (server && k.client_only) continue;
            print(fmt("  %-22s = %-8s %s%s", (std::string(k.section) + "." + k.key).c_str(), current_value(k).c_str(), k.help,
                      k.applies_now ? "" : " (next start)"));
        }
        return;
    }
    const LoaderKey* k = find_loader_key(w[0]);
    if (!k) { print("no such key '" + w[0] + "' (type kyubu for the list)"); return; }
    if (server && k->client_only) { print(std::string(k->key) + " is a game setting: Server.exe has no window or keys to use it"); return; }
    if (w.size() == 1) {
        print(fmt("%s.%s = %s  (%s)", k->section, k->key, current_value(*k).c_str(), k->help));
        return;
    }
    std::string value = w[1];
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
    std::string err;
    const std::string lit = loader_key_literal(*k, value, &err);
    if (lit.empty()) { print(err); return; }
    if (!write_config(toml_set_in_section(read_config_text(), k->section, k->key, lit))) { print("cannot write " + L().config_path); return; }
    if (k->applies_now) apply_now(*k, value);
    print(fmt("%s.%s = %s (saved to %s%s)", k->section, k->key, value.c_str(), L().config_path.c_str(),
              k->applies_now ? "; in use now" : "; takes effect at the next start"));
}

void cmd_mods(const std::string& args, const std::function<void(const std::string&)>& print) {
    std::vector<std::string> w;
    for (auto& part : split(args, ' ')) if (!trim(part).empty()) w.push_back(trim(part));
    if (w.empty()) {
        const auto lines = ModManager::get().summary_lines();
        for (auto& l : lines) print(l);
        if (lines.empty()) print("no mods in " + L().mods_dir);
        return;
    }
    if ((w[0] != "enable" && w[0] != "disable") || w.size() != 2) { print("usage: mods | mods enable <id> | mods disable <id>"); return; }
    const bool on = w[0] == "enable";
    if (!ModManager::get().find(w[1])) { print("no mod '" + w[1] + "' (type mods for the list)"); return; }
    if (!write_config(toml_set_in_section(read_config_text(), "mods." + w[1], "enabled", on ? "true" : "false"))) {
        print("cannot write " + L().config_path);
        return;
    }
    L().config.mod_enabled[w[1]] = on;
    print(w[1] + (on ? " enabled" : " disabled") + " in " + L().config_path + "; it changes at the next start" +
          (L().host.host == KY_HOST_SERVER ? " (type restart)" : ""));
}

// The joined players: the connections the game sends to, each with the name its creature has in the server's World.
bool server_players(std::vector<access::Player>* out, std::string* why) {
    if (!NetTransport::get().installed()) {
        *why = "the channel transport is off (the log says why)";
        return false;
    }
    game::WorldAccess world(game::Prim::creature_name, KY_SIDE_SERVER);
    if (!world) {
        *why = world.why();
        return false;
    }
    const std::vector<uintptr_t> open = net_server_clients();
    for (const auto& [conn, socket] : NetTransport::get().peers()) {
        if (std::find(open.begin(), open.end(), socket) == open.end()) continue;   // it has left
        const cube_Creature* c = game::creature_by_id(world.world(), conn - 1);    // conn_for_creature
        if (!c) continue;
        out->push_back({conn - 1, std::string(c->data.name, strnlen(c->data.name, sizeof c->data.name)), socket});
    }
    return true;
}

void cmd_access(const std::string& command, const std::string& args, const std::function<void(const std::string&)>& print) {
    if (L().host.host != KY_HOST_SERVER) { print(command + " works in Server.exe only"); return; }
    const access::Host host{server_players, net_server_clients, access::peer_address, [](uintptr_t s) { net_disconnect_client(s); }};
    access::run_command(command, args, access::server_bans(), host, [&](const std::string& line) {
        print(line);
        KINFO("%s: %s", command.c_str(), line.c_str());
    });
}

}  // namespace

void register_server_commands() {
    auto& con = Console::get();
    con.reg_builtin("kyubu", "kyubu [<key> [<value>]]: the loader's config.toml (log level, dev mode ...)", false,
                    [](const std::string& a, auto& print) { cmd_kyubu(a, print); });
    con.reg_builtin("mods", "mods [enable|disable <id>]: list mods with version, sides and state; turn one on or off", false,
                    [](const std::string& a, auto& print) { cmd_mods(a, print); });
    const std::pair<const char*, const char*> access_commands[] = {
        {"players", "players: the joined players, each with its number"},
        {"kick", "kick <number>: disconnect a player (players shows the numbers)"},
        {"ban", "ban <number>: disconnect a player and refuse its IP address from now on"},
        {"bans", "bans: the banned addresses, each with its number"},
        {"unban", "unban <number>: allow a banned address again (bans shows the numbers)"},
    };
    for (const auto& [name, help] : access_commands) {
        con.reg_builtin(name, help, false, [command = std::string(name)](const std::string& a, auto& print) { cmd_access(command, a, print); });
    }
    for (const char* name : {"stop", "quit", "exit"}) {
        con.reg_builtin(name, std::string(name) + ": end the server (the same as typing q)", false, [](const std::string&, auto& print) {
            if (L().host.host != KY_HOST_SERVER) { print("this works in Server.exe only"); return; }
            print(server_console_quit_game() ? "stopping the server" : "cannot stop: the server console is off (type q instead)");
        });
    }
    con.reg_builtin("restart", "restart: end the server and start it again (applies world options and mod changes)", false,
                    [](const std::string&, auto& print) {
        if (L().host.host != KY_HOST_SERVER) { print("restart works in Server.exe only"); return; }
        std::string why;
        if (restart_server(&why) == KY_OK) print("restarting the server");
        else print("cannot restart: " + why);
    });
}

}  // namespace kyubu
