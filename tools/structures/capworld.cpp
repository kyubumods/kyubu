// kyubu-structures, the ground of real terrain (capworld.h).
#include "capworld.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>

#include "structgen/stamp.h"
#include "structgen/terrain.h"

namespace kstructures {

namespace fs = std::filesystem;
using sg::CapturedColumn;
using sg::CapturedPlant;
using sg::kCaptureSide;

namespace {

int32_t floor_div256(int64_t v) { return int32_t(v >= 0 ? v / kCaptureSide : -((-v + kCaptureSide - 1) / kCaptureSide)); }
World::Key key_of(int32_t x, int32_t y) { return {floor_div256(x), floor_div256(y)}; }
size_t local_index(int32_t x, int32_t y) {
    const int32_t lx = int32_t(int64_t(x) - int64_t(floor_div256(x)) * kCaptureSide);
    const int32_t ly = int32_t(int64_t(y) - int64_t(floor_div256(y)) * kCaptureSide);
    return size_t(ly) * kCaptureSide + size_t(lx);
}

// capture_block's rules on one column, without the zone lookup
CapturedBlock cell(const CapturedColumn& c, int32_t z) {
    if (z < c.base_z) return {200, 200, 200, kKindSolid};
    const int64_t i = int64_t(z) - c.base_z;
    if (i >= int64_t(c.blocks.size())) return {255, 255, 255, uint8_t(z <= 0 ? kKindWater : kKindAir)};
    const CapturedBlock& b = c.blocks[size_t(i)];
    if ((b.type & kKindMask) == 0 && z <= 0 && !(b.type & 0x40)) return {255, 255, 255, kKindWater};
    return b;
}

const CapturedColumn* column(const std::map<World::Key, ZoneCapture>& zones, int32_t x, int32_t y) {
    const auto it = zones.find(key_of(x, y));
    if (it == zones.end() || it->second.columns.size() != size_t(sg::kCaptureColumns)) return nullptr;
    return &it->second.columns[local_index(x, y)];
}

bool read_bytes(const fs::path& p, std::vector<uint8_t>* out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out->assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

std::string utf8(const fs::path& p) {
    const std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

uint32_t mix(uint32_t h) {
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    h *= 0x846CA68Bu;
    h ^= h >> 16;
    return h;
}

}  // namespace

// ------------------------------------------------------------------------------------------------------------------------ World

const ZoneCapture* World::zone_of(int32_t x, int32_t y) const {
    const auto it = zones.find(key_of(x, y));
    return it == zones.end() ? nullptr : &it->second;
}
ZoneCapture* World::zone_of(int32_t x, int32_t y) {
    const auto it = zones.find(key_of(x, y));
    return it == zones.end() ? nullptr : &it->second;
}

bool World::block(int32_t x, int32_t y, int32_t z, CapturedBlock* out) const {
    const CapturedColumn* c = column(zones, x, y);
    if (!c) return false;
    *out = cell(*c, z);
    return true;
}

bool World::raw_block(int32_t x, int32_t y, int32_t z, CapturedBlock* out) const {
    const CapturedColumn* c = column(raw, x, y);
    if (!c) return false;
    *out = cell(*c, z);
    return true;
}

bool World::top(int32_t x, int32_t y, int32_t* z) const {
    const ZoneCapture* zc = zone_of(x, y);
    return zc && sg::capture_top(*zc, x, y, z);
}

bool World::terrain(int32_t x, int32_t y, float* h) const {
    const ZoneCapture* zc = zone_of(x, y);
    if (!zc || zc->terrain.size() != size_t(sg::kCaptureColumns)) return false;
    const float v = zc->terrain[local_index(x, y)];
    if (!std::isfinite(v)) return false;
    *h = v;
    return true;
}

sg::GroundFn World::ground(bool* unsure) const {
    return [this, unsure](int32_t x, int32_t y) -> int32_t {
        float h = 0;
        if (!terrain(x, y, &h)) {
            if (unsure) *unsure = true;
            return 0;
        }
        return int32_t(std::floor(h)) + 1;
    };
}

sg::SiteFn World::site(bool* unsure) const {
    return [this, unsure](int32_t zx, int32_t zy) -> bool {
        const auto it = zones.find({zx, zy});
        if (it == zones.end()) {
            if (unsure) *unsure = true;
            return false;
        }
        return (it->second.site.flags & (KY_SITE_DUNGEON | KY_SITE_PALACE | KY_SITE_SETTLEMENT | KY_SITE_RUINS)) != 0;
    };
}

sg::Area World::area() const {
    sg::Area a;
    bool first = true;
    for (const auto& [k, z] : zones) {
        const sg::Area b = sg::zone_area(k.first, k.second);
        if (first) a = b;
        a.x0 = std::min(a.x0, b.x0), a.y0 = std::min(a.y0, b.y0), a.x1 = std::max(a.x1, b.x1), a.y1 = std::max(a.y1, b.y1);
        first = false;
    }
    return a;
}

namespace {

// Reads the captures of a folder: the raw ones, or the .built ones.
bool read_folder(const std::string& dir, bool built, std::map<World::Key, ZoneCapture>* out, int32_t* seed, std::string* err) {
    std::error_code ec;
    const fs::path root = fs::path(std::u8string(dir.begin(), dir.end()));
    if (!fs::is_directory(root, ec)) {
        if (err) *err = dir + " is not a folder";
        return false;
    }
    bool have_seed = false;
    for (const auto& e : fs::directory_iterator(root, ec)) {
        if (!e.is_regular_file()) continue;
        const std::string name = utf8(e.path().filename());
        const bool is_built = name.size() > 12 && name.compare(name.size() - 12, 12, ".built.kzone") == 0;
        const bool is_zone = name.size() > 6 && name.compare(name.size() - 6, 6, ".kzone") == 0;
        if (!is_zone || is_built != built) continue;
        std::vector<uint8_t> bytes;
        ZoneCapture c;
        std::string why;
        if (!read_bytes(e.path(), &bytes) || !sg::capture_decode(bytes.data(), bytes.size(), &c, &why)) {
            if (err) *err = name + ": " + (why.empty() ? "cannot be read" : why);
            return false;
        }
        if (have_seed && c.seed != *seed) {
            if (err) *err = name + ": world seed " + std::to_string(c.seed) + ", the others' is " + std::to_string(*seed);
            return false;
        }
        *seed = c.seed;
        have_seed = true;
        const World::Key k{c.zone_x, c.zone_y};
        (*out)[k] = std::move(c);
    }
    return true;
}

}  // namespace

bool load_world(const std::string& dir, World* out, std::string* err) {
    World w;
    w.source = dir;
    if (!read_folder(dir, false, &w.zones, &w.seed, err)) return false;
    if (w.zones.empty()) {
        if (err) *err = dir + " holds no .kzone capture";
        return false;
    }
    w.raw = w.zones;
    *out = std::move(w);
    return true;
}

std::map<World::Key, ZoneCapture> load_built(const std::string& dir, std::string* err) {
    std::map<World::Key, ZoneCapture> out;
    int32_t seed = 0;
    if (!read_folder(dir, true, &out, &seed, err)) out.clear();
    return out;
}

World made_up_world(Ground g, const sg::Area& area) {
    World w;
    w.made_up = true;
    w.source = std::string("made-up ground ") + ground_name(g);
    const sg::GroundFn ground = ground_fn(g);
    const int32_t zx0 = floor_div256(area.x0), zy0 = floor_div256(area.y0), zx1 = floor_div256(area.x1 - 1), zy1 = floor_div256(area.y1 - 1);
    for (int32_t zy = zy0; zy <= zy1; ++zy)
        for (int32_t zx = zx0; zx <= zx1; ++zx) {
            ZoneCapture c;
            c.zone_x = zx;
            c.zone_y = zy;
            c.side = KY_SIDE_SERVER;
            c.columns.resize(sg::kCaptureColumns);
            c.terrain.resize(sg::kCaptureColumns);
            for (int32_t ly = 0; ly < kCaptureSide; ++ly)
                for (int32_t lx = 0; lx < kCaptureSide; ++lx) {
                    const int32_t x = zx * kCaptureSide + lx, y = zy * kCaptureSide + ly;
                    const int32_t top = ground(x, y);            // the first air block, as worldgen_terrain_z
                    const size_t i = size_t(ly) * kCaptureSide + size_t(lx);
                    CapturedColumn& col = c.columns[i];
                    col.base_z = top - 8;
                    const uint32_t h = mix(uint32_t(x) * 0x9E3779B1u ^ uint32_t(y) * 0x85EBCA77u);
                    const int d = int(h % 21) - 10;
                    for (int32_t z = col.base_z; z < top; ++z) {
                        CapturedBlock b;
                        if (z == top - 1) b = {uint8_t(72 + d), uint8_t(150 + d), uint8_t(58 + d / 2), 1};
                        else if (z >= top - 4) b = {uint8_t(120 + d / 2), uint8_t(90 + d / 2), 60, 1};
                        else b = {uint8_t(128 + d / 3), uint8_t(128 + d / 3), uint8_t(134 + d / 3), 1};
                        col.blocks.push_back(b);
                    }
                    c.terrain[i] = float(top) - 0.5f;
                }
            w.zones[{zx, zy}] = std::move(c);
        }
    w.raw = w.zones;
    return w;
}

// --------------------------------------------------------------------------------------------------------------------- building

std::vector<sg::Anchor> find_instances(const World& w, const sg::Structure& s, std::vector<std::string>* skipped) {
    std::vector<sg::Anchor> out;
    if (w.made_up) {
        out.push_back(sg::Anchor{});
        return out;
    }
    if (s.def.placement.mode != sg::PlacementMode::Grid) return out;
    const uint64_t seed = uint64_t(uint32_t(w.seed));
    const int64_t side = sg::square_columns(s);
    const int32_t ext = sg::structure_extent(s);
    std::set<std::pair<int32_t, int32_t>> seen;
    for (const auto& [k, z] : w.zones) {
        const sg::Area zone = sg::zone_area(k.first, k.second);
        const int64_t sx0 = sg::floor_div(zone.x0 - ext, side), sx1 = sg::floor_div(zone.x1 - 1 + ext, side);
        const int64_t sy0 = sg::floor_div(zone.y0 - ext, side), sy1 = sg::floor_div(zone.y1 - 1 + ext, side);
        for (int64_t sy = sy0; sy <= sy1; ++sy)
            for (int64_t sx = sx0; sx <= sx1; ++sx) {
                if (!seen.insert({int32_t(sx), int32_t(sy)}).second) continue;
                // as the loader's zone_instances: the chance and the column first, then the ground, refused where it is not held
                const sg::Anchor bare = sg::square_anchor(s, seed, int32_t(sx), int32_t(sy), {}, {});
                if (bare.reject != sg::Reject::None) continue;
                bool unsure = false;
                const sg::Anchor a = sg::square_anchor(s, seed, int32_t(sx), int32_t(sy), w.ground(&unsure), w.site(&unsure));
                if (!unsure && a.reject == sg::Reject::None) out.push_back(a);
                if (unsure && skipped) {
                    float h = 0;
                    const bool held = w.zone_of(bare.x, bare.y) != nullptr;
                    char buf[160];
                    std::snprintf(buf, sizeof buf, "anchor %d %d (square %d %d): %s", bare.x, bare.y, bare.sx, bare.sy,
                                  !held ? "its zone is not captured" : !w.terrain(bare.x, bare.y, &h) ? "no terrain height there"
                                                                                                    : "the ground round it is not captured");
                    skipped->push_back(buf);
                }
            }
    }
    return out;
}

std::vector<Instance> build_on_world(World& w, const sg::Structure& s, const std::vector<sg::Anchor>& anchors, const sg::Generator* gen,
                                     const BuiltFn& built, const std::function<void()>& new_layout, const std::string& full_id) {
    std::vector<Instance> out;
    const uint64_t seed = w.made_up ? 1 : uint64_t(uint32_t(w.seed));
    // the layouts first, in the loader's order of a zone's instances: by square, y then x
    std::vector<sg::Anchor> order = anchors;
    std::stable_sort(order.begin(), order.end(), [](const sg::Anchor& a, const sg::Anchor& b) { return a.sy != b.sy ? a.sy < b.sy : a.sx < b.sx; });
    for (const sg::Anchor& a : order) {
        Instance in;
        in.anchor = a;
        bool unsure = false;
        if (new_layout) new_layout();
        in.layout = sg::generate(s, seed, a.x, a.y, w.ground(&unsure), gen, nullptr, &in.attempts);
        if (!in.layout.failed && !sg::layout_within_extent(s, in.layout, a.x, a.y)) in.layout.failed = true;
        in.z = in.layout.pieces.empty() ? 0 : in.layout.pieces.front().pos.z;
        if (!in.layout.failed) {
            const sg::Area reach = sg::instance_area(s, a.x, a.y);
            for (int32_t zy = floor_div256(reach.y0); zy <= floor_div256(reach.y1 - 1); ++zy)
                for (int32_t zx = floor_div256(reach.x0); zx <= floor_div256(reach.x1 - 1); ++zx)
                    if (sg::layout_touches(in.layout, sg::zone_area(zx, zy)) && !w.zones.count({zx, zy})) ++in.missing;
        }
        out.push_back(std::move(in));
    }
    // then zone by zone, as structures_build_zone: each instance reaching the zone stamped, then its structure.built
    const std::string id = full_id.empty() ? s.def.id : full_id;
    for (auto& [key, zc] : w.zones) {
        const sg::Area area = sg::zone_area(key.first, key.second);
        for (Instance& in : out) {
            if (in.layout.failed || !sg::instance_area(s, in.anchor.x, in.anchor.y).overlaps(area) || !sg::layout_touches(in.layout, area))
                continue;
            BuiltZone bz{key.first, key.second, 0, 0};
            const sg::StampCount n = sg::stamp_area(
                s, in.layout, area,
                [&](int32_t x, int32_t y, int32_t z, sg::Block b) {
                    if (z < KY_WORLDGEN_Z_MIN || z > KY_WORLDGEN_Z_MAX) return;
                    sg::capture_set(zc, x, y, z, CapturedBlock{b.r, b.g, b.b, b.type});
                    ++bz.blocks;
                },
                nullptr);
            bz.pieces = n.pieces;
            if (built) {
                KyubuStructureBuiltData d = {};
                d.id = id.c_str();
                d.anchor[0] = in.anchor.x;
                d.anchor[1] = in.anchor.y;
                d.anchor[2] = in.z;
                d.zone_x = key.first;
                d.zone_y = key.second;
                d.pieces = n.pieces;
                d.props = n.props;
                d.blocks = bz.blocks;
                built(w, d);
            }
            in.zones.push_back(bz);
        }
    }
    return out;
}

// ----------------------------------------------------------------------------------------------------------------------- plants

const char* plant_state_name(PlantState s) {
    switch (s) {
        case PlantState::Ok: return "ok";
        case PlantState::Floating: return "floating";
        case PlantState::Buried: return "buried";
    }
    return "?";
}

namespace {
int32_t block_of(int64_t units) { return int32_t(units >= 0 ? units / 65536 : -((-units + 65535) / 65536)); }
}  // namespace

PlantState plant_state(const World& w, const CapturedPlant& p, bool raw) {
    const int32_t x = block_of(p.pos[0]), y = block_of(p.pos[1]), z = block_of(p.pos[2]);
    CapturedBlock foot, under;
    const bool ok = raw ? w.raw_block(x, y, z, &foot) && w.raw_block(x, y, z - 1, &under)
                        : w.block(x, y, z, &foot) && w.block(x, y, z - 1, &under);
    if (!ok) return PlantState::Ok;
    // the game puts some plants inside trees (in a trunk or leaves) and some on water: those are where they belong
    const auto tree = [](const CapturedBlock& b) { return (b.type & kKindMask) == kKindTree || (b.type & kKindMask) == kKindLeaves; };
    if (tree(foot)) return PlantState::Ok;
    if (solid_kind(foot)) return PlantState::Buried;
    if ((under.type & kKindMask) == kKindAir) return PlantState::Floating;
    return PlantState::Ok;
}

// ---------------------------------------------------------------------------------------------------------------------- drawing

namespace {

uint32_t shade(uint32_t rgb, float k) {
    const auto ch = [&](int sh) { return uint32_t(std::clamp(float((rgb >> sh) & 0xFF) * k, 0.0f, 255.0f)) << sh; };
    return 0xFF000000u | ch(16) | ch(8) | ch(0);
}

void quad(Mesh& m, Vec3 a, Vec3 b, Vec3 c, Vec3 d, uint32_t argb) {
    for (const Vec3& v : {a, b, c, a, c, d}) m.tris.push_back({v.x, v.y, v.z, argb});
}

void cell_face(Mesh& m, float x0, float y0, float z0, int axis, bool pos, uint32_t argb) {
    const float x1 = x0 + 1, y1 = y0 + 1, z1 = z0 + 1;
    switch (axis * 2 + (pos ? 1 : 0)) {
        case 0: quad(m, {x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1}, {x0, y1, z0}, argb); break;
        case 1: quad(m, {x1, y0, z0}, {x1, y1, z0}, {x1, y1, z1}, {x1, y0, z1}, argb); break;
        case 2: quad(m, {x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1}, argb); break;
        case 3: quad(m, {x0, y1, z0}, {x0, y1, z1}, {x1, y1, z1}, {x1, y1, z0}, argb); break;
        case 4: quad(m, {x0, y0, z0}, {x0, y1, z0}, {x1, y1, z0}, {x1, y0, z0}, argb); break;
        default: quad(m, {x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1}, argb); break;
    }
}

void box(Mesh& m, Vec3 lo, Vec3 hi, uint32_t rgb) {
    const auto f = [&](int axis, bool pos) { return shade(rgb, kanimator::face_shade(axis, pos)); };
    quad(m, {lo.x, lo.y, lo.z}, {lo.x, lo.y, hi.z}, {lo.x, hi.y, hi.z}, {lo.x, hi.y, lo.z}, f(0, false));
    quad(m, {hi.x, lo.y, lo.z}, {hi.x, hi.y, lo.z}, {hi.x, hi.y, hi.z}, {hi.x, lo.y, hi.z}, f(0, true));
    quad(m, {lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {hi.x, lo.y, hi.z}, {lo.x, lo.y, hi.z}, f(1, false));
    quad(m, {lo.x, hi.y, lo.z}, {lo.x, hi.y, hi.z}, {hi.x, hi.y, hi.z}, {hi.x, hi.y, lo.z}, f(1, true));
    quad(m, {lo.x, lo.y, hi.z}, {hi.x, lo.y, hi.z}, {hi.x, hi.y, hi.z}, {lo.x, hi.y, hi.z}, f(2, true));
}

constexpr uint32_t kWaterRgb = 0x3C6EC8, kChangedRgb = 0xFF30FF;

uint32_t rgb_of(const CapturedBlock& b) { return (uint32_t(b.r) << 16) | (uint32_t(b.g) << 8) | b.b; }
uint32_t blend(uint32_t a, uint32_t b) {   // half and half
    return (((a >> 16 & 0xFF) + (b >> 16 & 0xFF)) / 2) << 16 | (((a >> 8 & 0xFF) + (b >> 8 & 0xFF)) / 2) << 8 | ((a & 0xFF) + (b & 0xFF)) / 2;
}

sg::Area clip(const sg::Area& a, const sg::Area& b) {
    return {std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::min(a.x1, b.x1), std::min(a.y1, b.y1)};
}

}  // namespace

DrawOrigin draw_origin(const World& w) {
    const sg::Area a = w.area();
    return {int32_t(a.x0), int32_t(a.y0)};
}

Mesh mesh_world(const World& w, const WorldView& v) {
    Mesh m;
    const DrawOrigin o = draw_origin(w);
    const std::map<World::Key, ZoneCapture>& zones = v.shaped ? w.zones : w.raw;
    const sg::Area a = clip(v.area, w.area());
    if (a.x1 <= a.x0 || a.y1 <= a.y0) return m;
    static const int d4[4][3] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 1}, {0, 1, 1}};   // dx, dy, axis (0 x, 1 y)
    // the columns of the area and one round it, looked up once (a zone's lookup is a map's)
    const int64_t gw = a.x1 - a.x0 + 2, gh = a.y1 - a.y0 + 2;
    std::vector<const CapturedColumn*> grid(size_t(gw * gh), nullptr);
    for (int64_t gy = 0; gy < gh; ++gy) {
        const ZoneCapture* zc = nullptr;
        World::Key zk{INT32_MIN, INT32_MIN};
        for (int64_t gx = 0; gx < gw; ++gx) {
            const int32_t x = int32_t(a.x0 - 1 + gx), y = int32_t(a.y0 - 1 + gy);
            const World::Key k = key_of(x, y);
            if (k != zk) {
                zk = k;
                const auto it = zones.find(k);
                zc = it == zones.end() || it->second.columns.size() != size_t(sg::kCaptureColumns) ? nullptr : &it->second;
            }
            if (zc) grid[size_t(gy * gw + gx)] = &zc->columns[local_index(x, y)];
        }
    }
    const auto at = [&](int64_t x, int64_t y) { return grid[size_t((y - a.y0 + 1) * gw + (x - a.x0 + 1))]; };
    m.tris.reserve(size_t((a.x1 - a.x0) * (a.y1 - a.y0)) * 12);
    for (int64_t y = a.y0; y < a.y1; ++y)
        for (int64_t x = a.x0; x < a.x1; ++x) {
            const CapturedColumn* c = at(x, y);
            if (!c) continue;
            const CapturedColumn* raw = v.shaped && v.mark_changed ? column(w.raw, int32_t(x), int32_t(y)) : nullptr;
            const CapturedColumn* n[4];
            int32_t lo = c->base_z;
            for (int i = 0; i < 4; ++i) {
                n[i] = at(x + d4[i][0], y + d4[i][1]);
                if (n[i]) lo = std::min(lo, n[i]->base_z);
            }
            const int32_t hi = std::min<int64_t>(int64_t(c->base_z) + int64_t(c->blocks.size()) - 1, v.slice_z);
            const auto open = [&](const CapturedColumn* col, int32_t z, bool water_too) {   // what a face of a block may show through
                if (z > v.slice_z) return true;
                const CapturedBlock b = cell(*col, z);
                return water_too ? !solid_kind(b) && (b.type & kKindMask) != kKindWater : !solid_kind(b);
            };
            for (int32_t z = lo; z <= hi; ++z) {
                const CapturedBlock b = cell(*c, z);
                const bool water = (b.type & kKindMask) == kKindWater;
                if (!solid_kind(b) && !water) continue;
                uint32_t rgb = water ? kWaterRgb : rgb_of(b);
                if (raw && !(cell(*raw, z) == b)) rgb = blend(rgb, kChangedRgb);
                const float fx = float(x - o.x), fy = float(y - o.y), fz = float(z);
                if (water) {   // only its top, where air is over it
                    if (open(c, z + 1, true)) cell_face(m, fx, fy, fz, 2, true, shade(rgb, kanimator::face_shade(2, true)));
                    continue;
                }
                if (open(c, z + 1, false)) cell_face(m, fx, fy, fz, 2, true, shade(rgb, kanimator::face_shade(2, true)));
                if (z > lo && open(c, z - 1, false)) cell_face(m, fx, fy, fz, 2, false, shade(rgb, kanimator::face_shade(2, false)));
                for (int i = 0; i < 4; ++i)
                    if (n[i] && open(n[i], z, false))
                        cell_face(m, fx, fy, fz, d4[i][2], d4[i][0] + d4[i][1] > 0, shade(rgb, kanimator::face_shade(d4[i][2], d4[i][0] + d4[i][1] > 0)));
            }
        }
    return m;
}

Mesh mesh_plants(const World& w, const WorldView& v) {
    Mesh m;
    if (!v.plants) return m;
    const sg::Area a = clip(v.area, w.area());
    const std::map<World::Key, ZoneCapture>& zones = v.shaped ? w.zones : w.raw;
    const DrawOrigin o = draw_origin(w);
    for (const auto& [k, zc] : zones)
        for (const CapturedPlant& p : zc.plants) {
            const double wx = double(p.pos[0]) / 65536.0, wy = double(p.pos[1]) / 65536.0;
            const float z = float(double(p.pos[2]) / 65536.0);
            if (wx < double(a.x0) || wy < double(a.y0) || wx >= double(a.x1) || wy >= double(a.y1) || z > float(v.slice_z)) continue;
            const float x = float(wx - o.x), y = float(wy - o.y);
            const PlantState st = plant_state(w, p, !v.shaped);
            uint32_t rgb;
            if (st != PlantState::Ok) {
                rgb = 0xFF2020;
            } else {
                const auto ch = [](float f) { return uint32_t(std::clamp(f <= 1.0f ? f * 255.0f : f, 0.0f, 255.0f)); };
                rgb = ch(p.color[0]) << 16 | ch(p.color[1]) << 8 | ch(p.color[2]);
                if (rgb == 0) rgb = 0x60C040;
            }
            const float half = st == PlantState::Ok ? 0.2f : 0.35f;
            const float h = st == PlantState::Ok ? std::clamp(p.scale > 0 ? p.scale : 1.0f, 0.4f, 3.0f) * 0.8f : 1.6f;
            box(m, {x - half, y - half, z}, {x + half, y + half, z + h}, rgb);
        }
    return m;
}

WorldCounts count_world(const World& w, const sg::Area& area) {
    WorldCounts c;
    const sg::Area a = clip(area, w.area());
    for (int64_t y = a.y0; y < a.y1; ++y)
        for (int64_t x = a.x0; x < a.x1; ++x) {
            const CapturedColumn* s = column(w.zones, int32_t(x), int32_t(y));
            const CapturedColumn* r = column(w.raw, int32_t(x), int32_t(y));
            if (!s || !r) continue;
            const int32_t lo = std::min(s->base_z, r->base_z);
            const int32_t hi = int32_t(std::max(int64_t(s->base_z) + int64_t(s->blocks.size()), int64_t(r->base_z) + int64_t(r->blocks.size())));
            for (int32_t z = lo; z < hi; ++z)
                if (!(cell(*s, z) == cell(*r, z))) ++c.changed;
        }
    for (const auto& [k, zc] : w.zones)
        for (const CapturedPlant& p : zc.plants) {
            const double x = double(p.pos[0]) / 65536.0, y = double(p.pos[1]) / 65536.0;
            if (x < double(a.x0) || y < double(a.y0) || x >= double(a.x1) || y >= double(a.y1)) continue;
            ++c.plants;
            const PlantState st = plant_state(w, p);
            if (st == PlantState::Floating) ++c.floating;
            if (st == PlantState::Buried) ++c.buried;
            if (st != PlantState::Ok && plant_state(w, p, true) == PlantState::Ok) ++c.made_bad;
        }
    return c;
}

uint64_t world_digest(const World& w) {
    uint64_t h = 0xCBF29CE484222325ull;
    const auto eat = [&](uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            h ^= (v >> (8 * i)) & 0xFF;
            h *= 0x100000001B3ull;
        }
    };
    for (const auto& [k, zc] : w.zones) {
        eat(uint32_t(k.first));
        eat(uint32_t(k.second));
        for (const CapturedColumn& c : zc.columns) {
            eat(uint32_t(c.base_z));
            eat(uint32_t(c.blocks.size()));
            for (const CapturedBlock& b : c.blocks) eat(uint32_t(b.r) | uint32_t(b.g) << 8 | uint32_t(b.b) << 16 | uint32_t(b.type) << 24);
        }
    }
    return h;
}

uint64_t compare_zones(const std::map<World::Key, ZoneCapture>& a, const std::map<World::Key, ZoneCapture>& b,
                       std::vector<std::string>* lines, size_t max_listed, uint64_t* colour_only, const std::vector<World::Key>* only) {
    uint64_t n = 0, colour = 0;
    std::vector<std::string> shape_lines, colour_lines;
    for (const auto& [k, za] : a) {
        if (only && std::find(only->begin(), only->end(), k) == only->end()) continue;
        const auto it = b.find(k);
        if (it == b.end()) continue;
        const ZoneCapture& zb = it->second;
        if (za.columns.size() != size_t(sg::kCaptureColumns) || zb.columns.size() != size_t(sg::kCaptureColumns)) continue;
        for (int32_t i = 0; i < sg::kCaptureColumns; ++i) {
            const CapturedColumn& ca = za.columns[size_t(i)];
            const CapturedColumn& cb = zb.columns[size_t(i)];
            const int32_t lo = std::min(ca.base_z, cb.base_z);
            const int32_t hi = int32_t(std::max(int64_t(ca.base_z) + int64_t(ca.blocks.size()), int64_t(cb.base_z) + int64_t(cb.blocks.size())));
            for (int32_t z = lo; z < hi; ++z) {
                const CapturedBlock x = cell(ca, z), y = cell(cb, z);
                if (x == y) continue;
                ++n;
                const bool same_type = x.type == y.type;
                if (same_type) ++colour;
                std::vector<std::string>& to = same_type ? colour_lines : shape_lines;
                if (lines && to.size() < max_listed) {
                    const int32_t wx = k.first * kCaptureSide + i % kCaptureSide, wy = k.second * kCaptureSide + i / kCaptureSide;
                    char buf[160];
                    std::snprintf(buf, sizeof buf, "%d %d %d: %u,%u,%u type %u vs %u,%u,%u type %u", wx, wy, z, x.r, x.g, x.b, x.type, y.r,
                                  y.g, y.b, y.type);
                    to.push_back(buf);
                }
            }
        }
    }
    if (lines) {
        for (const std::string& l : shape_lines)
            if (lines->size() < max_listed) lines->push_back(l);
        for (const std::string& l : colour_lines)
            if (lines->size() < max_listed) lines->push_back(l + " (colour only)");
    }
    if (colour_only) *colour_only = colour;
    return n;
}

}  // namespace kstructures
