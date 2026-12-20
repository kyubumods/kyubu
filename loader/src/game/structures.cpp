// Structures in the world. See structures.h; the props are turned into game things in structure_props.cpp.
#include "structures.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <mutex>
#include <set>

#include <windows.h>

#include "api.h"
#include "call.h"
#include "cubeworld/types.h"
#include "events.h"
#include "cubeworld/functions.h"
#include "game.h"
#include "gametypes.h"
#include "hooks.h"
#include "loader.h"
#include "log.h"
#include "model_props.h"
#include "modmanager.h"
#include "structgen/stamp.h"
#include "structgen/terrain.h"
#include "structure_props.h"
#include "symbols.h"
#include "worldgen.h"

namespace kyubu::game {

namespace sg = structgen;

namespace {

// Whether a structure's file has a prop table that becomes a model.
bool has_model_props(const sg::Structure& s) {
    for (const sg::PropTable& t : s.def.props)
        if (t.becomes == sg::PropBecomes::Model) return true;
    return false;
}

// The model-prop group of one structure instance in one zone: FNV-1a of the structure's id, its anchor and the zone.
uint64_t structure_group_key(const std::string& id, int32_t ax, int32_t ay, int32_t zx, int32_t zy) {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](const void* d, size_t n) {
        for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<const uint8_t*>(d)[i]) * 1099511628211ull;
    };
    mix(id.data(), id.size());
    const int32_t v[4] = {ax, ay, zx, zy};
    mix(v, sizeof v);
    return h;
}

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point t0) { return std::chrono::duration<double, std::milli>(Clock::now() - t0).count(); }

constexpr int32_t kZoneSide = 256;
constexpr int32_t kLimit = 1024 * 64 * kZoneSide;   // block columns per axis
constexpr uint32_t kRecordDungeon = 14;              // a scenery record of kind 14 is a dungeon's area (its castle record)
constexpr double kBudgetMs = 5.0;   // a layout, and a zone's stamp, each under 5 ms

const char* kStructuresDir = "structures";
const char* kStructureSuffix = ".structure.toml";

// The custom generator call this thread is in: the builder calls take only that builder.
thread_local sg::Builder* t_builder = nullptr;
thread_local uint32_t t_attempt = 0;
// The side a custom generator runs on outside worldgen.zone (structure_layout's caller's).
thread_local KyubuSide t_gen_side = KY_SIDE_NONE;

// The world seed as structgen takes it: the game's 32 bits, zero-extended.
uint64_t seed_of(int32_t seed) { return uint64_t(uint32_t(seed)); }

bool ends_with_ci(const std::string& s, const char* suffix) {
    const size_t n = std::strlen(suffix);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; ++i) {
        char c = s[s.size() - n + i];
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        if (c != suffix[i]) return false;
    }
    return true;
}

}  // namespace

// ------------------------------------------------------------------------------------------------------------------- registry

StructureRegistry& StructureRegistry::get() {
    static StructureRegistry* r = new StructureRegistry();
    return *r;
}

bool StructureRegistry::add(Mod* owner, sg::Structure s, std::string* err) {
    std::lock_guard<std::mutex> lock(mu_);
    auto e = std::make_unique<StructureEntry>();
    e->owner = owner;
    e->mod = owner->id;
    e->id = e->mod + ":" + s.def.id;
    if (e->id.size() + 1 > KY_STRUCTURE_ID_MAX) {
        if (err) *err = "the name '" + e->id + "' is longer than " + std::to_string(KY_STRUCTURE_ID_MAX - 1) + " bytes";
        return false;
    }
    e->s = std::move(s);
    auto at = std::lower_bound(entries_.begin(), entries_.end(), e->id,
                               [](const std::unique_ptr<StructureEntry>& a, const std::string& id) { return a->id < id; });
    if (at != entries_.end() && (*at)->id == e->id) {
        if (err) *err = "the name '" + e->id + "' is taken";
        return false;
    }
    const size_t i = size_t(at - entries_.begin());
    entries_.insert(at, std::move(e));
    gens_.insert(gens_.begin() + ptrdiff_t(i), sg::Generator{});
    cache_.clear();   // the indices moved
    return true;
}

void StructureRegistry::clear() {
    std::lock_guard<std::mutex> lock(mu_);
    entries_.clear();
    gens_.clear();
    cache_.clear();
}

size_t StructureRegistry::size() const {
    std::lock_guard<std::mutex> lock(mu_);
    return entries_.size();
}

const StructureEntry* StructureRegistry::entry(size_t i) const {
    std::lock_guard<std::mutex> lock(mu_);
    return i < entries_.size() ? entries_[i].get() : nullptr;
}

int StructureRegistry::find(std::string_view id) const {
    std::lock_guard<std::mutex> lock(mu_);
    for (size_t i = 0; i < entries_.size(); ++i)
        if (entries_[i]->id == id) return int(i);
    return -1;
}

void StructureRegistry::set_generator(size_t i, sg::Generator gen) {
    std::lock_guard<std::mutex> lock(mu_);
    if (i >= gens_.size()) return;
    gens_[i] = std::move(gen);
    cache_.clear();
}

bool StructureRegistry::has_generator(size_t i) const {
    std::lock_guard<std::mutex> lock(mu_);
    return i < gens_.size() && bool(gens_[i]);
}

size_t StructureRegistry::cached() const {
    std::lock_guard<std::mutex> lock(mu_);
    return cache_.size();
}

std::vector<ZoneInstance> StructureRegistry::zone_instances(uint64_t world_seed, int32_t zx, int32_t zy, const sg::GroundFn& ground,
                                                            const sg::SiteFn& site, bool* unsure, uint32_t* skipped) const {
    std::vector<ZoneInstance> out;
    std::vector<const StructureEntry*> list;
    {
        std::lock_guard<std::mutex> lock(mu_);
        for (const auto& e : entries_) list.push_back(e.get());
    }
    for (uint32_t i = 0; i < list.size(); ++i) {
        const sg::Structure& s = list[i]->s;
        if (s.def.placement.mode != sg::PlacementMode::Grid) continue;
        // instances_in_zone decides each square once; an anchor decided while a region was missing is taken again one by one
        const int64_t side = sg::square_columns(s);
        const int32_t ext = sg::structure_extent(s);
        const sg::Area zone = sg::zone_area(zx, zy);
        const int64_t sx0 = sg::floor_div(zone.x0 - ext, side), sx1 = sg::floor_div(zone.x1 - 1 + ext, side);
        const int64_t sy0 = sg::floor_div(zone.y0 - ext, side), sy1 = sg::floor_div(zone.y1 - 1 + ext, side);
        for (int64_t sy = sy0; sy <= sy1; ++sy)
            for (int64_t sx = sx0; sx <= sx1; ++sx) {
                // the chance and the column first, without the ground: most squares end here, and no region is needed
                const sg::Anchor bare = sg::square_anchor(s, world_seed, int32_t(sx), int32_t(sy), {}, {});
                if (bare.reject != sg::Reject::None) continue;
                if (!sg::instance_area(s, bare.x, bare.y).overlaps(zone)) continue;
                if (unsure) *unsure = false;
                const sg::Anchor a = sg::square_anchor(s, world_seed, int32_t(sx), int32_t(sy), ground, site);
                if (unsure && *unsure) {
                    if (skipped) ++*skipped;
                    continue;
                }
                if (a.reject == sg::Reject::None) out.push_back({i, a});
            }
    }
    return out;
}

bool StructureRegistry::may_touch(const std::vector<std::string>& ids, uint64_t world_seed, int32_t zx, int32_t zy, int32_t margin) const {
    std::vector<const StructureEntry*> list;
    {
        std::lock_guard<std::mutex> lock(mu_);
        for (const auto& e : entries_) list.push_back(e.get());
    }
    sg::Area zone = sg::zone_area(zx, zy);
    zone.x0 -= margin;
    zone.y0 -= margin;
    zone.x1 += margin;
    zone.y1 += margin;
    for (const StructureEntry* e : list) {
        if (!ids.empty() && std::find(ids.begin(), ids.end(), e->id) == ids.end()) continue;
        const sg::Structure& s = e->s;
        if (s.def.placement.mode != sg::PlacementMode::Grid) continue;
        const int64_t side = sg::square_columns(s);
        const int32_t ext = sg::structure_extent(s);
        const int64_t sx0 = sg::floor_div(zone.x0 - ext, side), sx1 = sg::floor_div(zone.x1 - 1 + ext, side);
        const int64_t sy0 = sg::floor_div(zone.y0 - ext, side), sy1 = sg::floor_div(zone.y1 - 1 + ext, side);
        for (int64_t sy = sy0; sy <= sy1; ++sy)
            for (int64_t sx = sx0; sx <= sx1; ++sx) {
                const sg::Anchor bare = sg::square_anchor(s, world_seed, int32_t(sx), int32_t(sy), {}, {});
                if (bare.reject == sg::Reject::None && sg::instance_area(s, bare.x, bare.y).overlaps(zone)) return true;
            }
    }
    return false;
}

bool StructureRegistry::has_claimers() const {
    std::lock_guard<std::mutex> lock(mu_);
    for (const auto& e : entries_)
        if (e->s.def.placement.mode == sg::PlacementMode::VanillaDungeon) return true;
    return false;
}

int StructureRegistry::claim_site(uint64_t world_seed, int32_t zx, int32_t zy, const sg::DungeonCell& cell) const {
    std::vector<const sg::Structure*> list;
    {
        std::lock_guard<std::mutex> lock(mu_);
        for (const auto& e : entries_) list.push_back(&e->s);   // registry order: claim.h's indices are the registry's
    }
    return sg::claim_site(list, world_seed, zx, zy, cell);
}

std::vector<ZoneClaim> StructureRegistry::zone_claims(uint64_t world_seed, int32_t zx, int32_t zy, const sg::CellFn& cells) const {
    std::vector<const sg::Structure*> list;
    {
        std::lock_guard<std::mutex> lock(mu_);
        for (const auto& e : entries_) list.push_back(&e->s);
    }
    std::vector<ZoneClaim> out;
    for (const sg::Claim& c : sg::claims_in_zone(list, world_seed, zx, zy, cells)) out.push_back({uint32_t(c.structure), c});
    return out;
}

std::shared_ptr<const sg::Layout> StructureRegistry::layout(size_t i, uint64_t world_seed, int32_t x, int32_t y,
                                                           const sg::GroundFn& ground, bool* unsure, LayoutInfo* info,
                                                           sg::GrowLog* log) {
    LayoutInfo local;
    LayoutInfo& in = info ? *info : local;
    in = LayoutInfo{};
    const sg::LayoutKey key{uint32_t(i), world_seed, x, y};
    const StructureEntry* e;
    sg::Generator gen;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (i >= entries_.size()) return nullptr;
        if (auto l = cache_.get(key)) {
            in.cached = true;
            return l;
        }
        e = entries_[i].get();
        gen = gens_[i];
    }
    // laid outside the lock: a custom generator is a mod's code, and two threads laying one instance get the same layout
    const auto t0 = Clock::now();
    if (unsure) *unsure = false;
    sg::Layout l;
    if (gen) {
        uint32_t n = 0;
        const sg::Generator counted = [&](sg::Builder& b) {
            const uint32_t prev = t_attempt;
            t_attempt = n++;
            gen(b);
            t_attempt = prev;
        };
        l = sg::generate(e->s, world_seed, x, y, ground, &counted, log, &in.attempts);
    } else {
        l = sg::generate(e->s, world_seed, x, y, ground, nullptr, log, &in.attempts);
    }
    in.ms = ms_since(t0);
    if (unsure && *unsure) {
        in.unsure = true;
        return nullptr;
    }
    if (!l.failed && !sg::layout_within_extent(e->s, l, x, y)) {
        l.failed = true;
        in.beyond = true;
    }
    auto shared = std::make_shared<const sg::Layout>(std::move(l));
    std::lock_guard<std::mutex> lock(mu_);
    cache_.put(key, shared);
    return shared;
}

// ------------------------------------------------------------------------------------------------------------- the game's side

sg::GroundFn structures_ground(cube_World* w, bool* unsure) {
    return [w, unsure](int32_t x, int32_t y) -> int32_t {
        int32_t z = 0;
        if (worldgen_terrain_z(w, x, y, &z) != KY_OK) {
            if (unsure) *unsure = true;
            return 0;
        }
        return z;
    };
}

sg::SiteFn structures_site(const cube_World* w, bool* unsure) {
    return [w, unsure](int32_t zx, int32_t zy) -> bool {
        KyubuWorldgenSite s = {};
        s.size = sizeof s;
        if (!worldgen_zone_site(w, zx, zy, &s)) {
            if (unsure) *unsure = true;
            return false;
        }
        return (s.flags & (KY_SITE_DUNGEON | KY_SITE_PALACE | KY_SITE_SETTLEMENT | KY_SITE_RUINS)) != 0;
    };
}

namespace {
bool cell_biome(cube_World* w, int32_t zx, int32_t zy, sg::DungeonCell* c) {
    sg::SiteClimate climate;
    if (!worldgen_zone_climate(w, zx, zy, &climate)) return false;
    c->biome = sg::site_biome(c->style, climate);
    return true;
}
}  // namespace

sg::CellFn structures_cells(const cube_World* w, bool* unsure) {
    return [w, unsure](int32_t zx, int32_t zy) -> sg::DungeonCell {
        KyubuWorldgenSite s = {};
        s.size = sizeof s;
        if (!worldgen_zone_site(w, zx, zy, &s)) {
            if (unsure) *unsure = true;
            return {};
        }
        sg::DungeonCell c;   // the cell's seed is left 0: the claim does not read it (claim.h)
        c.kind = s.cell_kind;
        c.style = s.cell_style;
        c.level = s.cell_level;
        c.rarity = s.cell_power;
        // only an ordinary dungeon's biome is asked for: the claim looks at no other cell
        if (c.kind == sg::kCellDungeon && !cell_biome(const_cast<cube_World*>(w), zx, zy, &c)) {
            if (unsure) *unsure = true;
            return {};
        }
        return c;
    };
}

namespace {

// structures_claimed, with the reason a claimed site is given back to the game (empty when no structure claimed it).
const StructureEntry* claimed(cube_World* w, int32_t zx, int32_t zy, std::string* refused) {
    StructureRegistry& reg = StructureRegistry::get();
    if (!w || !reg.has_claimers()) return nullptr;
    bool unsure = false;
    const sg::DungeonCell cell = structures_cells(w, &unsure)(zx, zy);
    if (unsure) return nullptr;
    const uint64_t seed = seed_of(w->seed);
    const int i = reg.claim_site(seed, zx, zy, cell);
    if (i < 0) return nullptr;
    const StructureEntry* e = reg.entry(size_t(i));
    if (!e || !e->owner || !e->owner->active()) return nullptr;
    const sg::GroundFn ground = structures_ground(w, &unsure);
    LayoutInfo info;
    const auto l = reg.layout(size_t(i), seed, sg::claim_anchor_x(zx), sg::claim_anchor_y(zy), ground, &unsure, &info);
    if (!l) {
        if (refused) *refused = e->id + " claimed it, but the ground it needs is in a region that is not loaded";
        return nullptr;
    }
    if (l->failed) {
        if (refused) *refused = e->id + (info.beyond ? " claimed it, but its generator laid it beyond growth.reach" : " claimed it, but has no valid layout");
        return nullptr;
    }
    return e;
}

cw_cube_World_generateDungeon_fn g_dungeon_next = nullptr;
KyubuId g_claim_hook = 0;

// The detour's decision: generateDungeon's x, y are the zone's first block column plus 32 (world.toml), so the zone is x / 256.
bool claim_skips(cube_World* w, int32_t x, int32_t y, bool large) {
    if (large || !w || x < 0 || y < 0) return false;   // the palace (large 1) is never claimed
    const int32_t zx = x / kZoneSide, zy = y / kZoneSide;
    std::string refused;
    const StructureEntry* e = claimed(w, zx, zy, &refused);
    if (!e) {
        if (!refused.empty()) KWARN("structures: zone %d %d: %s; the game's dungeon is built", zx, zy, refused.c_str());
        return false;
    }
    bool unsure = false;
    const uint8_t biome = structures_cells(w, &unsure)(zx, zy).biome;
    KINFO("structures: zone %d %d: the game's dungeon is claimed by %s and not built (biome %s)", zx, zy, e->id.c_str(),
          sg::kBiomeNames[biome < sg::kBiomeCount ? biome : sg::kBiomeNormal]);
    return true;
}

void __fastcall dungeon_detour(cube_World* self, void* edx, cube_Zone* zone, cube_Region* region, int32_t x, int32_t y, int32_t variant,
                               bool large) {
    if (claim_skips(self, x, y, large)) return;
    g_dungeon_next(self, edx, zone, region, x, y, variant, large);
}

}  // namespace

const StructureEntry* structures_claimed(cube_World* w, int32_t zx, int32_t zy) { return claimed(w, zx, zy, nullptr); }

bool claim_skips_for_test(cube_World* w, cube_Zone*, int32_t x, int32_t y, bool large) { return claim_skips(w, x, y, large); }

void install_claim_hook() {
    if (g_claim_hook || !StructureRegistry::get().has_claimers()) return;
    std::string why;
    if (!available(Prim::structures, &why) || !available(Prim::worldgen, &why)) {
        KWARN("structures: placement vanilla_dungeon is off: %s", why.c_str());
        return;
    }
    const uintptr_t target = verified_symbol(CW_SYM_cube_World_generateDungeon, &why);
    if (!target || Hooks::get().hook_function("kyubu", target, (void*)&dungeon_detour, kLoaderPriority, (void**)&g_dungeon_next,
                                              &g_claim_hook, &why) != KY_OK) {
        KERROR("structures: placement vanilla_dungeon is off: cannot detour %s: %s", CW_SYM_cube_World_generateDungeon, why.c_str());
        g_claim_hook = 0;
        g_dungeon_next = nullptr;
        return;
    }
    KINFO("structures: the dungeon detour is installed (%s)", CW_SYM_cube_World_generateDungeon);
}

void remove_claim_hook() {
    if (g_claim_hook) Hooks::get().remove("kyubu", g_claim_hook);
    g_claim_hook = 0;
    g_dungeon_next = nullptr;
}

// ---- Site areas: a claimed site's area holds the whole structure (placement.area)

namespace {

cw_region_generate_fn g_region_next = nullptr;
KyubuId g_area_hook = 0;
std::mutex g_area_mu;
std::set<std::pair<int32_t, int32_t>> g_area_logged;   // zones whose widening was logged once

constexpr int32_t kRegionsPerAxis = 1024, kZonesPerRegion = 64;

}  // namespace

int structures_widen_areas(cube_World* w, int32_t region_x, int32_t region_y) {
    StructureRegistry& reg = StructureRegistry::get();
    if (!w || !reg.has_claimers() || region_x < 0 || region_y < 0 || region_x >= kRegionsPerAxis || region_y >= kRegionsPerAxis) return 0;
    cube_Region* r = w->regions[size_t(region_x) * kRegionsPerAxis + size_t(region_y)];
    if (!r) return 0;
    const uint64_t seed = seed_of(w->seed);
    int widened = 0;
    for (cube_MissionData& m : r->records) {
        int32_t zx = 0, zy = 0;
        if (!structures_record_zone(&m, &zx, &zy) || zx / kZonesPerRegion != region_x || zy / kZonesPerRegion != region_y) continue;
        // the dungeon zone's own cell, as the claim of generateDungeon's detour reads it (a palace's, kind 5, is never claimed)
        const cube_RegionCell& c = r->cells[size_t(zx % kZonesPerRegion) * kZonesPerRegion + size_t(zy % kZonesPerRegion)];
        sg::DungeonCell cell;
        cell.kind = c.kind;
        cell.style = c.style;
        cell.level = c.level;
        if (cell.kind != sg::kCellDungeon || !cell_biome(w, zx, zy, &cell)) continue;
        const int i = reg.claim_site(seed, zx, zy, cell);
        if (i < 0) continue;
        const StructureEntry* e = reg.entry(size_t(i));
        if (!e || !e->owner || !e->owner->active()) continue;
        const float before = m.size, after = sg::claim_area_radius(e->s, before);
        if (after == before) continue;
        m.size = after;
        ++widened;
        bool log = false;
        {
            std::lock_guard<std::mutex> lock(g_area_mu);
            log = g_area_logged.size() < 4096 && g_area_logged.insert({zx, zy}).second;
        }
        if (log)
            KINFO("structures: zone %d %d: %s widens the site's area from %.0f to %.0f blocks (footprint %d)", zx, zy, e->id.c_str(),
                  double(before), double(after), sg::claim_area(e->s));
    }
    return widened;
}

namespace {

// region_generate(grid_row, grid_column) makes region (row, column) and stores it in World.regions; the zone thread calls it before the
// region's first zone, so the zones and the quests see the widened areas from the start.
void __fastcall region_detour(cube_World* self, void* edx, int32_t row, int32_t column) {
    g_region_next(self, edx, row, column);
    structures_widen_areas(self, row, column);
}

}  // namespace

void install_area_hook() {
    if (g_area_hook || !StructureRegistry::get().has_claimers()) return;
    std::string why;
    if (!available(Prim::structure_areas, &why)) {
        KWARN("structures: claimed sites keep the game's area (radius 150): %s", why.c_str());
        return;
    }
    const uintptr_t target = verified_symbol(CW_SYM_region_generate, &why);
    if (!target || Hooks::get().hook_function("kyubu", target, (void*)&region_detour, kLoaderPriority, (void**)&g_region_next,
                                              &g_area_hook, &why) != KY_OK) {
        KERROR("structures: claimed sites keep the game's area: cannot detour %s: %s", CW_SYM_region_generate, why.c_str());
        g_area_hook = 0;
        g_region_next = nullptr;
        return;
    }
    KINFO("structures: the site area detour is installed (%s)", CW_SYM_region_generate);
}

void remove_area_hook() {
    if (g_area_hook) Hooks::get().remove("kyubu", g_area_hook);
    g_area_hook = 0;
    g_region_next = nullptr;
}

// ---- Site titles: a claimed site's own name on the world map and in the place banner (placement.title, Cube.exe only)

std::wstring structures_title_text(const std::string& title, const std::wstring& name) {
    std::wstring w;
    if (!title.empty()) {
        const int n = MultiByteToWideChar(CP_UTF8, 0, title.data(), (int)title.size(), nullptr, 0);
        if (n > 0) {
            w.resize(size_t(n));
            MultiByteToWideChar(CP_UTF8, 0, title.data(), (int)title.size(), &w[0], n);
        }
    }
    const size_t at = w.find(L'@');
    if (at != std::wstring::npos) w.replace(at, 1, name);
    return w;
}

bool structures_record_zone(const cube_MissionData* record, int32_t* zx, int32_t* zy) {
    if (!record || record->place_category_id != kRecordDungeon) return false;
    // the centre, in blocks times 65536: a dungeon's record is centred on its zone's centre column (region_generate)
    const uint64_t bx = record->origin_x >> 16, by = record->origin_y >> 16;
    if (bx >= uint64_t(kLimit) || by >= uint64_t(kLimit)) return false;
    *zx = int32_t(bx) / kZoneSide;
    *zy = int32_t(by) / kZoneSide;
    return true;
}

const StructureEntry* structures_titled(cube_World* w, const cube_MissionData* record) {
    StructureRegistry& reg = StructureRegistry::get();
    int32_t zx = 0, zy = 0;
    if (!reg.has_claimers() || !structures_record_zone(record, &zx, &zy)) return nullptr;
    sg::DungeonCell c;   // the record copies the dungeon cell's style and level; the biome is the World's to say
    c.kind = 3;
    c.style = uint8_t(record->style > 0xFF ? 0xFF : record->style);
    c.level = int32_t(record->area_level);
    if (!w || !cell_biome(w, zx, zy, &c)) return nullptr;
    const int i = reg.claim_site(seed_of(w->seed), zx, zy, c);
    if (i < 0) return nullptr;
    const StructureEntry* e = reg.entry(size_t(i));
    if (!e || !e->owner || !e->owner->active() || e->s.def.placement.title.empty()) return nullptr;
    return e;
}

namespace {
// The text of a game std::wstring whose size and capacity were checked (MSVC 2012 layout: in place while the capacity is under 8).
std::wstring scenery_text(const std_wstring& s) {
    const wchar_t* p = s.capacity > 7 ? s.bx.ptr : s.bx.buf;
    return p ? std::wstring(p, s.size) : std::wstring();
}
}  // namespace

std::vector<std_wstring*> structures_scenery_forms(const std_map* vars, const std::wstring& prefix, const std::wstring& random,
                                                  bool* bad) {
    std::vector<std_wstring*> out;
    auto fail = [&]() {
        if (bad) *bad = true;
        out.clear();
        return out;
    };
    const std_tree_node* head = vars ? vars->head : nullptr;
    if (!head || !head->isnil || !head->left) return fail();
    const std_tree_node* node = head->left;   // the smallest key; the head itself when the map is empty
    for (uint32_t i = 0; node != head; ++i) {
        if (i >= kSceneryWalkMax || !node || node->isnil || !node->left || !node->right || !node->parent) return fail();
        uint8_t* element = (uint8_t*)node + kTreeElementOffset;
        const std_wstring* key = (const std_wstring*)element;
        std_wstring* value = (std_wstring*)(element + sizeof(std_wstring));
        if (key->size > 4096 || key->capacity < key->size || value->size > 4096 || value->capacity < value->size) return fail();
        if (scenery_text(*key).compare(0, prefix.size(), prefix) == 0 && scenery_text(*value).find(random) != std::wstring::npos)
            out.push_back(value);
        if (!node->right->isnil) {   // the next key: the leftmost of the right subtree, else the first parent reached from its left
            node = node->right;
            for (uint32_t j = 0; !node->left->isnil; ++j) {
                if (j >= kSceneryWalkMax) return fail();
                node = node->left;
                if (!node->left) return fail();
            }
        } else {
            const std_tree_node* p = node->parent;
            for (uint32_t j = 0; p && !p->isnil && node == p->right; ++j) {
                if (j >= kSceneryWalkMax) return fail();
                node = p;
                p = p->parent;
            }
            if (!p) return fail();
            node = p;
        }
    }
    return out;
}

namespace {

cw_cube_Speech_regionName_fn g_label_next = nullptr;
cw_cube_World_randomName_fn g_random_name = nullptr;
cw_wstring_assign_cstr_fn g_wstring_assign = nullptr;
KyubuId g_label_hook = 0;
std::mutex g_label_mu;
std::set<std::pair<int32_t, int32_t>> g_label_logged;   // zones whose title was logged once

// The text of a game std::wstring (MSVC 2012 layout: in place while the capacity is under 8).
std::wstring game_text(const std_wstring& s) {
    if (s.size > 4096 || s.capacity < s.size) return {};
    const wchar_t* p = s.capacity > 7 ? s.bx.ptr : s.bx.buf;
    return p ? std::wstring(p, s.size) : std::wstring();
}

std::string utf8(const std::wstring& w) {
    std::string out;
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n > 0) {
        out.resize(size_t(n));
        WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &out[0], n, nullptr, nullptr);
    }
    return out;
}

// The game builds its name first, so `out` is always a constructed string; a claimed site's title then replaces its text.
std_wstring* __fastcall label_detour(void* self, void* edx, std_wstring* out, cube_World* world, cube_MissionData* record) {
    std_wstring* r = g_label_next(self, edx, out, world, record);
    if (!out || !world || !record) return r;
    const StructureEntry* e = structures_titled(world, record);
    if (!e) return r;
    int32_t zx = 0, zy = 0;
    structures_record_zone(record, &zx, &zy);
    std_wstring name = {};
    g_random_name(world, edx, &name, record->seed, -1);
    const std::wstring random = game_text(name);
    if (name.capacity > 7 && name.bx.ptr) game_delete(name.bx.ptr);
    const std::wstring text = structures_title_text(e->s.def.placement.title, random);
    if (text.empty()) return r;
    std::wstring before;
    bool log = false;
    {
        std::lock_guard<std::mutex> lock(g_label_mu);
        if (g_label_logged.size() < 4096 && g_label_logged.insert({zx, zy}).second) {
            log = true;
            before = game_text(*out);
        }
    }
    g_wstring_assign(out, edx, text.c_str());
    if (log)
        KINFO("structures: zone %d %d: %s titles the site '%s' (the game's '%s', name '%s')", zx, zy, e->id.c_str(),
              utf8(text).c_str(), utf8(before).c_str(), utf8(random).c_str());
    return r;
}

// ---- Site names in sentences: the forms cube::World::addScenery puts in a quest's or a villager's sentence (Cube.exe only)

cw_cube_World_addScenery_fn g_scenery_next = nullptr;
KyubuId g_scenery_hook = 0;
std::set<std::pair<int32_t, int32_t>> g_scenery_logged;   // zones whose sentence names were logged once (under g_label_mu)

void __fastcall scenery_detour(cube_World* self, void* edx, const std_wstring* name, cube_MissionData* record,
                               cube_SpeechContext* context) {
    g_scenery_next(self, edx, name, record, context);
    if (!self || !name || !record || !context) return;
    const StructureEntry* e = structures_titled(self, record);
    if (!e) return;
    std_wstring rn = {};
    g_random_name(self, edx, &rn, record->seed, -1);
    const std::wstring random = game_text(rn);
    if (rn.capacity > 7 && rn.bx.ptr) game_delete(rn.bx.ptr);
    const std::wstring text = structures_title_text(e->s.def.placement.title, random);
    const std::wstring var = game_text(*name);
    if (text.empty() || random.empty() || var.empty()) return;
    bool bad = false;
    const std::vector<std_wstring*> forms = structures_scenery_forms(&context->variables, L"@" + var + L"_", random, &bad);
    int32_t zx = 0, zy = 0;
    structures_record_zone(record, &zx, &zy);
    bool log = false;
    {
        std::lock_guard<std::mutex> lock(g_label_mu);
        log = g_scenery_logged.size() < 4096 && g_scenery_logged.insert({zx, zy}).second;
    }
    if (bad) {
        if (log) KWARN("structures: zone %d %d: a sentence's variables are not a tree the loader can walk; its names stay the game's", zx, zy);
        return;
    }
    std::string seen;
    if (log)
        for (const std_wstring* f : forms) seen += (seen.empty() ? "'" : ", '") + utf8(game_text(*f)) + "'";
    for (std_wstring* f : forms) g_wstring_assign(f, edx, text.c_str());
    if (log)
        KINFO("structures: zone %d %d: %s names the site '%s' in %u '@%s_' form(s) of a sentence (the game's %s)", zx, zy, e->id.c_str(),
              utf8(text).c_str(), unsigned(forms.size()), utf8(var).c_str(), seen.empty() ? "none" : seen.c_str());
}

bool any_title() {
    StructureRegistry& reg = StructureRegistry::get();
    for (size_t i = 0; i < reg.size(); ++i)
        if (const StructureEntry* e = reg.entry(i))
            if (e->s.def.placement.mode == sg::PlacementMode::VanillaDungeon && !e->s.def.placement.title.empty()) return true;
    return false;
}

}  // namespace

void install_title_hook() {
    if (g_label_hook || L().host.host == KY_HOST_SERVER || !any_title()) return;
    std::string why;
    if (!available(Prim::structure_titles, &why)) {
        KWARN("structures: placement.title is off (the game's labels stay): %s", why.c_str());
        return;
    }
    g_random_name = (cw_cube_World_randomName_fn)verified_symbol(CW_SYM_cube_World_randomName, &why);
    g_wstring_assign = g_random_name ? (cw_wstring_assign_cstr_fn)verified_symbol(CW_SYM_wstring_assign_cstr, &why) : nullptr;
    const uintptr_t target = g_wstring_assign ? verified_symbol(CW_SYM_cube_Speech_regionName, &why) : 0;
    if (!target || Hooks::get().hook_function("kyubu", target, (void*)&label_detour, kLoaderPriority, (void**)&g_label_next,
                                              &g_label_hook, &why) != KY_OK) {
        KERROR("structures: placement.title is off: cannot detour %s: %s", CW_SYM_cube_Speech_regionName, why.c_str());
        g_label_hook = 0;
        g_label_next = nullptr;
        return;
    }
    KINFO("structures: the site title detour is installed (%s)", CW_SYM_cube_Speech_regionName);
}

void install_scenery_hook() {
    if (g_scenery_hook || L().host.host == KY_HOST_SERVER || !any_title()) return;
    std::string why;
    if (!available(Prim::structure_scenery, &why)) {
        KWARN("structures: quest and talk sentences keep the game's site names: %s", why.c_str());
        return;
    }
    g_random_name = (cw_cube_World_randomName_fn)verified_symbol(CW_SYM_cube_World_randomName, &why);
    g_wstring_assign = g_random_name ? (cw_wstring_assign_cstr_fn)verified_symbol(CW_SYM_wstring_assign_cstr, &why) : nullptr;
    const uintptr_t target = g_wstring_assign ? verified_symbol(CW_SYM_cube_World_addScenery, &why) : 0;
    if (!target || Hooks::get().hook_function("kyubu", target, (void*)&scenery_detour, kLoaderPriority, (void**)&g_scenery_next,
                                              &g_scenery_hook, &why) != KY_OK) {
        KERROR("structures: quest and talk sentences keep the game's site names: cannot detour %s: %s", CW_SYM_cube_World_addScenery,
               why.c_str());
        g_scenery_hook = 0;
        g_scenery_next = nullptr;
        return;
    }
    KINFO("structures: the site name detour for sentences is installed (%s)", CW_SYM_cube_World_addScenery);
}

namespace {
uint32_t g_scan_loaded = 0, g_scan_failed = 0;
}

void structures_scan_begin() {
    StructureRegistry::get().clear();
    g_scan_loaded = g_scan_failed = 0;
}

void structures_scan_end() {
    if (g_scan_loaded || g_scan_failed) KINFO("structures: %u structure(s) loaded, %u refused", g_scan_loaded, g_scan_failed);
    install_claim_hook();   // only when a vanilla_dungeon structure loaded
    install_area_hook();    // the same, on both exes: the server starts a site's quest, the client shows its tag
    install_title_hook();   // only on Cube.exe, when one of them has a title
    install_scenery_hook();   // the same: the quest tag's and the villagers' sentences
}

void structures_scan() {
    structures_scan_begin();
    for (Mod* m : ModManager::get().ordered()) structures_scan_mod(m);
    structures_scan_end();
}

void structures_scan_mod(Mod* m) {
    StructureRegistry& reg = StructureRegistry::get();
    uint32_t& loaded = g_scan_loaded;
    uint32_t& failed = g_scan_failed;
    {
        if (!m->active() || !m->pkg) return;
        const std::string root = normalize_rel(m->manifest.assets);
        const std::string dir = root.empty() ? kStructuresDir : root + "/" + kStructuresDir;
        std::vector<std::string> rels = m->pkg->list(dir);
        if (rels.empty()) return;
        std::sort(rels.begin(), rels.end());
        // A zip mod's files are put on disk first (its cache folder), so the structure loader reads them as a folder mod's.
        std::vector<std::pair<std::string, std::string>> files;   // shown, disk path
        for (const std::string& rel : rels) {
            auto disk = m->pkg->materialize(rel, m->cache_dir);
            const bool top = rel.size() > dir.size() + 1 && rel.find('/', dir.size() + 1) == std::string::npos;
            if (top && ends_with_ci(rel, kStructureSuffix)) {
                if (!disk) {
                    KERROR("structures: %s: %s: cannot read the file", m->id.c_str(), rel.c_str());
                    ++failed;
                    continue;
                }
                files.emplace_back(rel, *disk);
            }
        }
        for (const auto& [rel, disk] : files) {
            sg::Structure s;
            std::string err;
            if (!sg::load_structure(disk, &s, &err)) {
                KERROR("structures: %s: %s", m->id.c_str(), err.c_str());
                ++failed;
                continue;
            }
            const bool claim = s.def.placement.mode == sg::PlacementMode::VanillaDungeon;
            const size_t pieces = s.pieces.size();
            if (!reg.add(m, std::move(s), &err)) {
                KERROR("structures: %s: %s: %s", m->id.c_str(), rel.c_str(), err.c_str());
                ++failed;
                continue;
            }
            ++loaded;
            KINFO("structures: %s: %s loaded (%u pieces)%s", m->id.c_str(), rel.c_str(), unsigned(pieces),
                  claim ? ", placement vanilla_dungeon" : "");
        }
    }
}

void structures_build_zone() {
    const WorldgenZone* zn = worldgen_zone();
    StructureRegistry& reg = StructureRegistry::get();
    if (!zn || !reg.size()) return;
    static std::once_flag off_logged;
    std::string why;
    if (!available(Prim::structures, &why) || !worldgen_write_ready(&why)) {
        std::call_once(off_logged, [&] { KWARN("structures: not built: %s", why.c_str()); });
        return;
    }
    const auto t0 = Clock::now();
    const uint64_t seed = seed_of(zn->seed);
    bool unsure = false;
    const sg::GroundFn ground = structures_ground(zn->world, &unsure);
    const sg::SiteFn site = structures_site(zn->world, &unsure);
    uint32_t skipped = 0;
    const std::vector<ZoneInstance> list = reg.zone_instances(seed, zn->zone_x, zn->zone_y, ground, site, &unsure, &skipped);
    if (skipped)
        KWARN("structures: zone %d %d: %u instance(s) not built: their anchor's region is not loaded", zn->zone_x, zn->zone_y, skipped);
    // the claimed dungeons (vanilla_dungeon) whose area reaches this zone, from the cells of the zone and its neighbours
    std::vector<ZoneClaim> claims;
    if (reg.has_claimers()) {
        bool cells_unsure = false;
        claims = reg.zone_claims(seed, zn->zone_x, zn->zone_y, structures_cells(zn->world, &cells_unsure));
        if (cells_unsure)
            KWARN("structures: zone %d %d: a neighbour's region is not loaded: a dungeon it claims would not be built here", zn->zone_x,
                  zn->zone_y);
    }
    if (list.empty() && claims.empty()) return;
    const sg::Area area = sg::zone_area(zn->zone_x, zn->zone_y);
    KyubuWorldgenSite here = {};
    here.size = sizeof here;
    worldgen_zone_site(zn->world, zn->zone_x, zn->zone_y, &here);
    double lay_ms = 0, stamp_ms = 0;
    uint32_t built = 0;
    // one instance: its layout, its part of the zone, its props, structure.built
    const auto build = [&](uint32_t index, int32_t ax, int32_t ay, const PropZone& pz, const char* what) {
        const StructureEntry* e = reg.entry(index);
        Mod* m = e ? e->owner : nullptr;
        if (!m || !m->active()) return;
        LayoutInfo info;
        const auto l = reg.layout(index, seed, ax, ay, ground, &unsure, &info);
        lay_ms += info.ms;
        if (!l) {
            KWARN("structures: zone %d %d: %s at %d %d not built: the ground it needs is in a region that is not loaded", zn->zone_x,
                  zn->zone_y, e->id.c_str(), ax, ay);
            return;
        }
        if (!info.cached && info.ms > kBudgetMs)
            KWARN("structures: %s at %d %d: laid in %.2f ms (budget %.0f ms)", e->id.c_str(), ax, ay, info.ms, kBudgetMs);
        if (l->failed) {
            if (!info.cached)
                KWARN("structures: %s at %d %d: %s, not built", e->id.c_str(), ax, ay,
                      info.beyond ? "its generator laid it beyond growth.reach" : "no valid layout");
            return;
        }
        const auto t1 = Clock::now();
        std::vector<uint32_t> props;
        uint32_t clipped = 0, written = 0;
        const sg::RunSink runs = [&](int32_t x, int32_t y, int32_t z0, int32_t z1, sg::Block b) {
            const int32_t za = std::max<int32_t>(z0, KY_WORLDGEN_Z_MIN), zb = std::min<int64_t>(z1, int64_t(KY_WORLDGEN_Z_MAX) + 1);
            const int32_t kept = std::max(zb - za, 0);
            clipped += uint32_t((z1 - z0) - kept);
            if (!kept) return;
            worldgen_write_run(x, y, za, zb, KyubuBlock{{b.r, b.g, b.b}, b.type});
            written += uint32_t(kept);
        };
        const sg::StampCount n = sg::stamp_area(
            e->s, *l, area,
            [&](int32_t x, int32_t y, int32_t z, sg::Block b) {
                if (z < KY_WORLDGEN_Z_MIN || z > KY_WORLDGEN_Z_MAX) {
                    ++clipped;
                    return;
                }
                worldgen_write_block(x, y, z, KyubuBlock{{b.r, b.g, b.b}, b.type});
                ++written;
            },
            &props, &runs);
        const KyubuModHandle self = m->handle(zn->side);
        uint32_t added = 0;
        // the model props of this instance in this zone are one group, replaced when the zone is made again. Cube.exe draws them,
        // whichever side's event built the zone (single player builds on the server side of the one World); Server.exe skips them.
        const bool drawn = L().host.host != KY_HOST_SERVER && has_model_props(e->s);
        ModelPropBatch models;
        for (uint32_t p : props)
            if (structure_prop_add(self, e->s, l->props[p], pz, e->id, drawn ? &models : nullptr)) ++added;
        if (drawn)
            model_props_set_structure(m, structure_group_key(e->id, ax, ay, zn->zone_x, zn->zone_y), models.props);
        stamp_ms += ms_since(t1);
        ++built;
        KyubuStructureBuiltData d = {};
        d.id = e->id.c_str();
        d.anchor[0] = ax;
        d.anchor[1] = ay;
        d.anchor[2] = l->pieces.empty() ? 0 : l->pieces.front().pos.z;
        d.zone_x = zn->zone_x;
        d.zone_y = zn->zone_y;
        d.pieces = n.pieces;
        d.props = n.props;
        d.blocks = written;
        d.world = zn->world;
        d.zone = zn->zone;
        d.level = pz.level;
        KINFO("structures: zone %d %d: %s%s at %d %d: %u piece(s), %u block(s), %u of %u prop(s) added%s", zn->zone_x, zn->zone_y,
              e->id.c_str(), what, ax, ay, n.pieces, d.blocks, added, n.props,
              clipped ? fmt(", %u block(s) outside the z range", clipped).c_str() : "");
        Events::get().emit("structure.built", zn->side, &d, sizeof d);
    };
    const PropZone grid_zone{zn->side, here.cell_level, 0, false};
    for (const ZoneInstance& in : list) build(in.structure, in.anchor.x, in.anchor.y, grid_zone, "");
    for (const ZoneClaim& c : claims) {
        // its spawns are the dungeon's: the cell's level and +N, the dungeon flag; the same in each zone it reaches
        const PropZone pz{zn->side, c.claim.cell.level, c.claim.cell.rarity, true};
        const std::string what = fmt(" (the dungeon of zone %d %d)", c.claim.zx, c.claim.zy);
        build(c.structure, c.claim.x, c.claim.y, pz, what.c_str());
    }
    const double total = ms_since(t0);
    KINFO("structures: zone %d %d: %u instance(s) built in %.2f ms (laying %.2f ms, stamping %.2f ms)", zn->zone_x, zn->zone_y, built,
          total, lay_ms, stamp_ms);
    if (stamp_ms > kBudgetMs) KWARN("structures: zone %d %d: stamped in %.2f ms (budget %.0f ms)", zn->zone_x, zn->zone_y, stamp_ms, kBudgetMs);
}

// ---------------------------------------------------------------------------------------------------------------------- API

namespace {

Mod* mod_of(KyubuModHandle self, KyubuSide* side) { return ModManager::get().from_handle(self, side); }

sg::Builder* builder_of(KyubuStructureBuilder* b) {
    auto* p = reinterpret_cast<sg::Builder*>(b);
    return p && p == t_builder ? p : nullptr;
}

KyubuSide gen_side(const Mod* m) {
    if (const WorldgenZone* z = worldgen_zone()) return z->side;
    if (t_gen_side != KY_SIDE_NONE) return t_gen_side;
    return m->has_side(KY_SIDE_SERVER) ? KY_SIDE_SERVER : KY_SIDE_CLIENT;
}

KyubuResult KYUBU_CALL k_structure_register(KyubuModHandle self, const char* id, KyubuStructureGenerator generator, void* user) {
    KyubuSide side = KY_SIDE_NONE;
    Mod* m = mod_of(self, &side);
    if (!m || !id) return KY_E_INVALID_ARG;
    StructureRegistry& reg = StructureRegistry::get();
    const int i = reg.find(m->id + ":" + id);
    if (i < 0) return KY_E_NOT_FOUND;
    if (!generator) {
        reg.set_generator(size_t(i), {});
        KINFO("structures: %s:%s is laid by the grower again", m->id.c_str(), id);
        return KY_OK;
    }
    const std::string full = m->id + ":" + id;
    reg.set_generator(size_t(i), [m, generator, user, full](sg::Builder& b) {
        const KyubuSide s = gen_side(m);
        sg::Builder* prev = t_builder;
        t_builder = &b;
        const bool ok = ModManager::get().invoke(m, s, "structure generator",
                                                 [&] { generator(m->handle(s), reinterpret_cast<KyubuStructureBuilder*>(&b), user); });
        t_builder = prev;
        if (!ok) b.fail("the generator of " + full + " did not run (its mod faulted or is not active)");
    });
    KINFO("structures: %s is laid by a custom generator", full.c_str());
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_attempt(KyubuModHandle, KyubuStructureBuilder* b, KyubuStructureAttempt* out) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (!out || out->size < sizeof(KyubuStructureAttempt)) return KY_E_INVALID_ARG;
    out->anchor[0] = p->anchor().x;
    out->anchor[1] = p->anchor().y;
    out->anchor[2] = p->anchor().z;
    out->attempt = t_attempt;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_random(KyubuModHandle, KyubuStructureBuilder* b, uint32_t bound, uint32_t* out) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (!out) return KY_E_INVALID_ARG;
    *out = bound ? uint32_t(p->rng().below(bound)) : uint32_t(p->rng().next());
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_piece(KyubuModHandle, KyubuStructureBuilder* b, const char* name, int32_t* index) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (!name || !index) return KY_E_INVALID_ARG;
    const int i = p->piece(name);
    if (i < 0) return KY_E_NOT_FOUND;
    *index = i;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_connector(KyubuModHandle, KyubuStructureBuilder* b, uint32_t piece, const char* name, int32_t* index) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (!name || !index) return KY_E_INVALID_ARG;
    if (piece >= p->structure().pieces.size()) return KY_E_NOT_FOUND;
    const int i = p->connector(piece, name);
    if (i < 0) return KY_E_NOT_FOUND;
    *index = i;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_place(KyubuModHandle, KyubuStructureBuilder* b, uint32_t piece, int32_t x, int32_t y, int32_t z,
                                       int32_t rotation, int32_t* placed) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (piece >= p->structure().pieces.size()) return KY_E_NOT_FOUND;
    const int i = p->place(piece, {x, y, z}, rotation);
    if (i < 0) return KY_E_NOT_FOUND;
    if (placed) *placed = i;
    return KY_OK;
}

// attach and cap: -1 from the builder is a wrong index or connectors that cannot meet; the indices are checked first.
bool placed_conn_ok(const sg::Builder& p, uint32_t at, uint32_t conn) {
    const auto& pieces = p.layout().pieces;
    return at < pieces.size() && conn < p.structure().pieces[pieces[at].piece].connectors.size();
}

KyubuResult KYUBU_CALL k_builder_attach(KyubuModHandle, KyubuStructureBuilder* b, uint32_t at, uint32_t at_conn, uint32_t piece,
                                        uint32_t conn, int32_t rotation, int32_t* placed) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (!placed_conn_ok(*p, at, at_conn) || piece >= p->structure().pieces.size() ||
        conn >= p->structure().pieces[piece].connectors.size())
        return KY_E_NOT_FOUND;
    const int i = p->attach(at, at_conn, piece, conn, rotation);
    if (i < 0) return KY_E_REFUSED;
    if (placed) *placed = i;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_cap(KyubuModHandle, KyubuStructureBuilder* b, uint32_t at, uint32_t at_conn, int32_t* placed) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (!placed_conn_ok(*p, at, at_conn)) return KY_E_NOT_FOUND;
    const int i = p->cap(at, at_conn);
    if (i < 0) return KY_E_REFUSED;
    if (placed) *placed = i;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_fits(KyubuModHandle, KyubuStructureBuilder* b, uint32_t piece, int32_t x, int32_t y, int32_t z,
                                      int32_t rotation, uint32_t* flags) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (!flags) return KY_E_INVALID_ARG;
    if (piece >= p->structure().pieces.size()) return KY_E_NOT_FOUND;
    sg::PlacedPiece pp;
    pp.piece = piece;
    pp.pos = {x, y, z};
    pp.rot = uint8_t(((rotation % 4) + 4) % 4);
    pp.size = p->structure().pieces[piece].size;
    *flags = (p->fits(pp) ? KY_FITS_FREE : 0u) | (p->in_limits(pp) ? KY_FITS_LIMITS : 0u);
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_open(KyubuModHandle, KyubuStructureBuilder* b, uint32_t* pairs, uint32_t max, uint32_t* count) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (!count || (!pairs && max)) return KY_E_INVALID_ARG;
    const auto open = p->open_connectors();
    for (uint32_t i = 0; i < open.size() && i < max; ++i) {
        pairs[2 * i] = open[i].first;
        pairs[2 * i + 1] = open[i].second;
    }
    *count = uint32_t(open.size());
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_fill(KyubuModHandle, KyubuStructureBuilder* b, int32_t x0, int32_t y0, int32_t z0, int32_t x1,
                                      int32_t y1, int32_t z1, const KyubuBlock* block) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (!block || x1 < x0 || y1 < y0 || z1 < z0) return KY_E_INVALID_ARG;
    p->fill({{x0, y0, z0}, {x1, y1, z1}}, sg::Block{block->color[0], block->color[1], block->color[2], block->type});
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_prop(KyubuModHandle, KyubuStructureBuilder* b, const KyubuStructureProp* prop) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (!prop || prop->size < sizeof(KyubuStructureProp) || !prop->kind || !*prop->kind || prop->box[0] < 1 || prop->box[1] < 1 ||
        prop->box[2] < 1 || prop->facing < 0 || prop->facing > 5 || (!prop->params && prop->param_count))
        return KY_E_INVALID_ARG;
    sg::Prop pr;
    pr.kind = prop->kind;
    pr.pos = {prop->pos[0], prop->pos[1], prop->pos[2]};
    pr.size = {prop->box[0], prop->box[1], prop->box[2]};
    pr.facing = sg::Dir(prop->facing);
    for (uint32_t i = 0; i < prop->param_count; ++i) {
        const char* k = prop->params[2 * i];
        const char* v = prop->params[2 * i + 1];
        if (!k || !v) return KY_E_INVALID_ARG;
        pr.params.emplace_back(k, v);
    }
    p->add_prop(std::move(pr));
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_fail(KyubuModHandle, KyubuStructureBuilder* b, const char* reason) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    p->fail(reason ? reason : "the generator gave up");
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_ground(KyubuModHandle, KyubuStructureBuilder* b, int32_t x, int32_t y, int32_t* z) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (!z) return KY_E_INVALID_ARG;
    return p->ground(x, y, z) ? KY_OK : KY_E_UNAVAILABLE;
}

void copy_id(char* dst, const std::string& id) {
    std::memset(dst, 0, KY_STRUCTURE_ID_MAX);
    std::memcpy(dst, id.data(), std::min<size_t>(id.size(), KY_STRUCTURE_ID_MAX - 1));
}

struct Found {
    uint32_t structure;
    int32_t x, y, z;
    uint32_t flags;
    int64_t d2;
};

KyubuResult KYUBU_CALL k_structure_find(KyubuModHandle self, const char* id, int32_t x, int32_t y, int32_t radius,
                                        KyubuStructureInstance* out, uint32_t max, uint32_t* count) {
    GameCall g(self, Prim::structures, "structure_find");
    if (!g) return g.result();
    if (!count || (!out && max)) return g.refuse(KY_E_INVALID_ARG, "count is NULL, or out is NULL with max above 0");
    for (uint32_t i = 0; i < max; ++i)
        if (out[i].size < sizeof(KyubuStructureInstance)) return g.refuse(KY_E_INVALID_ARG, "out[i].size is short");
    if (radius < 0 || radius > 65536) return g.refuse(KY_E_INVALID_ARG, "radius is outside 0 to 65,536");
    StructureRegistry& reg = StructureRegistry::get();
    int only = -1;
    if (id && (only = reg.find(id)) < 0) return KY_E_NOT_FOUND;
    cube_World* w = g.world();
    const uint64_t seed = seed_of(w->seed);
    bool unsure = false;
    const sg::GroundFn ground = structures_ground(w, &unsure);
    const sg::SiteFn site = structures_site(w, &unsure);
    std::vector<Found> found;
    for (size_t i = 0; i < reg.size(); ++i) {
        if (only >= 0 && int(i) != only) continue;
        const StructureEntry* e = reg.entry(i);
        const sg::Structure& s = e->s;
        if (s.def.placement.mode != sg::PlacementMode::Grid) continue;
        const int64_t side = sg::square_columns(s);
        for (int64_t sy = sg::floor_div(int64_t(y) - radius, side); sy <= sg::floor_div(int64_t(y) + radius, side); ++sy)
            for (int64_t sx = sg::floor_div(int64_t(x) - radius, side); sx <= sg::floor_div(int64_t(x) + radius, side); ++sx) {
                const sg::Anchor bare = sg::square_anchor(s, seed, int32_t(sx), int32_t(sy), {}, {});
                if (bare.reject != sg::Reject::None) continue;
                const int64_t dx = int64_t(bare.x) - x, dy = int64_t(bare.y) - y;
                if (dx < -radius || dx > radius || dy < -radius || dy > radius) continue;
                Found f{uint32_t(i), bare.x, bare.y, 0, 0, dx * dx + dy * dy};
                unsure = false;
                const sg::Anchor a = sg::square_anchor(s, seed, int32_t(sx), int32_t(sy), ground, site);
                if (!unsure) {
                    if (a.reject != sg::Reject::None) continue;
                    f.z = sg::terrain_anchor(s, ground, a.x, a.y).z;
                }
                if (unsure) {
                    f.z = 0;
                    f.flags = KY_INSTANCE_UNCHECKED;
                }
                found.push_back(f);
            }
    }
    // Claimed dungeons (placement vanilla_dungeon) are listed too: a zone whose own site a structure claims has its instance at the
    // zone's centre column (claim.h), as the zone builds it. Only zones whose cell is known are looked at; a claim whose layout
    // fails is not listed (the game built nothing there). The anchor z is the grid's (the terrain height there).
    if (reg.has_claimers()) {
        const int64_t zx0 = sg::floor_div(int64_t(x) - radius, 256), zx1 = sg::floor_div(int64_t(x) + radius, 256);
        const int64_t zy0 = sg::floor_div(int64_t(y) - radius, 256), zy1 = sg::floor_div(int64_t(y) + radius, 256);
        for (int64_t zy = zy0; zy <= zy1; ++zy)
            for (int64_t zx = zx0; zx <= zx1; ++zx) {
                bool cell_unsure = false;
                const sg::DungeonCell cell = structures_cells(w, &cell_unsure)(int32_t(zx), int32_t(zy));
                if (cell_unsure) continue;
                const int ci = reg.claim_site(seed, int32_t(zx), int32_t(zy), cell);
                if (ci < 0 || (only >= 0 && ci != only)) continue;
                const StructureEntry* e = reg.entry(size_t(ci));
                if (!e || !e->owner || !e->owner->active()) continue;
                const int32_t ax = sg::claim_anchor_x(int32_t(zx)), ay = sg::claim_anchor_y(int32_t(zy));
                const int64_t dx = int64_t(ax) - x, dy = int64_t(ay) - y;
                if (dx < -radius || dx > radius || dy < -radius || dy > radius) continue;
                Found f{uint32_t(ci), ax, ay, 0, 0, dx * dx + dy * dy};
                unsure = false;
                bool layout_unsure = false;
                const KyubuSide prev = t_gen_side;
                t_gen_side = g.side();
                const auto l = reg.layout(size_t(ci), seed, ax, ay, ground, &layout_unsure, nullptr);
                t_gen_side = prev;
                if (l && l->failed) continue;
                if (!l || layout_unsure || unsure) {
                    f.flags = KY_INSTANCE_UNCHECKED;
                } else {
                    f.z = sg::terrain_anchor(e->s, ground, ax, ay).z;
                }
                found.push_back(f);
            }
    }
    std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) {
        if (a.d2 != b.d2) return a.d2 < b.d2;
        if (a.structure != b.structure) return a.structure < b.structure;
        return a.x != b.x ? a.x < b.x : a.y < b.y;
    });
    for (uint32_t i = 0; i < found.size() && i < max; ++i) {
        copy_id(out[i].id, reg.entry(found[i].structure)->id);
        out[i].anchor[0] = found[i].x;
        out[i].anchor[1] = found[i].y;
        out[i].anchor[2] = found[i].z;
        out[i].flags = found[i].flags;
    }
    *count = uint32_t(found.size());
    return KY_OK;
}

KyubuResult KYUBU_CALL k_structure_layout(KyubuModHandle self, const char* id, int32_t x, int32_t y, KyubuStructureLayout* out,
                                          KyubuStructurePiece* pieces, uint32_t max, uint32_t* count) {
    GameCall g(self, Prim::structures, "structure_layout");
    if (!g) return g.result();
    if (!out || out->size < sizeof(KyubuStructureLayout)) return g.refuse(KY_E_INVALID_ARG, "out is NULL or short");
    if (!pieces && max) return g.refuse(KY_E_INVALID_ARG, "pieces is NULL with max above 0");
    for (uint32_t i = 0; i < max; ++i)
        if (pieces[i].size < sizeof(KyubuStructurePiece)) return g.refuse(KY_E_INVALID_ARG, "pieces[i].size is short");
    if (!id) return g.refuse(KY_E_INVALID_ARG, "id is NULL");
    StructureRegistry& reg = StructureRegistry::get();
    const int i = reg.find(id);
    if (i < 0) return KY_E_NOT_FOUND;
    const StructureEntry* e = reg.entry(size_t(i));
    cube_World* w = g.world();
    const uint64_t seed = seed_of(w->seed);
    bool unsure = false;
    const sg::GroundFn ground = structures_ground(w, &unsure);
    const sg::SiteFn site = structures_site(w, &unsure);
    if (e->s.def.placement.mode == sg::PlacementMode::Grid) {
        const int64_t side = sg::square_columns(e->s);
        const sg::Anchor a = sg::square_anchor(e->s, seed, int32_t(sg::floor_div(x, side)), int32_t(sg::floor_div(y, side)), ground, site);
        if (a.reject == sg::Reject::Chance || a.x != x || a.y != y) return KY_E_NOT_FOUND;
        if (unsure) return KY_E_UNAVAILABLE;
        if (a.reject != sg::Reject::None) return KY_E_NOT_FOUND;
    } else {
        // a claimed dungeon: the centre column of its zone, where that zone's own site is claimed by this structure (structure_find)
        const int64_t zx = sg::floor_div(x, 256), zy = sg::floor_div(y, 256);
        if (x != sg::claim_anchor_x(int32_t(zx)) || y != sg::claim_anchor_y(int32_t(zy))) return KY_E_NOT_FOUND;
        bool cell_unsure = false;
        const sg::DungeonCell cell = structures_cells(w, &cell_unsure)(int32_t(zx), int32_t(zy));
        if (cell_unsure) return KY_E_UNAVAILABLE;
        if (reg.claim_site(seed, int32_t(zx), int32_t(zy), cell) != i) return KY_E_NOT_FOUND;
        if (unsure) return KY_E_UNAVAILABLE;
    }
    const KyubuSide prev = t_gen_side;
    t_gen_side = g.side();
    const auto l = reg.layout(size_t(i), seed, x, y, ground, &unsure, nullptr);
    t_gen_side = prev;
    if (!l) return KY_E_UNAVAILABLE;
    const uint32_t size = out->size;
    *out = KyubuStructureLayout{};
    out->size = size;
    out->flags = l->failed ? KY_LAYOUT_FAILED : 0u;
    const int32_t mn[3] = {l->bounds.min.x, l->bounds.min.y, l->bounds.min.z};
    const int32_t mx[3] = {l->bounds.max.x, l->bounds.max.y, l->bounds.max.z};
    std::memcpy(out->box_min, mn, sizeof mn);
    std::memcpy(out->box_max, mx, sizeof mx);
    out->piece_count = uint32_t(l->pieces.size());
    out->prop_count = uint32_t(l->props.size());
    out->fill_count = uint32_t(l->fills.size());
    for (uint32_t k = 0; k < l->pieces.size() && k < max; ++k) {
        const sg::PlacedPiece& pp = l->pieces[k];
        KyubuStructurePiece& o = pieces[k];
        std::memset(o.name, 0, sizeof o.name);
        const std::string& n = e->s.pieces[pp.piece].name;
        std::memcpy(o.name, n.data(), std::min(n.size(), sizeof o.name - 1));
        o.pos[0] = pp.pos.x;
        o.pos[1] = pp.pos.y;
        o.pos[2] = pp.pos.z;
        o.rotation = pp.rot;
        const sg::Box bx = sg::placed_box(pp);
        o.box_min[0] = bx.min.x;
        o.box_min[1] = bx.min.y;
        o.box_min[2] = bx.min.z;
        o.box_max[0] = bx.max.x;
        o.box_max[1] = bx.max.y;
        o.box_max[2] = bx.max.z;
    }
    if (count) *count = out->piece_count;
    return KY_OK;
}

}  // namespace

void fill_structures(KyubuApi& a) {
    a.structure_register = k_structure_register;
    a.structure_builder_attempt = k_builder_attempt;
    a.structure_builder_random = k_builder_random;
    a.structure_builder_piece = k_builder_piece;
    a.structure_builder_connector = k_builder_connector;
    a.structure_builder_place = k_builder_place;
    a.structure_builder_attach = k_builder_attach;
    a.structure_builder_cap = k_builder_cap;
    a.structure_builder_fits = k_builder_fits;
    a.structure_builder_open = k_builder_open;
    a.structure_builder_fill = k_builder_fill;
    a.structure_builder_prop = k_builder_prop;
    a.structure_builder_fail = k_builder_fail;
    a.structure_builder_ground = k_builder_ground;
    a.structure_find = k_structure_find;
    a.structure_layout = k_structure_layout;
}

}  // namespace kyubu::game
