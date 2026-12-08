// Console commands for running a server: `kyubu` (the loader's config.toml), `mods enable|disable`, `stop`, `restart`.
// They are registered on every host (the first two are just as useful in the game's console); stop and restart answer on Server.exe only.
#include <fstream>

#include "config_edit.h"
#include "console.h"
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

}  // namespace

void register_server_commands() {
    auto& con = Console::get();
    con.reg_builtin("kyubu", "kyubu [<key> [<value>]]: the loader's config.toml (log level, dev mode ...)", false,
                    [](const std::string& a, auto& print) { cmd_kyubu(a, print); });
    con.reg_builtin("mods", "mods [enable|disable <id>]: list mods with version, sides and state; turn one on or off", false,
                    [](const std::string& a, auto& print) { cmd_mods(a, print); });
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
