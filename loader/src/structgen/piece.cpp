#include "structgen/piece.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>

#include "structgen/read.h"

namespace kyubu::structgen {

namespace {

using namespace detail;

bool read_connector(const toml::table& t, const std::string& where, Connector* c, Errors& e) {
    if (!check_keys(t, {"name", "kind", "facing", "at", "size", "tags"}, where, e)) return false;
    if (const toml::node* n = t.get("name")) {
        const auto* s = n->as_string();
        if (!s) return e.fail(where + "name must be a string");
        c->name = s->get();
    }
    const auto* k = t.get("kind") ? t.get("kind")->as_string() : nullptr;
    if (!k || k->get().empty()) return e.fail(where + "kind must be a non-empty string");
    c->kind = k->get();
    if (!t.contains("facing")) return e.fail(where + "facing is missing");
    if (!read_dir(t.get("facing"), where + "facing", &c->facing, e)) return false;
    if (!t.contains("at")) return e.fail(where + "at is missing");
    Vec3i at, size{1, 1, 1};
    if (!read_vec(t.get("at"), where + "at", &at, e)) return false;
    if (t.contains("size") && !read_vec(t.get("size"), where + "size", &size, e)) return false;
    if (size.x <= 0 || size.y <= 0 || size.z <= 0) return e.fail(where + "size must be positive");
    c->cells = {at, at + size};
    return read_strings(t.get("tags"), where + "tags", &c->tags, e);
}

int axis_of(Dir d) { return d == Dir::XPos || d == Dir::XNeg ? 0 : d == Dir::YPos || d == Dir::YNeg ? 1 : 2; }
int32_t comp(Vec3i v, int axis) { return axis == 0 ? v.x : axis == 1 ? v.y : v.z; }
bool positive(Dir d) { return d == Dir::XPos || d == Dir::YPos || d == Dir::ZPos; }

bool check_connector(const Piece& p, const Connector& c, size_t index, Errors& e) {
    const std::string who = "connector " + connector_label(c, index) + " at " + fmt_vec(c.cells.min) + " facing " +
                            dir_name(c.facing) + ": ";
    const Box model{{0, 0, 0}, p.size};
    if (intersection(model, c.cells) != c.cells) return e.fail(who + "its cells leave the model (size " + fmt_vec(p.size) + ")");
    const int axis = axis_of(c.facing);
    if (comp(c.cells.size(), axis) != 1) return e.fail(who + "it must be one cell thick along its facing");
    const int32_t want = positive(c.facing) ? comp(p.size, axis) - 1 : 0;
    if (comp(c.cells.min, axis) != want) {
        static const char* names[3] = {"x", "y", "z"};
        return e.fail(who + "it is not on the piece's " + dir_name(c.facing) + " face (" + names[axis] + " must be " +
                      std::to_string(want) + ")");
    }
    return true;
}

}  // namespace

bool is_marker_colour(Rgb c) {
    auto ok = [](uint8_t v) { return v == 0 || v == 127 || v == 255; };
    return !c.empty() && ok(c.r) && ok(c.g) && ok(c.b);
}

Rgb Piece::voxel(Vec3i c) const {
    if (c.x < 0 || c.y < 0 || c.z < 0 || c.x >= size.x || c.y >= size.y || c.z >= size.z) return {};
    const size_t i = (size_t(c.z) * size.y * size.x + size_t(c.y) * size.x + c.x) * 3;
    return {rgb[i], rgb[i + 1], rgb[i + 2]};
}

bool Piece::has_tag(std::string_view t) const { return std::find(tags.begin(), tags.end(), t) != tags.end(); }

std::string connector_label(const Connector& c, size_t index) {
    return c.name.empty() ? "#" + std::to_string(index + 1) : "'" + c.name + "'";
}

bool parse_piece(std::string_view name, const std::vector<uint8_t>& cub, std::string_view sidecar, const PieceContext& ctx,
                 Piece* out, std::string* err) {
    Errors e{"piece '" + std::string(name) + "': ", {}};
    auto done = [&](bool ok) {
        if (!ok && err) *err = e.first;
        return ok;
    };
    Piece p;
    p.name = std::string(name);

    // The model: three little-endian uint32 sizes, then an RGB triple per voxel (docs/assets.md).
    if (cub.size() < 12) return done(e.fail("the .cub is shorter than its 12-byte header"));
    auto rd = [&](size_t o) { return uint32_t(cub[o]) | uint32_t(cub[o + 1]) << 8 | uint32_t(cub[o + 2]) << 16 | uint32_t(cub[o + 3]) << 24; };
    const uint32_t sx = rd(0), sy = rd(4), sz = rd(8);
    if (sx == 0 || sy == 0 || sz == 0 || sx > 1024 || sy > 1024 || sz > 1024)
        return done(e.fail("the .cub has an invalid size " + std::to_string(sx) + "x" + std::to_string(sy) + "x" + std::to_string(sz)));
    if (cub.size() != 12 + size_t(sx) * sy * sz * 3) return done(e.fail("the .cub's length does not match its size"));
    p.size = {int32_t(sx), int32_t(sy), int32_t(sz)};
    p.rgb.assign(cub.begin() + 12, cub.end());

    // The sidecar.
    auto res = toml::parse(sidecar, std::string(name) + ".piece.toml");
    if (!res) return done(e.fail("sidecar line " + std::to_string(res.error().source().begin.line) + ": " +
                                 std::string(res.error().description())));
    const toml::table& t = res.table();
    if (!check_keys(t, {"tags", "weight", "max", "foundation", "connector", "marker"}, "", e)) return done(false);
    if (!read_strings(t.get("tags"), "tags", &p.tags, e)) return done(false);
    if (!read_uint(t.get("weight"), "weight", 0, 1000000, &p.weight, e)) return done(false);
    if (!read_uint(t.get("max"), "max", 0, 1000000, &p.max_count, e)) return done(false);
    if (!read_bool(t.get("foundation"), "foundation", &p.foundation, e)) return done(false);

    if (!each_table(t, "connector", "connector", e, [&](const toml::table& ct, size_t i) {
            Connector c;
            if (!read_connector(ct, "connector #" + std::to_string(i + 1) + ": ", &c, e)) return false;
            p.connectors.push_back(std::move(c));
            return true;
        }))
        return done(false);

    std::vector<MarkerRule> own;
    if (!read_marker_table(t, &own, e)) return done(false);

    // The table: the piece's entries, then the set's for colours the piece does not list.
    p.markers = own;
    if (ctx.set_markers)
        for (const MarkerRule& s : *ctx.set_markers)
            if (std::none_of(own.begin(), own.end(), [&](const MarkerRule& o) { return o.color == s.color; })) p.markers.push_back(s);

    // Connectors: on the surface, a known kind, no two sharing a cell.
    for (size_t i = 0; i < p.connectors.size(); ++i) {
        const Connector& c = p.connectors[i];
        if (!check_connector(p, c, i, e)) return done(false);
        if (ctx.kinds && std::find(ctx.kinds->begin(), ctx.kinds->end(), c.kind) == ctx.kinds->end())
            return done(e.fail("connector " + connector_label(c, i) + ": kind '" + c.kind + "' is not one of the structure's kinds"));
        for (size_t j = 0; j < i; ++j)   // one cell may open to two sides (a corner), not twice to one
            if (p.connectors[j].facing == c.facing && overlaps(p.connectors[j].cells, c.cells))
                return done(e.fail("connector " + connector_label(c, i) + " shares cells with connector " +
                                   connector_label(p.connectors[j], j)));
    }

    // Markers: every marker colour has an entry; a prop is one connected box of voxels of one colour.
    auto rule_of = [&](Rgb c) -> const MarkerRule* {
        for (const MarkerRule& m : p.markers)
            if (m.color == c) return &m;
        return nullptr;
    };
    const Vec3i S = p.size;
    auto index = [&](Vec3i c) { return (size_t(c.z) * S.y * S.x + size_t(c.y) * S.x + c.x); };
    std::vector<uint8_t> seen(size_t(S.x) * S.y * S.z, 0);
    std::vector<uint8_t> rgb = p.rgb;
    auto put = [&](Vec3i c, Rgb v) {
        const size_t i = index(c) * 3;
        rgb[i] = v.r, rgb[i + 1] = v.g, rgb[i + 2] = v.b;
    };
    for (int32_t z = 0; z < S.z; ++z)
        for (int32_t y = 0; y < S.y; ++y)
            for (int32_t x = 0; x < S.x; ++x) {
                const Vec3i at{x, y, z};
                if (seen[index(at)]) continue;
                const Rgb c = p.voxel(at);
                if (c.empty()) continue;
                const MarkerRule* m = rule_of(c);
                if (!m) {
                    if (!is_marker_colour(c)) continue;
                    size_t count = 0;
                    for (size_t i = 0; i < seen.size(); ++i)
                        count += p.rgb[i * 3] == c.r && p.rgb[i * 3 + 1] == c.g && p.rgb[i * 3 + 2] == c.b;
                    return done(e.fail("marker colour " + fmt_rgb(c) + " (" + std::to_string(count) + " voxels, the first at " +
                                       fmt_vec(at) + ") has no entry in the marker table"));
                }
                if (m->prop.empty()) {
                    seen[index(at)] = 1;
                    put(at, m->block);
                    continue;
                }
                // Flood the voxels of this colour that touch by a face.
                Box box{at, at + Vec3i{1, 1, 1}};
                size_t count = 0;
                std::vector<Vec3i> todo{at};
                seen[index(at)] = 1;
                while (!todo.empty()) {
                    const Vec3i v = todo.back();
                    todo.pop_back();
                    ++count;
                    put(v, m->leaves);
                    box = unite(box, {v, v + Vec3i{1, 1, 1}});
                    for (int d = 0; d < 6; ++d) {
                        const Vec3i n = v + dir_vec(Dir(d));
                        if (n.x < 0 || n.y < 0 || n.z < 0 || n.x >= S.x || n.y >= S.y || n.z >= S.z) continue;
                        if (seen[index(n)] || !(p.voxel(n) == c)) continue;
                        seen[index(n)] = 1;
                        todo.push_back(n);
                    }
                }
                const Vec3i bs = box.size();
                if (count != size_t(bs.x) * bs.y * bs.z)
                    return done(e.fail("the '" + m->prop + "' marker (colour " + fmt_rgb(c) + ") at " + fmt_vec(box.min) +
                                       " is not a box: " + std::to_string(count) + " voxels in a " + std::to_string(bs.x) + "x" +
                                       std::to_string(bs.y) + "x" + std::to_string(bs.z) + " box"));
                p.props.push_back({m->prop, box, m->facing, m->params});
            }
    p.rgb = std::move(rgb);
    *out = std::move(p);
    return done(true);
}

bool load_piece(const std::string& cub_path, const PieceContext& ctx, Piece* out, std::string* err) {
    const size_t slash = cub_path.find_last_of("/\\");
    const std::string file = slash == std::string::npos ? cub_path : cub_path.substr(slash + 1);
    const std::string dir = slash == std::string::npos ? "" : cub_path.substr(0, slash + 1);
    if (file.size() <= 4 || file.compare(file.size() - 4, 4, ".cub") != 0) {
        if (err) *err = cub_path + ": a piece's model must be a .cub file";
        return false;
    }
    const std::string name = file.substr(0, file.size() - 4);
    std::ifstream fc(cub_path, std::ios::binary);
    if (!fc) {
        if (err) *err = "piece '" + name + "': cannot read " + cub_path;
        return false;
    }
    std::vector<uint8_t> cub((std::istreambuf_iterator<char>(fc)), std::istreambuf_iterator<char>());
    const std::string side_path = dir + name + ".piece.toml";
    std::ifstream fs(side_path, std::ios::binary);
    if (!fs) {
        if (err) *err = "piece '" + name + "': cannot read its sidecar " + side_path;
        return false;
    }
    std::stringstream ss;
    ss << fs.rdbuf();
    return parse_piece(name, cub, ss.str(), ctx, out, err);
}

}  // namespace kyubu::structgen
