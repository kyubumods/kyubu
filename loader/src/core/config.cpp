#include "config.h"

#include <sstream>

#include "toml_config.h"

namespace kyubu {

namespace {

// Whether a file that does not parse was meant to set a password: a line, not a comment, assigning one.
bool mentions_password(const std::string& text) {
    for (const std::string& line : split(text, '\n')) {
        std::string l = trim(line);
        if (l.compare(0, 7, "server.") == 0) l = l.substr(7);
        if (l.compare(0, 8, "password") == 0 && trim(l.substr(8)).compare(0, 1, "=") == 0) return true;
    }
    return false;
}

}  // namespace

Config Config::load(const std::string& path) {
    Config c;
    auto data = read_file(path);
    if (!data) return c;
    std::string text(data->begin(), data->end());
    auto res = toml::parse(text, path);
    if (!res) {
        c.errors.push_back(fmt_toml_error(res.error()));
        if (mentions_password(text)) c.server_password_problem = "kyubu/config.toml does not parse, so the password cannot be read";
        return c;
    }
    toml::table& t = res.table();
    c.dev_mode = t["loader"]["dev_mode"].value_or(false);
    c.asset_trace = t["loader"]["asset_trace"].value_or(false);
    c.log_level = t["loader"]["log_level"].value_or(std::string("info"));
    c.console_key = t["loader"]["console_key"].value_or(std::string("grave"));
    c.allow_shared_server = t["server"]["allow_shared"].value_or(false);
    c.server_guard = t["server"]["guard"].value_or(true);
    if (auto password = t["server"]["password"]) {
        if (password.is_string()) c.server_password = password.value_or(std::string());
        else c.server_password_problem = "[server] password is not text: write it in quotes";
    }
    c.ability_placeholder = t["abilities"]["placeholder"].value_or(true);
    c.ability_skill_tree = t["abilities"]["skill_tree"].value_or(true);
    c.on_mod_crash = t["crash"]["on_mod_crash"].value_or(std::string("ask"));
    c.zone_capture = t["dev"]["zone_capture"].value_or(std::string());
    if (auto ids = t["dev"]["zone_capture_structures"].as_array()) {
        c.zone_capture_structures.clear();
        for (auto& v : *ids)
            if (auto id = v.value<std::string>()) c.zone_capture_structures.push_back(*id);
    }
    if (auto mods = t["mods"].as_table()) {
        for (auto& [k, v] : *mods) {
            if (auto mt = v.as_table()) {
                if (auto e = (*mt)["enabled"].value<bool>()) c.mod_enabled[std::string(k.str())] = *e;
            }
        }
    }
    return c;
}

bool Config::set_mod_enabled(const std::string& path, const std::string& id, bool enabled) {
    toml::table t;
    if (auto data = read_file(path)) {
        std::string text(data->begin(), data->end());
        auto res = toml::parse(text, path);
        if (!res) return false;
        t = std::move(res.table());
    }
    if (!t["mods"].as_table()) t.insert_or_assign("mods", toml::table{});
    auto mods = t["mods"].as_table();
    if (!(*mods)[id].as_table()) mods->insert_or_assign(id, toml::table{});
    (*mods)[id].as_table()->insert_or_assign("enabled", enabled);
    std::ostringstream os;
    os << t << "\n";
    return write_text(path, os.str());
}

}  // namespace kyubu
