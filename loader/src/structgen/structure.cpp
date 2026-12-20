#include "structgen/structure.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "structgen/read.h"

namespace kyubu::structgen {

namespace {

using namespace detail;

constexpr std::string_view kSuffix = ".structure.toml";

// A chance in [0, 1], integer or float, as millionths.
bool read_chance(const toml::node* n, const std::string& key, uint32_t* out, Errors& e) {
    if (!n) return true;
    double v = 0;
    if (n->is_integer()) v = double(n->as_integer()->get());
    else if (n->is_floating_point()) v = n->as_floating_point()->get();
    else return e.fail(key + " must be a number from 0 to 1");
    if (!(v >= 0.0 && v <= 1.0)) return e.fail(key + " must be a number from 0 to 1");
    *out = uint32_t(std::llround(v * 1000000.0));
    return true;
}

bool read_range(const toml::node* n, const std::string& key, int32_t lo, int32_t hi, int32_t* a, int32_t* b, Errors& e) {
    std::vector<int64_t> v;
    const std::string why = key + " must be [low, high] with " + std::to_string(lo) + " <= low <= high <= " + std::to_string(hi);
    if (!read_ints(n, 2, &v) || v[0] < lo || v[1] > hi || v[0] > v[1]) return e.fail(why);
    *a = int32_t(v[0]), *b = int32_t(v[1]);
    return true;
}

const toml::table* sub_table(const toml::table& t, const char* key, Errors& e, bool* ok) {
    const toml::node* n = t.get(key);
    *ok = true;
    if (!n) return nullptr;
    const toml::table* s = n->as_table();
    if (!s) *ok = e.fail(std::string(key) + " must be a table ([" + key + "])");
    return s;
}

bool read_growth(const toml::table& g, Growth* out, Errors& e) {
    const std::string w = "growth.";
    if (!check_keys(g, {"budget", "depth", "branch", "tries", "layout_tries", "reach", "height", "cap", "follow", "weights",
                        "require"},
                    "growth: ", e))
        return false;
    if (!read_uint(g.get("budget"), w + "budget", 1, 1000, &out->budget, e)) return false;
    if (!read_uint(g.get("depth"), w + "depth", 1, 100, &out->depth, e)) return false;
    if (!read_chance(g.get("branch"), w + "branch", &out->branch_ppm, e)) return false;
    if (!read_uint(g.get("tries"), w + "tries", 1, 1000, &out->tries, e)) return false;
    if (!read_uint(g.get("layout_tries"), w + "layout_tries", 1, 100, &out->layout_tries, e)) return false;
    if (!read_int(g.get("reach"), w + "reach", 1, 4096, &out->reach, e)) return false;
    if (g.contains("height") && !read_range(g.get("height"), w + "height", -4096, 4096, &out->z_min, &out->z_max, e)) return false;

    auto each_entry = [&](const char* key, auto&& fn) {
        const toml::node* n = g.get(key);
        if (!n) return true;
        const toml::table* t = n->as_table();
        if (!t) return e.fail(w + key + " must be a table ([growth." + key + "])");
        for (auto&& [k, v] : *t)
            if (!fn(std::string(k.str()), v, w + key + "." + std::string(k.str()))) return false;
        return true;
    };
    if (!each_entry("cap", [&](const std::string& kind, const toml::node& v, const std::string& key) {
            std::string piece;
            if (!read_name(&v, key, &piece, e)) return false;
            out->caps.emplace_back(kind, piece);
            return true;
        }))
        return false;
    if (!each_entry("follow", [&](const std::string& tag, const toml::node& v, const std::string& key) {
            std::vector<std::string> next;
            if (!read_strings(&v, key, &next, e)) return false;
            if (next.empty()) return e.fail(key + " must list at least one tag");
            out->follow.emplace_back(tag, std::move(next));
            return true;
        }))
        return false;
    if (!each_entry("weights", [&](const std::string& piece, const toml::node& v, const std::string& key) {
            uint32_t weight = 0;
            if (!read_uint(&v, key, 0, 1000000, &weight, e)) return false;
            out->weights.emplace_back(piece, weight);
            return true;
        }))
        return false;
    const toml::node* req = g.get("require");
    if (req && !req->is_array_of_tables()) return e.fail(w + "require must be written as [[growth.require]] tables");
    if (req) {
        size_t i = 0;
        for (const toml::node& x : *req->as_array()) {
            const toml::table& rt = *x.as_table();
            const std::string where = w + "require #" + std::to_string(++i) + ": ";
            if (!check_keys(rt, {"tag", "piece", "count", "min_depth"}, where, e)) return false;
            Requirement r;
            if (rt.contains("tag") == rt.contains("piece")) return e.fail(where + "needs exactly one of 'tag' and 'piece'");
            if (rt.contains("tag") && !read_name(rt.get("tag"), where + "tag", &r.tag, e)) return false;
            if (rt.contains("piece") && !read_name(rt.get("piece"), where + "piece", &r.piece, e)) return false;
            if (!read_uint(rt.get("count"), where + "count", 1, 1000, &r.count, e)) return false;
            if (!read_uint(rt.get("min_depth"), where + "min_depth", 0, 100, &r.min_depth, e)) return false;
            out->require.push_back(std::move(r));
        }
    }
    return true;
}

bool read_terrain(const toml::table& t, Terrain* out, Errors& e) {
    if (!check_keys(t, {"rule", "depth", "z", "clear"}, "terrain: ", e)) return false;
    std::string rule = "surface";
    if (t.contains("rule") && !read_name(t.get("rule"), "terrain.rule", &rule, e)) return false;
    if (rule == "surface") out->rule = TerrainRule::Surface;
    else if (rule == "buried") out->rule = TerrainRule::Buried;
    else if (rule == "fixed") out->rule = TerrainRule::Fixed;
    else return e.fail("terrain.rule must be \"surface\", \"buried\" or \"fixed\", not \"" + rule + "\"");
    const bool buried = out->rule == TerrainRule::Buried, fixed = out->rule == TerrainRule::Fixed;
    if (t.contains("depth") && !buried) return e.fail("terrain.depth is for the rule \"buried\" only");
    if (t.contains("z") && !fixed) return e.fail("terrain.z is for the rule \"fixed\" only");
    if (buried && !t.contains("depth")) return e.fail("terrain.depth is missing (the rule \"buried\" needs it)");
    if (fixed && !t.contains("z")) return e.fail("terrain.z is missing (the rule \"fixed\" needs it)");
    if (t.contains("clear") && out->rule != TerrainRule::Surface) return e.fail("terrain.clear is for the rule \"surface\" only");
    if (!read_int(t.get("depth"), "terrain.depth", 1, 1000, &out->depth, e)) return false;
    if (!read_int(t.get("clear"), "terrain.clear", 0, 16, &out->clear, e)) return false;
    return read_int(t.get("z"), "terrain.z", -100000, 100000, &out->z, e);
}

bool read_placement(const toml::table& t, Placement* out, Errors& e) {
    const std::string w = "placement.";
    std::string mode = "grid";
    if (t.contains("mode") && !read_name(t.get("mode"), w + "mode", &mode, e)) return false;
    if (mode == "vanilla_dungeon") {
        out->mode = PlacementMode::VanillaDungeon;
        if (!check_keys(t, {"mode", "biomes", "weight", "level", "title", "area"}, "placement (mode \"vanilla_dungeon\"): ", e)) return false;
        if (!t.contains("biomes")) return e.fail(w + "biomes is missing (the mode \"vanilla_dungeon\" needs it)");
        std::vector<std::string> names;
        if (!read_strings(t.get("biomes"), w + "biomes", &names, e)) return false;
        if (names.empty()) return e.fail(w + "biomes must list at least one biome");
        out->biomes = 0;
        for (const std::string& n : names) {
            int b = 0;
            while (b < kBiomeCount && n != kBiomeNames[b]) ++b;
            if (b == kBiomeCount) return e.fail(w + "biomes: '" + n + "' is not a biome (snow, normal, desert, jungle, lava, ocean)");
            if (out->biomes & (1u << b)) return e.fail(w + "biomes lists '" + n + "' twice");
            out->biomes |= 1u << b;
        }
        if (!read_uint(t.get("weight"), w + "weight", 1, kMaxPoolWeight, &out->weight, e)) return false;
        if (t.contains("level")) {
            if (!read_range(t.get("level"), w + "level", 0, 100000, &out->level_min, &out->level_max, e)) return false;
            out->has_level = true;
        }
        if (t.contains("title")) {
            if (!read_name(t.get("title"), w + "title", &out->title, e)) return false;
            if (out->title.size() > 64) return e.fail(w + "title is longer than 64 bytes");
            size_t at = 0;
            for (const char c : out->title) {
                if ((unsigned char)c < 0x20 || c == 0x7f) return e.fail(w + "title has a control character");
                at += c == '@';
            }
            if (at > 1) return e.fail(w + "title has more than one '@'");
        }
        if (t.contains("area") && !read_int(t.get("area"), w + "area", 1, kClaimMaxArea, &out->area, e)) return false;
        return true;
    }
    if (mode != "grid") return e.fail(w + "mode must be \"grid\" or \"vanilla_dungeon\", not \"" + mode + "\"");
    if (!check_keys(t, {"mode", "spacing", "chance", "under_water", "height", "slope", "rise"}, "placement: ", e)) return false;
    if (!read_uint(t.get("spacing"), w + "spacing", 1, 64, &out->spacing, e)) return false;
    if (!read_chance(t.get("chance"), w + "chance", &out->chance_ppm, e)) return false;
    if (!read_bool(t.get("under_water"), w + "under_water", &out->under_water, e)) return false;
    if (t.contains("height")) {
        if (!read_range(t.get("height"), w + "height", -100000, 100000, &out->height_min, &out->height_max, e)) return false;
        out->has_height = true;
    }
    if (!read_int(t.get("rise"), w + "rise", 0, 100000, &out->rise, e)) return false;
    return read_int(t.get("slope"), w + "slope", 0, 100000, &out->slope, e);
}

bool read_props(const toml::table& t, std::vector<PropTable>* out, Errors& e) {
    for (auto&& [k, v] : t) {
        PropTable p;
        p.kind = std::string(k.str());
        const std::string w = "props." + p.kind;
        const toml::table* pt = v.as_table();
        if (!pt) return e.fail(w + " must be a table ([" + w + "])");
        if (!check_keys(*pt, {"becomes", "params", "choice"}, w + ": ", e)) return false;
        std::string becomes;
        if (!read_name(pt->get("becomes"), w + ".becomes", &becomes, e)) return false;
        if (becomes == "object") p.becomes = PropBecomes::Object;
        else if (becomes == "light") p.becomes = PropBecomes::Light;
        else if (becomes == "spawn") p.becomes = PropBecomes::Spawn;
        else if (becomes == "none") p.becomes = PropBecomes::None;
        else if (becomes == "model") p.becomes = PropBecomes::Model;
        else return e.fail(w + ".becomes must be \"object\", \"light\", \"spawn\", \"model\" or \"none\", not \"" + becomes + "\"");
        if (!read_params(pt->get("params"), w + ".params", &p.params, e)) return false;
        if (!each_table(*pt, "choice", w + ".choice", e, [&](const toml::table& ct, size_t i) {
                const std::string where = w + ".choice #" + std::to_string(i + 1) + ": ";
                if (!check_keys(ct, {"weight", "params"}, where, e)) return false;
                PropChoice c;
                if (!read_uint(ct.get("weight"), where + "weight", 0, 1000000, &c.weight, e)) return false;
                if (!read_params(ct.get("params"), where + "params", &c.params, e)) return false;
                p.choices.push_back(std::move(c));
                return true;
            }))
            return false;
        if (!p.choices.empty() &&
            std::all_of(p.choices.begin(), p.choices.end(), [](const PropChoice& c) { return c.weight == 0; }))
            return e.fail(w + ".choice: every weight is 0");
        out->push_back(std::move(p));
    }
    return true;
}

bool has_name(const std::vector<std::string>& v, std::string_view s) { return std::find(v.begin(), v.end(), s) != v.end(); }

}  // namespace

const char* terrain_rule_name(TerrainRule r) {
    switch (r) {
    case TerrainRule::Surface: return "surface";
    case TerrainRule::Buried: return "buried";
    case TerrainRule::Fixed: return "fixed";
    }
    return "?";
}

const char* prop_becomes_name(PropBecomes b) {
    switch (b) {
    case PropBecomes::Object: return "object";
    case PropBecomes::Light: return "light";
    case PropBecomes::Spawn: return "spawn";
    case PropBecomes::None: return "none";
    case PropBecomes::Model: return "model";
    }
    return "?";
}

std::string structure_id_of(std::string_view path) {
    const size_t slash = path.find_last_of("/\\");
    std::string_view file = slash == std::string_view::npos ? path : path.substr(slash + 1);
    if (file.size() <= kSuffix.size() || file.substr(file.size() - kSuffix.size()) != kSuffix) return {};
    return std::string(file.substr(0, file.size() - kSuffix.size()));
}

int Structure::find_piece(std::string_view name) const {
    for (size_t i = 0; i < pieces.size(); ++i)
        if (pieces[i].name == name) return int(i);
    return -1;
}

int Structure::find_kind(std::string_view kind) const {
    for (size_t i = 0; i < def.kinds.size(); ++i)
        if (def.kinds[i] == kind) return int(i);
    return -1;
}

const PropTable* Structure::prop_table(std::string_view kind) const {
    for (const PropTable& p : def.props)
        if (p.kind == kind) return &p;
    return nullptr;
}

bool parse_structure(std::string_view file, std::string_view text, StructureDef* out, std::string* err) {
    Errors e{std::string(file) + ": ", {}};
    auto done = [&](bool ok) {
        if (!ok && err) *err = e.first;
        return ok;
    };
    StructureDef d;
    d.file = std::string(file);
    d.id = structure_id_of(file);
    if (d.id.empty()) return done(e.fail("a structure's file name must end in .structure.toml"));
    for (char c : d.id)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return done(e.fail("the structure id '" + d.id + "' may hold only a-z, 0-9, _ and -"));

    auto res = toml::parse(text, std::string(file));
    if (!res)
        return done(e.fail("line " + std::to_string(res.error().source().begin.line) + ": " + std::string(res.error().description())));
    const toml::table& t = res.table();
    if (!check_keys(t, {"kinds", "pieces", "start", "grid", "growth", "terrain", "placement", "marker", "props"}, "", e))
        return done(false);

    if (!t.contains("kinds")) return done(e.fail("kinds is missing"));
    if (!read_strings(t.get("kinds"), "kinds", &d.kinds, e)) return done(false);
    if (d.kinds.empty()) return done(e.fail("kinds must list at least one connector kind"));
    for (size_t i = 0; i < d.kinds.size(); ++i)
        for (size_t j = 0; j < i; ++j)
            if (d.kinds[i] == d.kinds[j]) return done(e.fail("kinds lists '" + d.kinds[i] + "' twice"));
    if (!t.contains("pieces")) return done(e.fail("pieces is missing"));
    if (!read_strings(t.get("pieces"), "pieces", &d.piece_dirs, e)) return done(false);
    if (d.piece_dirs.empty()) return done(e.fail("pieces must list at least one folder"));
    if (!read_name(t.get("start"), "start", &d.start, e)) return done(false);
    if (!read_uint(t.get("grid"), "grid", 0, 256, &d.grid, e)) return done(false);

    bool ok = true;
    if (const toml::table* g = sub_table(t, "growth", e, &ok); g && !read_growth(*g, &d.growth, e)) return done(false);
    if (!ok) return done(false);
    if (const toml::table* g = sub_table(t, "terrain", e, &ok); g && !read_terrain(*g, &d.terrain, e)) return done(false);
    if (!ok) return done(false);
    if (const toml::table* g = sub_table(t, "placement", e, &ok); g && !read_placement(*g, &d.placement, e)) return done(false);
    if (!ok) return done(false);
    if (d.placement.rise >= 0 && d.terrain.rule != TerrainRule::Surface)
        return done(e.fail("placement.rise is for the terrain rule \"surface\" only (it is measured from the ground at the anchor)"));
    if (d.placement.mode == PlacementMode::VanillaDungeon && d.growth.reach > kClaimMaxReach)
        return done(e.fail("growth.reach must be at most " + std::to_string(kClaimMaxReach) +
                           " with placement.mode \"vanilla_dungeon\" (the dungeon zone and one zone around it)"));
    if (!read_marker_table(t, &d.markers, e)) return done(false);
    if (const toml::table* g = sub_table(t, "props", e, &ok); g && !read_props(*g, &d.props, e)) return done(false);
    if (!ok) return done(false);

    for (const auto& [kind, piece] : d.growth.caps)
        if (!has_name(d.kinds, kind)) return done(e.fail("growth.cap." + kind + ": '" + kind + "' is not one of the kinds"));
    for (const std::string& k : d.kinds)
        if (std::none_of(d.growth.caps.begin(), d.growth.caps.end(), [&](const auto& c) { return c.first == k; }))
            return done(e.fail("growth.cap." + k + " is missing: every kind needs the piece that closes an open connector"));
    *out = std::move(d);
    return done(true);
}

bool link_structure(StructureDef def, std::vector<Piece> pieces, Structure* out, std::string* err) {
    Errors e{def.file + ": ", {}};
    auto done = [&](bool ok) {
        if (!ok && err) *err = e.first;
        return ok;
    };
    Structure s;
    s.def = std::move(def);
    s.pieces = std::move(pieces);
    const StructureDef& d = s.def;
    if (s.pieces.empty()) return done(e.fail("pieces: the folders hold no piece (a <name>.cub with its <name>.piece.toml)"));
    for (size_t i = 0; i < s.pieces.size(); ++i)
        for (size_t j = 0; j < i; ++j)
            if (s.pieces[i].name == s.pieces[j].name)
                return done(e.fail("pieces: two pieces are named '" + s.pieces[i].name + "'"));
    auto any_tag = [&](const std::string& tag) {
        return std::any_of(s.pieces.begin(), s.pieces.end(), [&](const Piece& p) { return p.has_tag(tag); });
    };
    auto piece_index = [&](const std::string& key, const std::string& name, uint32_t* idx) {
        const int i = s.find_piece(name);
        if (i < 0) return e.fail(key + ": no piece is named '" + name + "'");
        *idx = uint32_t(i);
        return true;
    };

    if (!piece_index("start", d.start, &s.start)) return done(false);
    if (s.pieces[s.start].connectors.empty())
        return done(e.fail("start: piece '" + d.start + "' has no connector, so nothing can grow from it"));
    if (d.terrain.clear > 0) {
        const Vec3i& sz = s.pieces[s.start].size;
        const int32_t half = (std::max(sz.x, sz.y) + 1) / 2;
        if (half + d.terrain.clear > d.growth.reach)
            return done(e.fail("terrain.clear: " + std::to_string(d.terrain.clear) + " plus half the start piece (" + std::to_string(half) +
                               ") is beyond growth.reach " + std::to_string(d.growth.reach)));
    }

    s.cap_of_kind.assign(d.kinds.size(), 0);
    for (const auto& [kind, name] : d.growth.caps) {
        const std::string key = "growth.cap." + kind;
        uint32_t idx = 0;
        if (!piece_index(key, name, &idx)) return done(false);
        const Piece& p = s.pieces[idx];
        if (std::none_of(p.connectors.begin(), p.connectors.end(), [&](const Connector& c) { return c.kind == kind; }))
            return done(e.fail(key + ": piece '" + name + "' has no connector of kind '" + kind + "'"));
        if (p.connectors.size() != 1)
            return done(e.fail(key + ": piece '" + name + "' has " + std::to_string(p.connectors.size()) +
                               " connectors; a cap closes one connector and opens none"));
        s.cap_of_kind[size_t(s.find_kind(kind))] = idx;
    }

    for (const auto& [tag, next] : d.growth.follow) {
        if (!any_tag(tag)) return done(e.fail("growth.follow." + tag + ": no piece has the tag '" + tag + "'"));
        for (const std::string& n : next)
            if (!any_tag(n)) return done(e.fail("growth.follow." + tag + ": no piece has the tag '" + n + "'"));
    }

    s.weight.resize(s.pieces.size());
    for (size_t i = 0; i < s.pieces.size(); ++i) s.weight[i] = s.pieces[i].weight;
    for (const auto& [name, w] : d.growth.weights) {
        uint32_t idx = 0;
        if (!piece_index("growth.weights." + name, name, &idx)) return done(false);
        s.weight[idx] = w;
    }

    for (size_t i = 0; i < d.growth.require.size(); ++i) {
        const Requirement& r = d.growth.require[i];
        const std::string key = "growth.require #" + std::to_string(i + 1);
        if (!r.piece.empty()) {
            uint32_t idx = 0;
            if (!piece_index(key + ".piece", r.piece, &idx)) return done(false);
        } else if (!any_tag(r.tag)) {
            return done(e.fail(key + ".tag: no piece has the tag '" + r.tag + "'"));
        }
        if (r.min_depth > d.growth.depth)
            return done(e.fail(key + ".min_depth: " + std::to_string(r.min_depth) + " is beyond growth.depth " +
                               std::to_string(d.growth.depth)));
    }

    for (const Piece& p : s.pieces)
        for (const PieceProp& pr : p.props)
            if (!s.prop_table(pr.kind))
                return done(e.fail("props." + pr.kind + " is missing: piece '" + p.name + "' has a '" + pr.kind + "' marker"));

    *out = std::move(s);
    return done(true);
}

bool load_structure(const std::string& path, Structure* out, std::string* err) {
    namespace fs = std::filesystem;
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        if (err) *err = path + ": cannot read the file";
        return false;
    }
    std::stringstream ss;
    ss << f.rdbuf();
    StructureDef def;
    if (!parse_structure(path, ss.str(), &def, err)) return false;

    // Paths stay UTF-8 strings; std::filesystem only lists the folders.
    auto to_path = [](const std::string& u) { return fs::path(std::u8string(u.begin(), u.end())); };
    const size_t slash = path.find_last_of("/\\");
    const std::string base = slash == std::string::npos ? "" : path.substr(0, slash + 1);
    std::vector<Piece> pieces;
    const PieceContext ctx{&def.kinds, &def.markers};
    for (const std::string& dir : def.piece_dirs) {
        const std::string folder = base + dir;
        std::error_code ec;
        if (!fs::is_directory(to_path(folder), ec)) {
            if (err) *err = path + ": pieces: the folder '" + dir + "' does not exist";
            return false;
        }
        std::vector<std::string> cubs;   // file names
        for (const fs::directory_entry& de : fs::directory_iterator(to_path(folder), ec))
            if (de.is_regular_file(ec) && de.path().extension() == ".cub") {
                const std::u8string n = de.path().filename().u8string();
                cubs.emplace_back(n.begin(), n.end());
            }
        if (ec) {
            if (err) *err = path + ": pieces: cannot list the folder '" + dir + "': " + ec.message();
            return false;
        }
        std::sort(cubs.begin(), cubs.end());   // the piece order, so piece indices are the same on every machine
        for (const std::string& cub : cubs) {
            Piece p;
            std::string perr;
            if (!load_piece(folder + "/" + cub, ctx, &p, &perr)) {
                if (err) *err = path + ": pieces: " + perr;
                return false;
            }
            pieces.push_back(std::move(p));
        }
    }
    return link_structure(std::move(def), std::move(pieces), out, err);
}

}  // namespace kyubu::structgen
