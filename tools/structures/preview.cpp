// kyubu-structures, a structure built on real terrain (preview.h).
#include "preview.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>

#include "structgen/terrain.h"

namespace kstructures {

namespace {

constexpr int32_t kViewMargin = 48;   // columns round a layout that are drawn
constexpr int32_t kMadeUpMargin = 96; // columns round a layout that a made-up world holds

sg::Area grown(const sg::Box& b, int32_t m) { return {int64_t(b.min.x) - m, int64_t(b.min.y) - m, int64_t(b.max.x) + m, int64_t(b.max.y) + m}; }

std::string fmt_area(const sg::Area& a) {
    char buf[96];
    std::snprintf(buf, sizeof buf, "x %lld..%lld, y %lld..%lld", (long long)a.x0, (long long)a.x1 - 1, (long long)a.y0, (long long)a.y1 - 1);
    return buf;
}

}  // namespace

bool run_terrain(const sg::Structure& s, const std::string& structure_path, TerrainRun* run, std::string* err) {
    const auto t0 = std::chrono::steady_clock::now();
    TerrainSource& src = run->source;
    // the mod, once
    if (src.use_mod && !run->host && run->host_error.empty()) {
        const std::string dll = src.mod_dll.empty() ? mod_dll_for(structure_path) : src.mod_dll;
        if (dll.empty()) {
            run->host_error = "no mod DLL beside " + structure_path + " (<mod>/bin/<mod>.dll); give one with --mod";
        } else {
            auto host = std::make_unique<ModHost>();
            std::string why;
            if (host->load(dll, &why)) run->host = std::move(host);
            else run->host_error = why;
        }
    }
    // the loader's name of the structure, "<mod id>:<id>", for the generator and the event; the placement and the layout hash the
    // file's own id, as the loader's
    const std::string full_id = run->host ? run->host->mod_id() + ":" + s.def.id : s.def.id;
    const sg::Generator* gen = run->host ? run->host->generator(full_id) : nullptr;
    if (run->host && !gen && run->host_error.empty())
        run->host_error = run->host->mod_id() + " registered no generator for " + full_id + ": laid by the grower";
    // the world, fresh
    if (!src.folder.empty()) {
        if (run->world.raw.empty() || run->world.source != src.folder) {
            World w;
            if (!load_world(src.folder, &w, err)) return false;
            run->world = std::move(w);
        } else {
            run->world.reset();
        }
    } else {
        // the zones round the layout on the stand-in (its ground is the made-up world's)
        if (run->host) run->host->new_layout();
        uint32_t attempts = 0;
        const sg::Layout l = sg::generate(s, 1, 0, 0, ground_fn(src.ground), gen, nullptr, &attempts);
        sg::Box b = l.bounds.empty() ? sg::Box{{-16, -16, 0}, {16, 16, 1}} : l.bounds;
        run->world = made_up_world(src.ground, grown(b, kMadeUpMargin));
    }
    run->skipped.clear();
    std::vector<sg::Anchor> anchors;
    if (src.forced) {
        sg::Anchor a{};
        a.x = src.anchor_x, a.y = src.anchor_y;
        anchors.push_back(a);
    } else {
        anchors = find_instances(run->world, s, &run->skipped);
    }
    BuiltFn built;
    if (run->host) built = [h = run->host.get()](World& w, const KyubuStructureBuiltData& d) { h->built(w, d); };
    run->instances = build_on_world(
        run->world, s, anchors, gen, built,
        [h = run->host.get()] {
            if (h) h->new_layout();
        },
        full_id);
    // the view: the first laid instance; the whole world when nothing was built
    run->view = run->world.area();
    for (const Instance& in : run->instances)
        if (!in.layout.failed && !in.layout.bounds.empty()) {
            run->view = instance_view(in);
            break;
        }
    run->ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return true;
}

sg::Area instance_view(const Instance& in) { return grown(in.layout.bounds, kViewMargin); }

std::vector<std::string> terrain_report(const TerrainRun& run, const sg::Structure& s) {
    std::vector<std::string> out;
    char buf[512];
    const World& w = run.world;
    std::snprintf(buf, sizeof buf, "world: %s, %u zone(s), seed %d, %s", w.source.c_str(), unsigned(w.zones.size()), w.seed,
                  fmt_area(w.area()).c_str());
    out.push_back(buf);
    if (run.host) out.push_back("mod: " + run.host->mod_id() + " (" + run.host->path() + ")" + (run.host_error.empty() ? "" : ": " + run.host_error));
    else out.push_back("mod: not running" + (run.host_error.empty() ? std::string(" (--no-mod)") : ": " + run.host_error));
    std::snprintf(buf, sizeof buf, "%s: %u instance(s), built in %.0f ms", s.def.id.c_str(), unsigned(run.instances.size()), run.ms);
    out.push_back(buf);
    for (const Instance& in : run.instances) {
        std::snprintf(buf, sizeof buf, "  at %d %d %d (square %d %d): %s, %u attempt(s), %u piece(s), %u fill(s), %u zone(s) built%s", in.anchor.x,
                      in.anchor.y, in.z, in.anchor.sx, in.anchor.sy, in.layout.failed ? "FAILED" : "laid", in.attempts,
                      unsigned(in.layout.pieces.size()), unsigned(in.layout.fills.size()), unsigned(in.zones.size()),
                      in.missing ? (", " + std::to_string(in.missing) + " zone(s) it reaches not captured").c_str() : "");
        out.push_back(buf);
        for (const BuiltZone& z : in.zones) {
            std::snprintf(buf, sizeof buf, "    zone %d %d: %u piece(s), %u block(s) stamped", z.zx, z.zy, z.pieces, z.blocks);
            out.push_back(buf);
        }
        {   // the ground round the mouth: the zone's scenery record, the rise of the raw ground and its water within 48 columns
            static const char* const kRecord[] = {"open land", "settlement", "mountain", "forest", "lake", "ruins"};   // and 14 castle
            const ZoneCapture* zc = w.raw.count({int32_t(std::floor(in.anchor.x / 256.0)), int32_t(std::floor(in.anchor.y / 256.0))})
                                        ? &w.raw.at({int32_t(std::floor(in.anchor.x / 256.0)), int32_t(std::floor(in.anchor.y / 256.0))})
                                        : nullptr;
            int32_t lo = INT32_MAX, hi = INT32_MIN, cols = 0, water = 0, trees = 0;
            for (int32_t dy = -48; dy <= 48; dy += 2)
                for (int32_t dx = -48; dx <= 48; dx += 2) {
                    const int32_t x = in.anchor.x + dx, y = in.anchor.y + dy;
                    const ZoneCapture* z = w.raw.count({int32_t(std::floor(x / 256.0)), int32_t(std::floor(y / 256.0))})
                                               ? &w.raw.at({int32_t(std::floor(x / 256.0)), int32_t(std::floor(y / 256.0))})
                                               : nullptr;
                    int32_t t = 0;
                    if (!z || !sg::capture_top(*z, x, y, &t)) continue;
                    CapturedBlock tb;   // under a tree's crown, its ground
                    bool tree = false;
                    while (sg::capture_block(*z, x, y, t, &tb) && ((tb.type & kKindMask) == kKindTree || (tb.type & kKindMask) == kKindLeaves || (tb.type & kKindMask) == kKindAir))
                        --t, tree = true;
                    trees += tree ? 1 : 0;
                    CapturedBlock over;
                    sg::capture_block(*z, x, y, t + 1, &over);
                    ++cols;
                    water += (over.type & kKindMask) == kKindWater ? 1 : 0;
                    lo = std::min(lo, t), hi = std::max(hi, t);
                }
            const unsigned rk = zc ? zc->site.record_kind : 0;
            std::snprintf(buf, sizeof buf, "    ground: %s (record %u); within 48 of the mouth the ground rises %d blocks, %d%% water, %d%% under trees",
                          rk < 6 ? kRecord[rk] : rk == 14 ? "castle" : "other", rk, cols ? hi - lo : 0, cols ? 100 * water / cols : 0,
                          cols ? 100 * trees / cols : 0);
            out.push_back(buf);
        }
        if (!in.layout.failed && !in.layout.bounds.empty()) {
            const WorldCounts c = count_world(w, instance_view(in));
            std::snprintf(buf, sizeof buf, "    its view: %u block(s) changed; %u plant(s), %u floating, %u buried (%u made so by the building)",
                          c.changed, c.plants, c.floating, c.buried, c.made_bad);
            out.push_back(buf);
        }
    }
    for (const std::string& k : run.skipped) out.push_back("  not built: " + k);
    // on the raw world: the kinds of the blocks the buried ones stand in and the floating ones over, by plant type
    std::map<std::string, uint32_t> kinds;
    for (const auto& [k, zc] : w.raw)
        for (const sg::CapturedPlant& p : zc.plants) {
            const PlantState st = plant_state(w, p, true);
            if (st == PlantState::Ok) continue;
            const int32_t x = int32_t(std::floor(double(p.pos[0]) / 65536.0)), y = int32_t(std::floor(double(p.pos[1]) / 65536.0));
            const int32_t z = int32_t(std::floor(double(p.pos[2]) / 65536.0)) - (st == PlantState::Floating ? 1 : 0);
            CapturedBlock b;
            w.raw_block(x, y, z, &b);
            ++kinds[std::string(plant_state_name(st)) + " type " + std::to_string(p.type) + " kind " + std::to_string(b.type & kKindMask)];
        }
    std::string kl = "raw plants not ok:";
    for (const auto& [n, c] : kinds) kl += " [" + n + "] " + std::to_string(c);
    out.push_back(kl);
    std::snprintf(buf, sizeof buf, "digest %016llx", (unsigned long long)world_digest(w));
    out.push_back(buf);
    if (run.host) {
        for (const std::string& r : run.host->refused()) out.push_back("refused: " + r);
        for (const std::string& l : run.host->log()) out.push_back("mod log: " + l);
    }
    return out;
}

float walk_floor(const World& w, float x, float y, float feet) {
    const DrawOrigin o = draw_origin(w);
    const int32_t cx = int32_t(std::floor(x)) + o.x, cy = int32_t(std::floor(y)) + o.y;
    int32_t top = 0;
    if (!w.top(cx, cy, &top)) return std::isnan(feet) ? 0.0f : feet;
    if (std::isnan(feet)) return float(top + 1);
    const auto solid_at = [&](int32_t z) {
        CapturedBlock b;
        return w.block(cx, cy, z, &b) && solid_kind(b);
    };
    const int32_t from = int32_t(std::floor(feet + 1.5f)) - 1;   // the highest floor block it may step onto
    for (int32_t z = from; z >= int32_t(std::floor(feet)) - 64; --z)
        if (solid_at(z) && !solid_at(z + 1) && !solid_at(z + 2) && !solid_at(z + 3)) return float(z + 1);
    return feet;
}

kanimator::Camera walk_camera(Vec3 eye, float yaw_deg, float pitch_deg) {
    kanimator::Camera c;
    c.yaw_deg = yaw_deg;
    c.pitch_deg = std::clamp(pitch_deg, -89.0f, 89.0f);
    c.distance = 1.0f;
    c.near_z = 0.1f;
    c.far_z = 3000.0f;
    c.fov_y_deg = 60.0f;
    const float yaw = c.yaw_deg * 3.14159265f / 180.0f, pitch = c.pitch_deg * 3.14159265f / 180.0f;
    const Vec3 back = {std::sin(yaw) * std::cos(pitch), std::cos(yaw) * std::cos(pitch), std::sin(pitch)};
    c.target = {eye.x - back.x, eye.y - back.y, eye.z - back.z};
    return c;
}

sg::Box view_box(const World& w, const sg::Area& a) {
    int32_t lo = INT32_MAX, hi = INT32_MIN;
    for (int64_t y = a.y0; y < a.y1; y += 4)
        for (int64_t x = a.x0; x < a.x1; x += 4) {
            int32_t t = 0;
            if (!w.top(int32_t(x), int32_t(y), &t)) continue;
            lo = std::min(lo, t), hi = std::max(hi, t);
        }
    if (lo > hi) lo = hi = 0;
    const DrawOrigin o = draw_origin(w);
    return {{int32_t(a.x0) - o.x, int32_t(a.y0) - o.y, lo - 8}, {int32_t(a.x1) - o.x, int32_t(a.y1) - o.y, hi + 2}};
}

}  // namespace kstructures
