#include "serverdirs.h"

#include <algorithm>

#include "config.h"
#include "config_edit.h"
#include "loader.h"
#include "log.h"
#include "manage.h"
#include "manifest.h"
#include "modconfig.h"
#include "server_folder.h"
#include "worldopts.h"

namespace kyubu {

namespace {

KyubuResult fail(std::string* err, KyubuResult r, const std::string& why) {
    if (err) *err = why;
    return r;
}

// The folder `name` under <game>/servers that the set-up script made.
KyubuResult open_folder(const std::string& name, std::string* dir, std::string* err) {
    if (!valid_server_folder_name(name)) return fail(err, KY_E_INVALID_ARG, "'" + name + "' is not a folder name");
    *dir = join_path(join_path(L().game_dir, "servers"), name);
    if (!file_exists(join_path(join_path(*dir, "kyubu"), kServerMarkerFile)))
        return fail(err, KY_E_NOT_FOUND, "there is no server folder servers/" + name);
    return KY_OK;
}

// A running program's file cannot be opened for writing.
bool server_running(const std::string& dir) {
    HANDLE h = CreateFileW(widen(join_path(dir, "Server.exe")).c_str(), GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_SHARING_VIOLATION;
    CloseHandle(h);
    return false;
}

// Deletes a file or a tree. A link to a folder is removed as a link: what it points at stays.
bool delete_tree(const std::string& path) {
    const std::wstring w = widen(path);
    const DWORD a = GetFileAttributesW(w.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return true;
    if (a & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(w.c_str(), a & ~FILE_ATTRIBUTE_READONLY);
    if (!(a & FILE_ATTRIBUTE_DIRECTORY)) return DeleteFileW(w.c_str()) != 0;
    bool ok = true;
    if (!(a & FILE_ATTRIBUTE_REPARSE_POINT))
        for (auto& n : list_dir(path)) ok = delete_tree(join_path(path, n)) && ok;
    return RemoveDirectoryW(w.c_str()) != 0 && ok;
}

bool copy_tree(const std::string& from, const std::string& to) {
    if (!dir_exists(from)) return CopyFileW(widen(from).c_str(), widen(to).c_str(), FALSE) != 0;
    if (!make_dirs(to)) return false;
    for (auto& n : list_dir(from))
        if (!copy_tree(join_path(from, n), join_path(to, n))) return false;
    return true;
}

// A package as the loader's scan takes one: a folder or a zip with a mod.toml.
bool is_package(const std::string& path) {
    const bool dir = dir_exists(path);
    if (!dir && !ends_with(lower(path), ".zip")) return false;
    std::string id;
    if (manage_package_id(path, &id)) return true;
    return dir && file_exists(join_path(path, "mod.toml"));   // a broken one is a package too
}

struct Move {
    std::string from, to;
};

bool move_now(std::vector<Move>& done, const std::string& from, const std::string& to) {
    if (!MoveFileExW(widen(from).c_str(), widen(to).c_str(), 0)) return false;
    done.push_back({from, to});
    return true;
}

void move_back(const std::vector<Move>& done) {
    for (auto it = done.rbegin(); it != done.rend(); ++it)
        if (!MoveFileExW(widen(it->to).c_str(), widen(it->from).c_str(), 0))
            KWARN("server folder: could not put %s back", it->from.c_str());
}

std::string text_of(const std::string& path) {
    auto d = read_file(path);
    return d ? std::string(d->begin(), d->end()) : std::string();
}

// Writes `text` over the folder's config.toml when the loader reads from it what `means` asks for.
bool write_config(const std::string& cfg, const std::string& text, const std::function<bool(const Config&)>& means) {
    const std::string tmp = cfg + ".new";
    if (!write_text(tmp, text)) return false;
    const Config read = Config::load(tmp);
    const bool ok = read.errors.empty() && means(read) &&
                    MoveFileExW(widen(tmp).c_str(), widen(cfg).c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
    if (!ok) DeleteFileW(widen(tmp).c_str());
    return ok;
}

// The folder's config.toml, or the release's default where it has none yet.
std::string config_text(const std::string& dir) {
    const std::string cfg = join_path(join_path(dir, "kyubu"), "config.toml");
    return file_exists(cfg) ? text_of(cfg) : text_of(join_path(join_path(dir, "kyubu"), "config.default.toml"));
}

// server.cfg holds the world's seed as one number.
bool read_seed(const std::string& dir, int32_t* seed) {
    const std::string text = trim(text_of(join_path(dir, "server.cfg")));
    if (text.empty()) return false;
    char* end = nullptr;
    const long long v = std::strtoll(text.c_str(), &end, 10);
    if (end == text.c_str() || v < INT32_MIN || v > INT32_MAX) return false;
    *seed = (int32_t)v;
    return true;
}

std::string world_of(int32_t seed) { return "server_" + std::to_string(seed); }

// Stored options of a world not made yet are marked, or the server would set them aside as an earlier world's.
bool keep_options(const std::string& dir, const std::string& world) {
    if (file_exists(world_db_path_in(dir, world))) return true;
    const std::string options = world_options_dir_in(dir, world);
    return make_dirs(options) && write_text(join_path(options, kKeepOptionsMark), "");
}

// The options of `mod` as the folder's server reads them: `view` gets the file of the option `key`'s scope.
KyubuResult folder_option(const std::string& dir, const std::string& mod, const std::string& key, ModConfig& view,
                          const OptionDecl** decl, std::string* world, std::string* err) {
    if (!valid_mod_id(mod)) return fail(err, KY_E_NOT_FOUND, "'" + mod + "' is not a mod id");
    std::string package, id;
    const std::string mods = join_path(dir, "mods");
    for (auto& n : list_dir(mods))
        if (manage_package_id(join_path(mods, n), &id) && id == mod) {
            package = join_path(mods, n);
            break;
        }
    if (package.empty() && !manage_installed_path(mod, &package)) return fail(err, KY_E_NOT_FOUND, "no package '" + mod + "'");
    const KyubuResult r = manage_package_options(package, &view);
    if (r != KY_OK) return fail(err, r, mod + (r == KY_E_NOT_FOUND ? " has no options" : ": its config.toml does not parse"));
    *decl = view.decl(key);
    if (!*decl) return fail(err, KY_E_NOT_FOUND, mod + " has no option '" + key + "'");
    if (!(*decl)->world) {
        view.path = join_path(join_path(join_path(dir, "kyubu"), "config"), mod + ".toml");
        view.display = "kyubu/config/" + mod + ".toml";
        return KY_OK;
    }
    int32_t seed = 0;
    if (!read_seed(dir, &seed)) return fail(err, KY_E_PHASE, key + " belongs to a world: set the folder's seed first");
    *world = world_of(seed);
    view.path = join_path(world_options_dir_in(dir, *world), mod + ".toml");
    view.display = "Save/world_" + *world + ".kyubu-options/" + mod + ".toml";
    view.world_file = true;
    return KY_OK;
}

}  // namespace

bool valid_server_folder_name(const std::string& name) {
    if (name.empty() || name.size() > 64 || name.back() == '.' || name.back() == ' ' || name.front() == ' ') return false;
    for (unsigned char c : name)
        if (c < 0x20 || std::strchr("\\/:*?\"<>|", c)) return false;
    return name != "." && name != "..";
}

KyubuResult server_folder_mods_set(const std::string& name, const std::vector<std::string>& ids, std::string* err) {
    std::string dir;
    if (const KyubuResult r = open_folder(name, &dir, err); r != KY_OK) return r;
    if (server_running(dir)) return fail(err, KY_E_CONFLICT, "the server in servers/" + name + " is running");

    std::vector<std::pair<std::string, std::string>> wanted;   // id, path in the game's mods
    for (const std::string& id : ids) {
        if (!valid_mod_id(id)) return fail(err, KY_E_INVALID_ARG, "'" + id + "' is not a mod id");
        if (std::any_of(wanted.begin(), wanted.end(), [&](auto& w) { return w.first == id; })) continue;
        std::string path;
        if (!manage_installed_path(id, &path)) return fail(err, KY_E_NOT_FOUND, "'" + id + "' is not installed");
        wanted.push_back({id, path});
    }

    const std::string mods = join_path(dir, "mods");
    const std::string tmp = join_path(join_path(dir, "kyubu"), "tmp");
    const std::string stage = join_path(tmp, "mods.new"), old = join_path(tmp, "mods.old");
    const std::string removed = join_path(join_path(join_path(dir, "kyubu"), "backup"), "server-mods");
    delete_tree(stage);
    delete_tree(old);
    if (!make_dirs(mods) || !make_dirs(stage) || !make_dirs(old)) return fail(err, KY_E_INTERNAL, "cannot make folders in servers/" + name);

    std::vector<std::string> names;   // the files and folders mods\ is to hold
    for (auto& w : wanted) {
        names.push_back(file_name(w.second));
        if (!copy_tree(w.second, join_path(stage, names.back()))) {
            delete_tree(stage);
            return fail(err, KY_E_INTERNAL, "cannot copy " + w.first + " into servers/" + name);
        }
    }

    // everything is copied: now swap. A move that fails puts the earlier ones back.
    std::vector<Move> done;
    auto give_up = [&](const std::string& why) {
        move_back(done);
        delete_tree(stage);
        return fail(err, KY_E_CONFLICT, why);
    };
    for (auto& n : list_dir(mods)) {
        const std::string path = join_path(mods, n);
        const bool replaced = std::any_of(names.begin(), names.end(), [&](auto& x) { return lower(x) == lower(n); });
        if (!replaced && !is_package(path)) continue;
        if (!replaced && (!make_dirs(removed) || !delete_tree(join_path(removed, n))))
            return give_up("cannot clear kyubu/backup/server-mods/" + n);
        if (!move_now(done, path, join_path(replaced ? old : removed, n))) return give_up("cannot move mods/" + n);
    }
    for (auto& n : names)
        if (!move_now(done, join_path(stage, n), join_path(mods, n))) return give_up("cannot put " + n + " into mods");
    delete_tree(stage);
    delete_tree(old);

    // a chosen mod that was turned off there is turned on
    const std::string cfg = join_path(join_path(dir, "kyubu"), "config.toml");
    for (auto& w : wanted) {
        if (!file_exists(cfg) || Config::load(cfg).is_enabled(w.first)) continue;
        const std::string text = toml_set_in_section(config_text(dir), "mods." + w.first, "enabled", "true");
        if (!write_config(cfg, text, [&](const Config& c) { return c.is_enabled(w.first); }))
            return fail(err, KY_E_UNSAFE, "kyubu/config.toml of servers/" + name + " turns " + w.first + " off and cannot be changed");
    }
    KINFO("server folder %s: %u mod(s) written", name.c_str(), (unsigned)wanted.size());
    return KY_OK;
}

KyubuResult server_folder_password_set(const std::string& name, const std::string& password, std::string* err) {
    std::string dir;
    if (const KyubuResult r = open_folder(name, &dir, err); r != KY_OK) return r;
    if (password.size() > kServerPasswordMax) return fail(err, KY_E_INVALID_ARG, "the password is too long");
    std::string literal = "\"";
    for (unsigned char c : password) {
        if (c < 0x20 || c == 0x7F) return fail(err, KY_E_INVALID_ARG, "the password holds a control character");
        if (c == '"' || c == '\\') literal += '\\';
        literal += (char)c;
    }
    literal += '"';
    const std::string cfg = join_path(join_path(dir, "kyubu"), "config.toml");
    const std::string text = toml_set_in_section(config_text(dir), "server", "password", literal);
    if (!write_config(cfg, text, [&](const Config& c) { return c.server_password == password && c.server_password_problem.empty(); }))
        return fail(err, KY_E_UNSAFE, "kyubu/config.toml of servers/" + name + " cannot be changed as it is");
    KINFO("server folder %s: password %s", name.c_str(), password.empty() ? "removed" : "set");
    return KY_OK;
}

KyubuResult server_folder_seed_set(const std::string& name, int32_t seed, std::string* err) {
    std::string dir;
    if (const KyubuResult r = open_folder(name, &dir, err); r != KY_OK) return r;
    if (!write_text(join_path(dir, "server.cfg"), std::to_string(seed)) || !keep_options(dir, world_of(seed)))
        return fail(err, KY_E_INTERNAL, "cannot write the world of servers/" + name);
    return KY_OK;
}

KyubuResult server_folder_seed_get(const std::string& name, int32_t* seed, bool* has_world, std::string* err) {
    std::string dir;
    if (const KyubuResult r = open_folder(name, &dir, err); r != KY_OK) return r;
    if (!read_seed(dir, seed)) return fail(err, KY_E_NOT_FOUND, "servers/" + name + " has no seed yet");
    *has_world = file_exists(world_db_path_in(dir, world_of(*seed)));
    return KY_OK;
}

KyubuResult server_folder_option_set(const std::string& name, const std::string& mod, const std::string& key,
                                     const std::string& value, std::string* err) {
    std::string dir, world;
    if (const KyubuResult r = open_folder(name, &dir, err); r != KY_OK) return r;
    ModConfig view;
    const OptionDecl* d = nullptr;
    if (const KyubuResult r = folder_option(dir, mod, key, view, &d, &world, err); r != KY_OK) return r;
    OptValue v;
    if (!parse_value_text(*d, value, &v) || !check_value(*d, v, nullptr))
        return fail(err, KY_E_INVALID_ARG, key + " = " + value + " is not allowed (" + describe_allowed(*d) + ")");
    if (!make_dirs(dir_of(view.path)) || (view.world_file && !keep_options(dir, world)))
        return fail(err, KY_E_INTERNAL, "cannot make " + view.display);
    std::vector<std::string> warnings;
    view.load(true, warnings);
    std::string why;
    if (const KyubuResult r = view.set(key, v, &why, nullptr); r != KY_OK) return fail(err, r, why);
    KINFO("server folder %s: %s %s = %s (%s)", name.c_str(), mod.c_str(), key.c_str(), format_value(v).c_str(), view.display.c_str());
    return KY_OK;
}

KyubuResult server_folder_option_get(const std::string& name, const std::string& mod, const std::string& key, std::string* out,
                                     std::string* err) {
    std::string dir, world;
    if (const KyubuResult r = open_folder(name, &dir, err); r != KY_OK) return r;
    ModConfig view;
    const OptionDecl* d = nullptr;
    const KyubuResult r = folder_option(dir, mod, key, view, &d, &world, err);
    if (r == KY_E_PHASE && d) {   // a world option before the folder has a seed
        *out = format_value(d->def);
        if (std::holds_alternative<std::string>(d->def)) *out = std::get<std::string>(d->def);
        return KY_OK;
    }
    if (r != KY_OK) return r;
    std::vector<std::string> warnings;
    view.load(false, warnings);
    const OptValue& v = view.values[key];
    const std::string* s = std::get_if<std::string>(&v);
    *out = s ? *s : format_value(v);
    return KY_OK;
}

}  // namespace kyubu
