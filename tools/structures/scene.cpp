// kyubu-structures, what the view draws (scene.h).
#include "scene.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>

#include "structgen/placement.h"
#include "structgen/rng.h"

namespace kstructures {

namespace fs = std::filesystem;
using kanimator::MeshVertex;

namespace {
fs::path to_path(const std::string& u) { return fs::path(std::u8string(u.begin(), u.end())); }
std::string from_path(const fs::path& p) {
    const std::u8string u = p.u8string();
    return std::string(u.begin(), u.end());
}
}  // namespace

using sg::Box;
using sg::Dir;
using sg::Vec3i;

// ---------------------------------------------------------------------------------------------------------------------------------
// Ground stand-ins

const char* ground_name(Ground g) {
    switch (g) {
        case Ground::Slope: return "slope";
        case Ground::Hills: return "hills";
        default: return "flat";
    }
}

bool ground_from_name(const std::string& name, Ground* out) {
    for (Ground g : {Ground::Flat, Ground::Slope, Ground::Hills})
        if (name == ground_name(g)) {
            *out = g;
            return true;
        }
    return false;
}

namespace {

int64_t lattice(int64_t i, int64_t j, uint64_t salt, int64_t amp) {
    const uint64_t h = sg::mix64(uint64_t(i) * 0x9E3779B97F4A7C15ull ^ sg::mix64(uint64_t(j) + salt));
    return int64_t(h % uint64_t(2 * amp + 1)) - amp;
}

// Value noise on a lattice of `step` columns, smoothstep between the lattice points, in integers.
int64_t value_noise(int32_t x, int32_t y, int64_t step, int64_t amp, uint64_t salt) {
    const int64_t i = sg::floor_div(x, step), j = sg::floor_div(y, step);
    const int64_t fx = x - i * step, fy = y - j * step;
    const int64_t s = step * step * step;
    const int64_t wx = fx * fx * (3 * step - 2 * fx), wy = fy * fy * (3 * step - 2 * fy);
    const int64_t v00 = lattice(i, j, salt, amp), v10 = lattice(i + 1, j, salt, amp);
    const int64_t v01 = lattice(i, j + 1, salt, amp), v11 = lattice(i + 1, j + 1, salt, amp);
    // each product of two weights is at most s * s; split the division so nothing overflows
    const int64_t a = (v00 * (s - wx) + v10 * wx) / step;   // at most amp * s / step
    const int64_t b = (v01 * (s - wx) + v11 * wx) / step;
    return (a * (s - wy) + b * wy) / (s * step * step);
}

int32_t hills(int32_t x, int32_t y) {
    return int32_t(value_noise(x, y, 32, 12, 0x51) + value_noise(x, y, 11, 4, 0x52));
}

}  // namespace

sg::GroundFn ground_fn(Ground g) {
    switch (g) {
        case Ground::Slope: return [](int32_t x, int32_t) { return int32_t(kGroundBase + sg::floor_div(x, 3)); };
        case Ground::Hills: {
            const int32_t at0 = hills(0, 0);
            return [at0](int32_t x, int32_t y) { return kGroundBase + hills(x, y) - at0; };
        }
        default: return [](int32_t, int32_t) { return kGroundBase; };
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Stamping

size_t Cells::index(Vec3i c) const {
    const Vec3i s = region.size();
    return size_t(c.x - region.min.x) + size_t(s.x) * (size_t(c.y - region.min.y) + size_t(s.y) * size_t(c.z - region.min.z));
}

namespace {

size_t cell_count(const Box& b) {
    if (b.empty()) return 0;
    const Vec3i s = b.size();
    return size_t(s.x) * size_t(s.y) * size_t(s.z);
}

void put(Cells& c, Vec3i at, CellKind k, uint32_t rgb, int owner) {
    if (!c.inside(at)) return;
    const size_t i = c.index(at);
    c.kind[i] = uint8_t(k);
    c.rgb[i] = k == CellKind::Empty ? 0 : rgb;
    c.owner[i] = int16_t(owner);
}

}  // namespace

Cells stamp(const sg::Structure& s, const sg::Layout& l, const sg::GroundFn& ground, int32_t margin) {
    Cells c;
    const Box b = sg::layout_bounds(l);
    if (b.empty()) return c;
    bool terrain = bool(ground);
    Box region = b;
    for (int pass = 0; pass < 3; ++pass) {
        region = b;
        if (terrain) {
            const int32_t m = pass == 0 ? margin : 0;
            region.min.x -= m;
            region.min.y -= m;
            region.max.x += m;
            region.max.y += m;
            int32_t lo = b.min.z, hi = b.max.z;
            for (int32_t y = region.min.y; y < region.max.y; ++y)
                for (int32_t x = region.min.x; x < region.max.x; ++x) {
                    const int32_t g = ground(x, y);
                    lo = std::min(lo, g);
                    hi = std::max(hi, g + 1);
                }
            region.min.z = lo - 3;
            region.max.z = hi + 1;
        }
        if (cell_count(region) <= kMaxCells) break;
        if (pass == 1) terrain = false;   // pass 2 has no terrain
    }
    if (cell_count(region) > kMaxCells) return c;
    c.region = region;
    const size_t n = cell_count(region);
    c.rgb.assign(n, 0);
    c.kind.assign(n, uint8_t(CellKind::Empty));
    c.owner.assign(n, -1);
    const Vec3i sz = region.size();

    if (terrain) {
        c.ground.resize(size_t(sz.x) * sz.y);
        for (int32_t y = region.min.y; y < region.max.y; ++y)
            for (int32_t x = region.min.x; x < region.max.x; ++x) {
                const int32_t g = ground(x, y);
                c.ground[size_t(x - region.min.x) + size_t(sz.x) * size_t(y - region.min.y)] = g;
                for (int32_t z = region.min.z; z <= g && z < region.max.z; ++z) {
                    const uint32_t rgb = z == g ? 0x5E9A48 : z >= g - 3 ? 0x80603F : 0x6E6E74;
                    put(c, {x, y, z}, CellKind::Terrain, rgb, -1);
                }
            }
    }
    for (size_t f = 0; f < l.fills.size(); ++f) {
        const sg::Fill& fill = l.fills[f];
        const Box box = sg::intersection(fill.box, region);
        if (box.empty()) continue;
        const bool air = fill.block.type == 0;
        const uint32_t rgb = (uint32_t(fill.block.r) << 16) | (uint32_t(fill.block.g) << 8) | fill.block.b;
        for (int32_t z = box.min.z; z < box.max.z; ++z)
            for (int32_t y = box.min.y; y < box.max.y; ++y)
                for (int32_t x = box.min.x; x < box.max.x; ++x)
                    put(c, {x, y, z}, air ? CellKind::Empty : CellKind::Fill, rgb, air ? -1 : int(f));
    }
    for (size_t i = 0; i < l.pieces.size(); ++i) {
        const sg::PlacedPiece& p = l.pieces[i];
        if (p.piece >= s.pieces.size()) continue;
        const sg::Piece& piece = s.pieces[p.piece];
        for (int32_t z = 0; z < piece.size.z; ++z)
            for (int32_t y = 0; y < piece.size.y; ++y)
                for (int32_t x = 0; x < piece.size.x; ++x) {
                    const sg::Rgb v = piece.voxel({x, y, z});
                    const Vec3i w = sg::placed_to_world(p, {x, y, z});
                    if (v.empty()) put(c, w, CellKind::Empty, 0, -1);
                    else put(c, w, CellKind::Piece, (uint32_t(v.r) << 16) | (uint32_t(v.g) << 8) | v.b, int(i));
                }
    }
    return c;
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Meshes

namespace {

uint32_t shade(uint32_t rgb, float k, uint8_t alpha) {
    const auto ch = [&](int sh) { return uint32_t(std::clamp(float((rgb >> sh) & 0xFF) * k, 0.0f, 255.0f)) << sh; };
    return (uint32_t(alpha) << 24) | ch(16) | ch(8) | ch(0);
}

void quad(Mesh& m, Vec3 a, Vec3 b, Vec3 c, Vec3 d, uint32_t argb) {
    for (const Vec3& v : {a, b, c, a, c, d}) m.tris.push_back({v.x, v.y, v.z, argb});
}

// The face of the unit cell at `p` (its lowest corner) looking along +axis or -axis.
void cell_face(Mesh& m, Vec3 p, int axis, bool pos, uint32_t argb) {
    const float x0 = p.x, y0 = p.y, z0 = p.z, x1 = p.x + 1, y1 = p.y + 1, z1 = p.z + 1;
    switch (axis * 2 + (pos ? 1 : 0)) {
        case 0: quad(m, {x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1}, {x0, y1, z0}, argb); break;
        case 1: quad(m, {x1, y0, z0}, {x1, y1, z0}, {x1, y1, z1}, {x1, y0, z1}, argb); break;
        case 2: quad(m, {x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1}, argb); break;
        case 3: quad(m, {x0, y1, z0}, {x0, y1, z1}, {x1, y1, z1}, {x1, y1, z0}, argb); break;
        case 4: quad(m, {x0, y0, z0}, {x0, y1, z0}, {x1, y1, z0}, {x1, y0, z0}, argb); break;
        default: quad(m, {x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1}, argb); break;
    }
}

// A solid box from lo to hi, shaded per face.
void solid_box(Mesh& m, Vec3 lo, Vec3 hi, uint32_t rgb) {
    const auto f = [&](int axis, bool pos) { return shade(rgb, kanimator::face_shade(axis, pos), 0xFF); };
    quad(m, {lo.x, lo.y, lo.z}, {lo.x, lo.y, hi.z}, {lo.x, hi.y, hi.z}, {lo.x, hi.y, lo.z}, f(0, false));
    quad(m, {hi.x, lo.y, lo.z}, {hi.x, hi.y, lo.z}, {hi.x, hi.y, hi.z}, {hi.x, lo.y, hi.z}, f(0, true));
    quad(m, {lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {hi.x, lo.y, hi.z}, {lo.x, lo.y, hi.z}, f(1, false));
    quad(m, {lo.x, hi.y, lo.z}, {lo.x, hi.y, hi.z}, {hi.x, hi.y, hi.z}, {hi.x, hi.y, lo.z}, f(1, true));
    quad(m, {lo.x, lo.y, lo.z}, {lo.x, hi.y, lo.z}, {hi.x, hi.y, lo.z}, {hi.x, lo.y, lo.z}, f(2, false));
    quad(m, {lo.x, lo.y, hi.z}, {hi.x, lo.y, hi.z}, {hi.x, hi.y, hi.z}, {lo.x, hi.y, hi.z}, f(2, true));
}

// The twelve edges of a box as thin bars of thickness 2t.
void outline(Mesh& m, Vec3 lo, Vec3 hi, float t, uint32_t rgb) {
    const float xs[2] = {lo.x, hi.x}, ys[2] = {lo.y, hi.y}, zs[2] = {lo.z, hi.z};
    for (int a = 0; a < 2; ++a)
        for (int b = 0; b < 2; ++b) {
            solid_box(m, {lo.x - t, ys[a] - t, zs[b] - t}, {hi.x + t, ys[a] + t, zs[b] + t}, rgb);
            solid_box(m, {xs[a] - t, lo.y - t, zs[b] - t}, {xs[a] + t, hi.y + t, zs[b] + t}, rgb);
            solid_box(m, {xs[a] - t, ys[b] - t, lo.z - t}, {xs[a] + t, ys[b] + t, hi.z + t}, rgb);
        }
}

Vec3 to_vec(Vec3i v) { return {float(v.x), float(v.y), float(v.z)}; }

// An arrow from `from` along facing `d`, `len` long: a bar and a thicker block at its end.
void arrow(Mesh& m, Vec3 from, Dir d, float len, uint32_t rgb) {
    const Vec3i dv = sg::dir_vec(d);
    const Vec3 u = to_vec(dv);
    const Vec3 tip = from + u * len;
    const auto bar = [&](Vec3 a, Vec3 b, float t) {
        Vec3 lo{std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)};
        Vec3 hi{std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)};
        if (dv.x == 0) { lo.x -= t; hi.x += t; }
        if (dv.y == 0) { lo.y -= t; hi.y += t; }
        if (dv.z == 0) { lo.z -= t; hi.z += t; }
        solid_box(m, lo, hi, rgb);
    };
    const float head = std::min(0.7f, len * 0.4f);
    bar(from, tip - u * head, 0.12f);
    bar(tip - u * head, tip, 0.32f);
}

bool hidden(const SceneOptions& o, Vec3i c) { return c.z > o.slice_z || (o.cut && o.cut_box.contains(c)); }

bool is_cap(const sg::Structure& s, uint32_t piece) {
    return std::find(s.cap_of_kind.begin(), s.cap_of_kind.end(), piece) != s.cap_of_kind.end();
}

uint32_t prop_colour(const sg::Structure& s, const std::string& kind) {
    const sg::PropTable* t = s.prop_table(kind);
    if (!t) return 0xD050D0;
    switch (t->becomes) {
        case sg::PropBecomes::Object: return 0xE09040;
        case sg::PropBecomes::Light: return 0xF0E060;
        case sg::PropBecomes::Spawn: return 0xE05050;
        case sg::PropBecomes::Model: return 0x50C0A0;
        default: return 0x5080E0;
    }
}

std::string param(const sg::Params& p, const char* key) {
    for (const auto& kv : p)
        if (kv.first == key) return kv.second;
    return std::string();
}

int dir_turn(Dir d) { return int(d) < 4 ? int(d) : 0; }

}  // namespace

uint32_t tag_colour(const std::string& tag) {
    static const std::pair<const char*, uint32_t> kKnown[] = {
        {"entrance", 0x50C878}, {"room", 0x5B8DEF}, {"corridor", 0xD8B04A}, {"stairs", 0xB070E0},
        {"cap", 0x8A8F98},      {"boss", 0xE0504A}, {"", 0xC8C8C8}};
    for (const auto& k : kKnown)
        if (tag == k.first) return k.second;
    static const uint32_t kOthers[] = {0x4FC1C9, 0xE08AB8, 0x9BC94F, 0xE0884F, 0x7F7FE0, 0xC9C24F};
    return kOthers[sg::hash_name(tag) % (sizeof kOthers / sizeof kOthers[0])];
}

const char* conn_state_name(ConnState c) {
    return c == ConnState::Matched ? "matched" : c == ConnState::Capped ? "capped" : "open";
}

std::vector<std::vector<ConnState>> connector_states(const sg::Structure& s, const sg::Layout& l) {
    std::vector<std::vector<ConnState>> out(l.pieces.size());
    for (size_t i = 0; i < l.pieces.size(); ++i) {
        const sg::PlacedPiece& p = l.pieces[i];
        if (p.piece >= s.pieces.size()) continue;
        const size_t nc = s.pieces[p.piece].connectors.size();
        out[i].assign(nc, ConnState::Open);
        for (size_t c = 0; c < nc; ++c) {
            int matches = 0;
            int partner = -1;
            for (size_t j = 0; j < l.pieces.size(); ++j) {
                if (j == i || l.pieces[j].piece >= s.pieces.size()) continue;
                const size_t nd = s.pieces[l.pieces[j].piece].connectors.size();
                for (size_t d = 0; d < nd; ++d)
                    if (sg::connectors_meet(s, p, c, l.pieces[j], d)) {
                        ++matches;
                        partner = int(j);
                    }
            }
            if (matches == 1)
                out[i][c] = is_cap(s, p.piece) || is_cap(s, l.pieces[size_t(partner)].piece) ? ConnState::Capped : ConnState::Matched;
        }
    }
    return out;
}

bool PropModels::scan(const std::string& dir, std::string* err) {
    folder = dir;
    paths.clear();
    meshes.clear();
    std::error_code ec;
    fs::recursive_directory_iterator it(to_path(dir), fs::directory_options::skip_permission_denied, ec);
    if (ec) {
        if (err) *err = "cannot read the models folder " + dir;
        return false;
    }
    for (const fs::directory_entry& e : it) {
        if (!e.is_regular_file(ec)) continue;
        const fs::path& p = e.path();
        std::string ext = from_path(p.extension());
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
        if (ext != ".cub") continue;
        paths.emplace(from_path(p.stem()), from_path(p));   // the first of a name wins
    }
    return true;
}

const Mesh* PropModels::find(const std::string& name) {
    if (name.empty()) return nullptr;
    auto m = meshes.find(name);
    if (m == meshes.end()) {
        Mesh mesh;
        auto p = paths.find(name);
        if (p != paths.end()) {
            std::ifstream f(to_path(p->second), std::ios::binary);
            const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            kanimator::CubModel model;
            std::string err;
            if (kanimator::parse_cub(bytes.data(), bytes.size(), model, err)) mesh = kanimator::mesh_cub(model);
        }
        m = meshes.emplace(name, std::move(mesh)).first;
    }
    return m->second.empty() ? nullptr : &m->second;
}

Scene build_scene(const sg::Structure& s, const sg::Layout& l, const Cells& cells, const SceneOptions& o, PropModels* models) {
    Scene sc;
    sc.shown = cells.region;
    const Box& r = cells.region;
    // what each cell is drawn as: 0 not drawn, 1 opaque, 2 terrain
    const auto drawn = [&](Vec3i c) -> int {
        if (!r.contains(c) || hidden(o, c)) return 0;
        const CellKind k = CellKind(cells.kind[cells.index(c)]);
        if (k == CellKind::Piece || k == CellKind::Fill) return 1;
        if (k == CellKind::Terrain && o.terrain) return 2;
        return 0;
    };
    std::vector<uint32_t> tag_rgb(l.pieces.size(), 0xC8C8C8);
    if (o.colour_by_tag)
        for (size_t i = 0; i < l.pieces.size(); ++i)
            if (l.pieces[i].piece < s.pieces.size()) {
                const sg::Piece& p = s.pieces[l.pieces[i].piece];
                tag_rgb[i] = tag_colour(p.tags.empty() ? std::string() : p.tags[0]);
            }
    for (int32_t z = r.min.z; z < r.max.z; ++z)
        for (int32_t y = r.min.y; y < r.max.y; ++y)
            for (int32_t x = r.min.x; x < r.max.x; ++x) {
                const Vec3i c{x, y, z};
                const int d = drawn(c);
                if (d == 0) continue;
                const size_t idx = cells.index(c);
                uint32_t rgb = cells.rgb[idx];
                if (o.colour_by_tag && d == 1) {
                    const int own = cells.owner[idx];
                    if (CellKind(cells.kind[idx]) == CellKind::Piece && own >= 0 && size_t(own) < tag_rgb.size()) {
                        // the tag's colour, with a little of the voxel's brightness so the walls still read
                        const float lum = (float((rgb >> 16) & 0xFF) + float((rgb >> 8) & 0xFF) + float(rgb & 0xFF)) / (3 * 255.0f);
                        rgb = shade(tag_rgb[size_t(own)], 0.75f + 0.35f * lum, 0) & 0xFFFFFF;
                    } else {
                        rgb = 0x9A9A9A;
                    }
                }
                for (int axis = 0; axis < 3; ++axis)
                    for (int pos = 0; pos < 2; ++pos) {
                        Vec3i n = c;
                        (axis == 0 ? n.x : axis == 1 ? n.y : n.z) += pos ? 1 : -1;
                        const int dn = drawn(n);
                        if (dn == 1 || (d == 2 && dn == 2)) continue;
                        const float k = kanimator::face_shade(axis, pos != 0);
                        if (d == 1) cell_face(sc.solid, to_vec(c), axis, pos != 0, shade(rgb, k, 0xFF));
                        else cell_face(sc.glass, to_vec(c), axis, pos != 0, shade(rgb, k, 0x70));
                    }
            }

    // fills: carves and foundations
    if (o.carves)
        for (const sg::Fill& f : l.fills) {
            if (f.box.empty() || f.box.min.z > o.slice_z) continue;
            const bool air = f.block.type == 0;
            outline(sc.marks, to_vec(f.box.min), to_vec(f.box.max), air ? 0.04f : 0.06f, air ? 0xE08030 : 0xA07040);
        }

    // connectors
    if (o.connectors) {
        const auto states = connector_states(s, l);
        for (size_t i = 0; i < l.pieces.size(); ++i) {
            const sg::PlacedPiece& p = l.pieces[i];
            if (p.piece >= s.pieces.size()) continue;
            const sg::Piece& piece = s.pieces[p.piece];
            if (!o.piece_view && is_cap(s, p.piece)) continue;   // a cap's connector is its parent's, drawn there
            for (size_t c = 0; c < piece.connectors.size(); ++c) {
                const Box w = sg::placed_connector_cells(s, p, c);
                const Dir d = sg::placed_connector_facing(s, p, c);
                if (w.min.z > o.slice_z || (o.cut && o.cut_box.contains(w.min))) continue;
                uint32_t rgb;
                float len;
                if (o.piece_view) {
                    rgb = int(c) == o.selected_connector ? 0xF0D040 : 0x40C8E0;
                    len = 2.5f;
                } else {
                    const ConnState st = states[i][c];
                    rgb = st == ConnState::Matched ? 0x40D060 : st == ConnState::Capped ? 0x9A9A9A : 0xE04040;
                    len = st == ConnState::Open ? 3.0f : 1.2f;
                }
                const float k = 0.05f;
                outline(sc.marks, to_vec(w.min) - Vec3{k, k, k}, to_vec(w.max) + Vec3{k, k, k}, 0.06f, rgb);
                const Vec3i dv = sg::dir_vec(d);
                Vec3 from = (to_vec(w.min) + to_vec(w.max)) * 0.5f;
                const Vec3 half = (to_vec(w.max) - to_vec(w.min)) * 0.5f;
                from = from + Vec3{dv.x * half.x, dv.y * half.y, dv.z * half.z};
                arrow(sc.marks, from, d, len, rgb);
                if (o.piece_view) {
                    const sg::Connector& cn = piece.connectors[c];
                    const Vec3 tip = from + to_vec(dv) * (len + 0.6f);
                    sc.labels.push_back({tip, (cn.name.empty() ? "#" + std::to_string(c + 1) : cn.name) + " " + cn.kind, rgb});
                }
            }
        }
    }

    // props
    if (o.props)
        for (const sg::Prop& p : l.props) {
            if (p.pos.z > o.slice_z || (o.cut && o.cut_box.contains(p.pos))) continue;
            const uint32_t rgb = prop_colour(s, p.kind);
            const Vec3 lo = to_vec(p.pos), hi = to_vec(p.pos + p.size);
            const Vec3 centre = (lo + hi) * 0.5f;
            const Mesh* model = nullptr;
            if (models) {
                for (const char* key : {"model", "object"}) {
                    const std::string name = param(p.params, key);
                    if (!name.empty() && (model = models->find(name))) break;
                }
                if (!model) model = models->find(p.kind);
            }
            if (model) {
                Vec3 mlo, mhi;
                kanimator::mesh_bounds(*model, mlo, mhi);
                const float mw = std::max({mhi.x - mlo.x, mhi.y - mlo.y, 1.0f});
                const float scale = float(std::max(p.size.x, p.size.y)) / mw;
                const int turn = dir_turn(p.facing);
                for (const MeshVertex& v : model->tris) {
                    float x = v.x, y = v.y;
                    for (int t = 0; t < turn; ++t) {
                        const float nx = -y;
                        y = x;
                        x = nx;
                    }
                    sc.marks.tris.push_back({centre.x + x * scale, centre.y + y * scale, lo.z + (v.z - mlo.z) * scale, v.color});
                }
            } else {
                const float k = 0.15f;
                solid_box(sc.marks, lo + Vec3{k, k, 0}, hi - Vec3{k, k, k}, rgb);
                if (int(p.facing) < 4) arrow(sc.marks, {centre.x, centre.y, hi.z - k}, p.facing, 0.9f, 0xF0F0F0);
            }
            sc.labels.push_back({{centre.x, centre.y, hi.z + 0.4f}, p.kind, rgb});
        }

    if (o.piece_labels)
        for (size_t i = 0; i < l.pieces.size(); ++i) {
            const sg::PlacedPiece& p = l.pieces[i];
            if (p.piece >= s.pieces.size()) continue;
            const Box b = sg::placed_box(p);
            if (b.min.z > o.slice_z) continue;
            if (o.cut && o.cut_box.contains(b.min) && o.cut_box.contains(b.max - Vec3i{1, 1, 1})) continue;   // all cut away
            const Vec3 c = (to_vec(b.min) + to_vec(b.max)) * 0.5f;
            const int32_t top = o.slice_z == INT32_MAX ? b.max.z : std::min(b.max.z, o.slice_z + 1);
            sc.labels.push_back({{c.x, c.y, float(top) + 0.5f}, s.pieces[p.piece].name, 0xFFFFFF});
        }

    if (o.focus >= 0 && size_t(o.focus) < l.pieces.size()) {
        const Box b = sg::placed_box(l.pieces[size_t(o.focus)]);
        outline(sc.marks, to_vec(b.min), to_vec(b.max), 0.12f, 0xFFE040);
    }
    if (o.cut && !o.cut_box.empty()) outline(sc.marks, to_vec(o.cut_box.min), to_vec(o.cut_box.max), 0.05f, 0xD070F0);
    return sc;
}

sg::Layout piece_layout(const sg::Structure& s, uint32_t piece) {
    sg::Layout l;
    if (piece >= s.pieces.size()) return l;
    sg::PlacedPiece p;
    p.piece = piece;
    p.size = s.pieces[piece].size;
    l.pieces.push_back(p);
    l.bounds = sg::layout_bounds(l);
    return l;
}

Pick pick_cell(const Cells& cells, const SceneOptions& o, Vec3 origin, Vec3 dir, bool terrain) {
    Pick out;
    const Box& r = cells.region;
    if (r.empty()) return out;
    const float org[3] = {origin.x, origin.y, origin.z}, d[3] = {dir.x, dir.y, dir.z};
    const float lo[3] = {float(r.min.x), float(r.min.y), float(r.min.z)}, hi[3] = {float(r.max.x), float(r.max.y), float(r.max.z)};
    float t0 = 0, t1 = 1e30f;
    int entry_axis = -1;
    for (int a = 0; a < 3; ++a) {
        if (std::fabs(d[a]) < 1e-12f) {
            if (org[a] < lo[a] || org[a] > hi[a]) return out;
            continue;
        }
        float ta = (lo[a] - org[a]) / d[a], tb = (hi[a] - org[a]) / d[a];
        if (ta > tb) std::swap(ta, tb);
        if (ta > t0) {
            t0 = ta;
            entry_axis = a;
        }
        t1 = std::min(t1, tb);
        if (t0 > t1) return out;
    }
    int cell[3], step[3];
    float tmax[3], tdelta[3];
    for (int a = 0; a < 3; ++a) {
        const float p = org[a] + d[a] * t0;
        int c = int(std::floor(p));
        if (a == entry_axis && d[a] < 0) c = int(std::floor(p - 1e-4f));
        if (a == entry_axis && d[a] > 0) c = int(std::floor(p + 1e-4f));
        const int lo_c = a == 0 ? r.min.x : a == 1 ? r.min.y : r.min.z, hi_c = (a == 0 ? r.max.x : a == 1 ? r.max.y : r.max.z) - 1;
        cell[a] = std::clamp(c, lo_c, hi_c);
        step[a] = d[a] > 0 ? 1 : d[a] < 0 ? -1 : 0;
        if (step[a] == 0) {
            tmax[a] = 1e30f;
            tdelta[a] = 1e30f;
        } else {
            const float next = float(cell[a] + (step[a] > 0 ? 1 : 0));
            tmax[a] = (next - org[a]) / d[a];
            tdelta[a] = 1.0f / std::fabs(d[a]);
        }
    }
    int axis = entry_axis;
    const Vec3i size = r.size();
    for (int n = 0; n < size.x + size.y + size.z + 3; ++n) {
        const Vec3i c{cell[0], cell[1], cell[2]};
        if (!r.contains(c)) break;
        if (!hidden(o, c)) {
            const CellKind k = CellKind(cells.kind[cells.index(c)]);
            if (k == CellKind::Piece || k == CellKind::Fill || (terrain && o.terrain && k == CellKind::Terrain)) {
                out.hit = true;
                out.cell = c;
                out.kind = k;
                out.owner = cells.owner[cells.index(c)];
                if (axis < 0) out.face = Dir::ZPos;
                else if (axis == 0) out.face = step[0] > 0 ? Dir::XNeg : Dir::XPos;
                else if (axis == 1) out.face = step[1] > 0 ? Dir::YNeg : Dir::YPos;
                else out.face = step[2] > 0 ? Dir::ZNeg : Dir::ZPos;
                return out;
            }
        }
        axis = tmax[0] < tmax[1] ? (tmax[0] < tmax[2] ? 0 : 2) : (tmax[1] < tmax[2] ? 1 : 2);
        cell[axis] += step[axis];
        tmax[axis] += tdelta[axis];
    }
    return out;
}

void box_sphere(const Box& b, Vec3* centre, float* radius) {
    if (b.empty()) {
        *centre = {0, 0, 0};
        *radius = 8;
        return;
    }
    const Vec3 lo = to_vec(b.min), hi = to_vec(b.max);
    *centre = (lo + hi) * 0.5f;
    *radius = std::max(kanimator::length(hi - lo) * 0.5f, 4.0f);
}

std::vector<std::string> layout_summary(const sg::Structure& s, const sg::Layout& l) {
    std::vector<std::string> out;
    std::map<std::string, int> tags;
    for (const sg::PlacedPiece& p : l.pieces)
        if (p.piece < s.pieces.size()) {
            const sg::Piece& piece = s.pieces[p.piece];
            ++tags[piece.tags.empty() ? std::string("(no tag)") : piece.tags[0]];
        }
    std::string line = "pieces " + std::to_string(l.pieces.size());
    const char* sep = ": ";
    for (const auto& t : tags) {
        line += sep + t.first + " " + std::to_string(t.second);
        sep = ", ";
    }
    out.push_back(line);
    int st[3] = {0, 0, 0};
    for (const auto& per : connector_states(s, l))
        for (ConnState c : per) ++st[int(c)];
    out.push_back("connectors: " + std::to_string(st[0]) + " matched, " + std::to_string(st[1]) + " capped, " +
                  std::to_string(st[2]) + " open");
    std::map<std::string, int> props;
    for (const sg::Prop& p : l.props) ++props[p.kind];
    line = "props " + std::to_string(l.props.size());
    sep = ": ";
    for (const auto& p : props) {
        line += sep + p.first + " " + std::to_string(p.second);
        sep = ", ";
    }
    out.push_back(line);
    int carves = 0, solid = 0;
    for (const sg::Fill& f : l.fills) (f.block.type == 0 ? carves : solid)++;
    out.push_back("fills: " + std::to_string(carves) + " carves, " + std::to_string(solid) + " solid");
    if (!l.bounds.empty()) {
        const Vec3i z = l.bounds.size();
        char buf[160];
        std::snprintf(buf, sizeof buf, "box %d x %d x %d, from (%d, %d, %d)", z.x, z.y, z.z, l.bounds.min.x, l.bounds.min.y,
                      l.bounds.min.z);
        out.push_back(buf);
    }
    return out;
}

}  // namespace kstructures
