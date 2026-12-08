#include "manifest.h"

#include <cmath>

#include "game.h"
#include "registry.h"
#include "toml_config.h"

namespace kyubu {

bool valid_mod_id(const std::string& id) {
    if (id.size() < 2 || id.size() > 32) return false;
    if (!(id[0] >= 'a' && id[0] <= 'z')) return false;
    for (char c : id)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
    return true;
}

uint32_t parse_sides(const std::vector<std::string>& names, bool* ok) {
    uint32_t m = 0;
    *ok = !names.empty();
    for (auto& n : names) {
        if (n == "client") m |= KY_SIDE_CLIENT;
        else if (n == "server") m |= KY_SIDE_SERVER;
        else *ok = false;
    }
    return m;
}

static std::vector<std::string> strings(toml::node_view<toml::node> n) {
    std::vector<std::string> out;
    if (auto a = n.as_array())
        for (auto& e : *a) if (auto s = e.value<std::string>()) out.push_back(*s);
    return out;
}

static bool parse_deps(toml::table* t, const char* key, std::vector<Dependency>& out, std::vector<std::string>& errors,
                       const std::string& src) {
    if (!t) return true;
    bool ok = true;
    for (auto& [k, v] : *t) {
        Dependency d;
        d.id = std::string(k.str());
        std::string req;
        if (auto s = v.value<std::string>()) req = *s;
        else if (auto dt = v.as_table()) {
            req = (*dt)["version"].value_or(std::string("*"));
            d.optional = (*dt)["optional"].value_or(false);
        } else {
            errors.push_back(src + ": key '" + key + "." + d.id + "': expected a version string or table");
            ok = false;
            continue;
        }
        auto r = VersionReq::parse(req);
        if (!r) {
            errors.push_back(src + ": key '" + key + "." + d.id + "': invalid version requirement '" + req + "'");
            ok = false;
            continue;
        }
        d.req = *r;
        out.push_back(d);
    }
    return ok;
}

// The cube::EntityType value of a race name written in any case ("dragon" is DRAGON); -1 for none.
static int32_t race_by_name(const std::string& name) {
    const std::string want = lower(name);
    for (int32_t v = 0; v < 256; ++v)
        if (const char* n = game::enum_value_name("cube::EntityType", v))
            if (lower(n) == want) return v;
    return -1;
}

static void parse_kinds(toml::table& t, Manifest& m, std::vector<std::string>& errors, const std::string& src) {
    auto node = t["creature_kind"];
    if (!node) return;
    auto list = node.as_array();
    if (!list || !list->is_array_of_tables()) {
        errors.push_back(src + ": key 'creature_kind': expected [[creature_kind]] tables");
        return;
    }
    for (auto& item : *list) {
        toml::table& k = *item.as_table();
        CreatureKindDecl d;
        d.id = k["id"].value_or(std::string());
        const std::string at = src + ": creature_kind '" + d.id + "'";
        if (!valid_entry_name(d.id) || d.id.find_first_of("/.#") != std::string::npos)
            errors.push_back(at + ": key 'id': expected 1 to 64 of a-z, 0-9, '_' and '-'");
        for (const CreatureKindDecl& o : m.creature_kinds)
            if (o.id == d.id) errors.push_back(at + ": the id is declared twice");
        d.name = k["name"].value_or(std::string());
        if (d.name.empty() || d.name.size() > 15) errors.push_back(at + ": key 'name': expected 1 to 15 characters");
        for (unsigned char c : d.name)
            if (c < 0x20 || c > 0x7E) {
                errors.push_back(at + ": key 'name': only printable ASCII characters");
                break;
            }
        d.body = k["body"].value_or(std::string());
        if (d.body.empty()) errors.push_back(at + ": key 'body' is required: the name of a body the mod defines");
        if (auto like = k["like"]) {
            const std::string name = like.value_or(std::string());
            d.like = race_by_name(name);
            if (d.like < 0) errors.push_back(at + ": key 'like': '" + name + "' is not a creature type of the game");
        }
        auto size = k["size"].as_array();
        bool ok = size && size->size() == 3;
        for (size_t i = 0; ok && i < 3; ++i) {
            const double v = (*size)[i].value_or(0.0);
            ok = v >= 0.05 && v <= 64.0;
            d.size[i] = float(v);
        }
        if (!ok) errors.push_back(at + ": key 'size': expected three numbers from 0.05 to 64 (blocks)");
        const double scale = k["scale"].value_or(0.0);
        if (!(scale >= 0.001 && scale <= 8.0)) errors.push_back(at + ": key 'scale': expected a number from 0.001 to 8 (blocks a voxel of the body)");
        d.scale = float(scale);
        if (auto clip = k["clip"]) {
            d.clip = clip.value_or(std::string());
            if (d.clip.empty()) errors.push_back(at + ": key 'clip': expected the name of a clip of the body");
        }
        m.creature_kinds.push_back(std::move(d));
    }
    if (!m.creature_kinds.empty() && !m.gate)
        errors.push_back(src + ": key 'gate': a mod with a [[creature_kind]] must set gate = true");
}

std::optional<Manifest> Manifest::parse(const std::string& text, const std::string& src,
                                        std::vector<std::string>& errors) {
    auto res = toml::parse(text, src);
    if (!res) { errors.push_back(fmt_toml_error(res.error())); return std::nullopt; }
    auto& t = res.table();
    Manifest m;
    size_t before = errors.size();

    m.id = t["id"].value_or(std::string());
    if (m.id.empty()) errors.push_back(src + ": key 'id' is required");
    else if (!valid_mod_id(m.id))
        errors.push_back(src + ": key 'id': '" + m.id + "' must match ^[a-z][a-z0-9_]{1,31}$");

    m.name = t["name"].value_or(std::string());
    if (m.name.empty()) errors.push_back(src + ": key 'name' is required");

    std::string ver = t["version"].value_or(std::string());
    if (auto v = Version::parse(ver)) m.version = *v;
    else errors.push_back(src + ": key 'version': '" + ver + "' is not a semantic version (e.g. 1.0.0)");

    std::string api = t["kyubu"].value_or(std::string());
    if (auto r = VersionReq::parse(api)) m.api_req = *r;
    else errors.push_back(src + ": key 'kyubu': required loader API version range missing or invalid ('" + api + "')");

    bool sides_ok;
    m.sides = parse_sides(strings(t["sides"]), &sides_ok);
    if (!sides_ok) errors.push_back(src + ": key 'sides': expected a non-empty array of \"client\" and/or \"server\"");

    m.authors = strings(t["authors"]);
    m.description = t["description"].value_or(std::string());
    m.load_after = strings(t["load_after"]);
    m.replaces = strings(t["replaces"]);
    for (auto& old : m.replaces)
        if (!valid_mod_id(old) || old == m.id) errors.push_back(src + ": key 'replaces': '" + old + "' is not another mod's id");
    m.load_before = strings(t["load_before"]);
    m.requires_server = t["requires_server"].value_or(false);
    m.assets = t["assets"].value_or(std::string("assets"));
    m.symbols = t["symbols"].value_or(std::string("symbols"));
    m.trust = t["trust"].value_or(std::string("full"));
    if (m.trust != "full" && m.trust != "restricted") errors.push_back(src + ": key 'trust': must be \"full\" or \"restricted\"");
    m.gate = t["gate"].value_or(false);
    m.manage_mods = t["manage_mods"].value_or(false);   // 1.2: an optional bool, false by default
    parse_kinds(t, m, errors, src);

    parse_deps(t["dependencies"].as_table(), "dependencies", m.dependencies, errors, src);
    parse_deps(t["incompatible"].as_table(), "incompatible", m.incompatible, errors, src);

    for (const char* sect : {"native", "scripts"}) {
        if (auto nt = t[sect].as_table()) {
            for (auto& [k, v] : *nt) {
                std::string key(k.str());
                if (key != "client" && key != "server" && key != "common") {
                    errors.push_back(src + ": key '" + sect + "." + key + "': must be client, server or common");
                    continue;
                }
                auto s = v.value<std::string>();
                if (!s) { errors.push_back(src + ": key '" + sect + "." + key + "': expected a path"); continue; }
                (strcmp(sect, "native") == 0 ? m.native : m.scripts)[key] = *s;
            }
        }
    }
    if (errors.size() != before) return std::nullopt;
    return m;
}

}  // namespace kyubu
