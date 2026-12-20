#include "worldopts.h"

#include <set>

#include "channels.h"
#include "loader.h"
#include "log.h"
#include "modmanager.h"
#include "toml_config.h"

namespace kyubu {

namespace {

enum class WorldKind { None, Local, Joined };

std::recursive_mutex g_mu;
WorldKind g_kind = WorldKind::None;
std::string g_world;                  // Local only
std::set<std::string> g_chosen;        // new worlds a screen has stored values for, not loaded yet
std::string g_reply;                   // Joined: the server's answer
bool g_answered = false, g_stopped = false;
int g_asks = 0;
uint64_t g_next_ask = 0;

std::vector<Mod*> mods_with_world_options() {
    std::vector<Mod*> out;
    for (auto& m : ModManager::get().all())
        if (m->active() && m->config && m->config->has_world_options()) out.push_back(m.get());
    std::stable_sort(out.begin(), out.end(), [](Mod* a, Mod* b) { return a->order < b->order; });
    return out;
}

// The view of one world's file for one mod: the same reading, writing and validation as the player's file.
void make_view(ModConfig& view, const ModConfig& c, const std::string& world) {
    view.mod_id = c.mod_id;
    view.mod_name = c.mod_name;
    view.path = join_path(world_options_dir(world), c.mod_id + ".toml");
    view.display = "Save/world_" + world + ".kyubu-options/" + c.mod_id + ".toml";
    view.decls = c.decls;
    view.world_file = true;
}

void log_warnings(Mod* m, const std::vector<std::string>& warnings) {
    for (auto& w : warnings) Log::get().write(KY_LOG_WARN, m->id, KY_SIDE_NONE, w);
}

// The value `config_get_*` returns from now on.
void set_active(Mod* m, const std::string& key, const OptValue& v) {
    ModConfig& c = *m->config;
    std::lock_guard<std::recursive_mutex> g(c.mu);
    if (format_value(c.values[key]) == format_value(v)) return;
    c.values[key] = v;
    config_queue_changed(m, key);
}

void set_defaults(Mod* m) {
    for (auto& d : m->config->decls)
        if (d.world) set_active(m, d.key, d.def);
}

// A host's own world: the file (written, or completed, with the defaults) is what holds.
void load_world_values(Mod* m, const std::string& world) {
    ModConfig view;
    make_view(view, *m->config, world);
    std::vector<std::string> warnings;
    view.load(true, warnings);
    log_warnings(m, warnings);
    std::string line;
    for (auto& d : view.decls) {
        if (!d.world) continue;
        set_active(m, d.key, view.values[d.key]);
        line += (line.empty() ? "" : ", ") + d.key + " = " + format_value(view.values[d.key]);
    }
    Log::get().write(KY_LOG_INFO, m->id, KY_SIDE_NONE, "world options of " + world + ": " + line);
}

// Files left by an earlier world of this name: kept as <name>.toml.old, never read again.
void set_aside(const std::string& world) {
    const std::string dir = world_options_dir(world);
    if (!dir_exists(dir)) return;
    int moved = 0;
    for (auto& n : list_dir(dir)) {
        if (n.size() < 5 || !ends_with(lower(n), ".toml")) continue;
        const std::string p = join_path(dir, n);
        if (MoveFileExW(widen(p).c_str(), widen(p + ".old").c_str(), MOVEFILE_REPLACE_EXISTING)) ++moved;
        else KWARN("world options: could not move aside %s: it is read as the new world's", p.c_str());
    }
    if (moved) KINFO("world %s is new: the %d options file(s) of an earlier world of that name are now *.toml.old", world.c_str(), moved);
}

void apply_reply(Mod* m, const toml::table& t, bool log) {
    const toml::table* mt = nullptr;
    if (const toml::node* n = t.get(m->id)) mt = n->as_table();
    std::string line;
    for (auto& d : m->config->decls) {
        if (!d.world) continue;
        OptValue v = d.def;
        const toml::node* n = mt ? mt->get(d.key) : nullptr;
        if (n) {
            OptValue raw, checked;
            if (auto b = n->as_boolean()) raw = b->get();
            else if (auto i = n->as_integer()) raw = (int64_t)i->get();
            else if (auto f = n->as_floating_point()) raw = f->get();
            else if (auto s = n->as_string()) raw = s->get();
            if (check_value(d, raw, &checked)) v = checked;
            else Log::get().write(KY_LOG_WARN, m->id, KY_SIDE_NONE, "world options: the server's " + d.key + " is not allowed here; using the default");
        }
        set_active(m, d.key, v);
        line += (line.empty() ? "" : ", ") + d.key + " = " + format_value(v) + (n ? "" : " (the server has none)");
    }
    if (log) Log::get().write(KY_LOG_INFO, m->id, KY_SIDE_NONE, "world options, from the server: " + line);
}

// The server's answer: the world options of its loaded world, one table per mod.
std::string reply_text() {
    std::string out;
    for (Mod* m : mods_with_world_options()) {
        ModConfig& c = *m->config;
        std::lock_guard<std::recursive_mutex> g(c.mu);
        out += "[\"" + m->id + "\"]\n";
        for (auto& d : c.decls)
            if (d.world) out += d.key + " = " + format_value(c.values[d.key]) + "\n";
    }
    return out;
}

Mod* option_of(const std::string& mod_id, const std::string& key, const OptionDecl** decl, std::string* err) {
    Mod* m = ModManager::get().find(mod_id);
    if (!m || !m->active() || !m->config) {
        if (err) *err = "no loaded mod '" + mod_id + "' with options";
        return nullptr;
    }
    const OptionDecl* d = m->config->decl(key);
    if (!d || !d->world) {
        if (err) *err = mod_id + " has no world option '" + key + "'";
        return nullptr;
    }
    *decl = d;
    return m;
}

std::string plain_text(const OptValue& v) {
    if (auto s = std::get_if<std::string>(&v)) return *s;
    return format_value(v);
}

}  // namespace

bool valid_world_name(const std::string& w) {
    return !w.empty() && w.size() <= 200 && w.find_first_of("\\/:*?\"<>|") == std::string::npos && w != "." && w != "..";
}

std::string world_db_path_in(const std::string& game_dir, const std::string& world) {
    return join_path(join_path(game_dir, "Save"), "world_" + world + ".db");
}

std::string world_options_dir_in(const std::string& game_dir, const std::string& world) {
    return join_path(join_path(game_dir, "Save"), "world_" + world + ".kyubu-options");
}

std::string world_db_path(const std::string& world) { return world_db_path_in(L().game_dir, world); }

std::string world_options_dir(const std::string& world) { return world_options_dir_in(L().game_dir, world); }

void world_options_enter(const std::string& world, bool new_world) {
    std::lock_guard<std::recursive_mutex> g(g_mu);
    g_kind = WorldKind::Local;
    g_world = world;
    const bool chosen = g_chosen.erase(world) > 0;
    const std::string mark = join_path(world_options_dir(world), kKeepOptionsMark);
    const bool kept = file_exists(mark);
    if (new_world && !chosen && !kept) set_aside(world);
    if (kept) DeleteFileW(widen(mark).c_str());
    for (Mod* m : mods_with_world_options()) load_world_values(m, world);
}

void world_options_join() {
    std::lock_guard<std::recursive_mutex> g(g_mu);
    g_kind = WorldKind::Joined;
    g_world.clear();
    g_reply.clear();
    g_answered = g_stopped = false;
    g_asks = 0;
    g_next_ask = 0;
    for (Mod* m : mods_with_world_options()) set_defaults(m);
}

void world_options_exit() {
    std::lock_guard<std::recursive_mutex> g(g_mu);
    if (g_kind == WorldKind::None) return;
    g_kind = WorldKind::None;
    g_world.clear();
    g_reply.clear();
    g_answered = g_stopped = false;
    for (Mod* m : mods_with_world_options()) set_defaults(m);
}

void world_options_attached(Mod* m) {
    std::lock_guard<std::recursive_mutex> g(g_mu);
    if (!m->config || !m->config->has_world_options()) return;
    if (g_kind == WorldKind::Local) {
        load_world_values(m, g_world);
    } else if (g_kind == WorldKind::Joined && g_answered) {
        auto res = parse_toml_double(g_reply);
        if (res) apply_reply(m, res.table(), true);
    }
}

void world_options_poll(uint64_t now_ms) {
    std::lock_guard<std::recursive_mutex> g(g_mu);
    if (g_kind != WorldKind::Joined || g_answered || g_stopped || now_ms < g_next_ask) return;
    if (mods_with_world_options().empty()) return;
    if (g_asks >= kWorldOptionAsks) {
        g_stopped = true;
        KWARN("world options: the server did not answer: they stay at their defaults (is the server's Kyubu older than this one?)");
        return;
    }
    const KyubuResult r = Channels::get().send(nullptr, KY_SIDE_CLIENT, kWorldOptionsChannel, KY_CONN_SERVER, nullptr, 0);
    if (r == KY_E_NO_REMOTE) {
        g_stopped = true;
        KWARN("world options: no join gate is in force, so the server cannot be asked: they stay at their defaults");
        return;
    }
    ++g_asks;
    g_next_ask = now_ms + kWorldOptionAskEveryMs;
}

void world_options_message(KyubuSide side, uint32_t from_conn, const std::vector<uint8_t>& data) {
    std::lock_guard<std::recursive_mutex> g(g_mu);
    if (side == KY_SIDE_SERVER) {
        if (g_kind != WorldKind::Local) return;   // no world yet: the player asks again
        const std::string text = reply_text();
        const KyubuResult r = Channels::get().send(nullptr, KY_SIDE_SERVER, kWorldOptionsChannel, from_conn, text.data(), (uint32_t)text.size());
        KINFO("world options: told connection %u those of world %s (result %d)", (unsigned)from_conn, g_world.c_str(), (int)r);
        return;
    }
    if (g_kind != WorldKind::Joined || from_conn != KY_CONN_SERVER) return;
    const std::string text(data.begin(), data.end());
    auto res = parse_toml_double(text);
    if (!res) {
        KWARN("world options: the server's answer was not understood");
        return;
    }
    const bool first = !g_answered;
    g_answered = true;
    g_reply = text;
    for (Mod* m : mods_with_world_options()) apply_reply(m, res.table(), first);
}

KyubuResult world_option_set_loaded(Mod* m, const OptionDecl& d, const OptValue& v, std::string* err) {
    std::lock_guard<std::recursive_mutex> g(g_mu);
    auto refuse = [&](KyubuResult r, const std::string& why) {
        Log::get().write(KY_LOG_WARN, m->id, current_side_tls(), "config: " + why);
        if (err) *err = why;
        return r;
    };
    if (g_kind == WorldKind::Joined) return refuse(KY_E_REFUSED, d.key + " belongs to the world: in a joined game the server decides it");
    if (g_kind == WorldKind::None) return refuse(KY_E_REFUSED, d.key + " belongs to a world: load one first");
    ModConfig view;
    make_view(view, *m->config, g_world);
    std::vector<std::string> warnings;
    view.load(true, warnings);
    log_warnings(m, warnings);
    std::string why;
    const KyubuResult r = view.set(d.key, v, &why, nullptr);
    if (r != KY_OK) return refuse(r, why);
    Log::get().write(KY_LOG_INFO, m->id, current_side_tls(),
                     "config: " + d.key + " = " + format_value(view.values[d.key]) + " (saved to " + view.display +
                         "; it applies at the next load of this world)");
    return KY_OK;
}

std::optional<OptValue> world_option_stored(Mod* m, const OptionDecl& d) {
    std::lock_guard<std::recursive_mutex> g(g_mu);
    if (g_kind != WorldKind::Local) return std::nullopt;
    ModConfig view;
    make_view(view, *m->config, g_world);
    std::vector<std::string> warnings;
    view.load(false, warnings);
    return view.values[d.key];
}

std::string world_option_line(Mod* m, const OptionDecl& d) {
    std::lock_guard<std::recursive_mutex> g(g_mu);
    std::string active;
    {
        std::lock_guard<std::recursive_mutex> c(m->config->mu);
        active = format_value(m->config->values[d.key]);
    }
    std::string note;
    if (g_kind == WorldKind::None) note = "no world is loaded";
    else if (g_kind == WorldKind::Joined) note = g_answered ? "the server's" : "the server has not answered";
    else note = "stored for this world: " + format_value(*world_option_stored(m, d));
    return fmt("  %s = %s  (world option, default %s; %s)", d.key.c_str(), active.c_str(), format_value(d.def).c_str(), note.c_str());
}

uint32_t world_option_total() {
    uint32_t n = 0;
    for (Mod* m : mods_with_world_options())
        for (auto& d : m->config->decls) n += d.world;
    return n;
}

bool world_option_at(uint32_t index, Mod** mod, size_t* decl) {
    for (Mod* m : mods_with_world_options())
        for (size_t i = 0; i < m->config->decls.size(); ++i) {
            if (!m->config->decls[i].world) continue;
            if (index-- == 0) {
                *mod = m;
                *decl = i;
                return true;
            }
        }
    return false;
}

KyubuResult world_option_read(const std::string& world, const std::string& mod_id, const std::string& key, std::string* out,
                              std::string* err) {
    std::lock_guard<std::recursive_mutex> g(g_mu);
    if (!valid_world_name(world)) { if (err) *err = "'" + world + "' is not a world name"; return KY_E_INVALID_ARG; }
    const OptionDecl* d = nullptr;
    Mod* m = option_of(mod_id, key, &d, err);
    if (!m) return KY_E_NOT_FOUND;
    // files beside a world that does not exist yet are an earlier world's, unless a screen has just written them
    if (!file_exists(world_db_path(world)) && !g_chosen.count(world)) {
        *out = plain_text(d->def);
        return KY_OK;
    }
    ModConfig view;
    make_view(view, *m->config, world);
    std::vector<std::string> warnings;
    view.load(false, warnings);
    log_warnings(m, warnings);
    *out = plain_text(view.values[key]);
    return KY_OK;
}

KyubuResult world_option_store(const std::string& world, const std::string& mod_id, const std::string& key,
                               const std::string& value, std::string* err) {
    std::lock_guard<std::recursive_mutex> g(g_mu);
    if (!valid_world_name(world)) { if (err) *err = "'" + world + "' is not a world name"; return KY_E_INVALID_ARG; }
    const OptionDecl* d = nullptr;
    Mod* m = option_of(mod_id, key, &d, err);
    if (!m) return KY_E_NOT_FOUND;
    OptValue v;
    if (!parse_value_text(*d, value, &v)) {
        const std::string why = key + " = " + value + " is not allowed (" + describe_allowed(*d) + ")";
        Log::get().write(KY_LOG_WARN, m->id, current_side_tls(), "world_option_store: " + why);
        if (err) *err = why;
        return KY_E_INVALID_ARG;
    }
    if (!file_exists(world_db_path(world)) && g_chosen.insert(world).second) set_aside(world);
    ModConfig view;
    make_view(view, *m->config, world);
    std::vector<std::string> warnings;
    view.load(true, warnings);
    log_warnings(m, warnings);
    std::string why;
    const KyubuResult r = view.set(key, v, &why, nullptr);
    if (r != KY_OK) {
        Log::get().write(KY_LOG_WARN, m->id, current_side_tls(), "world_option_store: " + why);
        if (err) *err = why;
        return r;
    }
    Log::get().write(KY_LOG_INFO, m->id, current_side_tls(), "world options: " + key + " = " + format_value(v) + " (saved to " + view.display + ")");
    return KY_OK;
}

void world_options_reset_for_tests() {
    std::lock_guard<std::recursive_mutex> g(g_mu);
    g_kind = WorldKind::None;
    g_world.clear();
    g_chosen.clear();
    g_reply.clear();
    g_answered = g_stopped = false;
    g_asks = 0;
    g_next_ask = 0;
}

}  // namespace kyubu
