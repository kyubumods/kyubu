// Structures in the world (docs/structures.md).
//
// The registry holds every mod's structures: the `<id>.structure.toml` files directly in the `structures/` folder of a mod's assets,
// loaded at boot with their pieces (loader/src/structgen), named "<mod id>:<id>" and kept sorted by that name, so every exe walks
// them in one order. A mod may lay one of its own structures with a custom generator (structure_register).
//
// When a zone is generated, before worldgen.zone, the loader finds the grid instances whose area overlaps the zone (placement.h),
// takes each one's layout from the cache or lays it (terrain.h's generate, on the game's terrain height), and stamps the part in
// the zone (stamp.h): blocks through the game's setBlock, props through the worldgen calls in the owning mod's name, then raises
// structure.built for the instance. Instances are stamped in registry order, then in the order instances_in_zone gives.
//
// The terrain height and the sites of zones come from the loaded regions. An anchor whose answer needs a region that is not
// loaded yet is skipped in that zone, and its layout is not cached (generateZone makes the regions around a zone first, so this is
// rare); it is logged. A layout a custom generator lays beyond growth.reach is refused (layout_within_extent): a zone it reaches
// into could not find it.
//
// Placement mode vanilla_dungeon. claim.h decides which of the game's ordinary dungeon sites a structure takes, from
// the world seed, the zone and its region cell. The game's generateDungeon is detoured (large 0 only, so never the palace): for a
// claimed site whose layout is valid it returns without building the game's dungeon; a site whose layout fails, or whose ground
// needs a region that is not loaded, keeps the game's dungeon. Then at the zone site the claimed instance is stamped as a grid one,
// anchored at the zone's centre column, its spawns taking the cell's level and +N and the dungeon flag 0x1000; the zones around
// it stamp their part from the cells of their neighbours. The region's cells and the world map are not changed, so without the
// mod the game's dungeon is built again. The detour is installed after the boot scan, only when a vanilla_dungeon structure loaded.
#pragma once
#include "common.h"

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "structgen/build.h"
#include "structgen/cache.h"
#include "structgen/claim.h"
#include "structgen/placement.h"
#include "structgen/structure.h"

struct cube_World;
struct cube_Zone;
struct cube_Region;
struct cube_MissionData;
struct std_map;
struct std_wstring;

namespace kyubu {
struct Mod;
}

namespace kyubu::game {

struct StructureEntry {
    Mod* owner = nullptr;
    std::string mod;    // the owning mod's id
    std::string id;     // "<mod>:<structure id>"
    structgen::Structure s;   // s.def.id is the file's own id: the seeds are those of kyubu-structures
};

// One instance a zone builds: the structure's index in the registry and its anchor.
struct ZoneInstance {
    uint32_t structure = 0;
    structgen::Anchor anchor;
    bool operator==(const ZoneInstance&) const = default;
};

// One claimed instance a zone builds (vanilla_dungeon): the structure's index in the registry and the claim.
struct ZoneClaim {
    uint32_t structure = 0;
    structgen::Claim claim;
    bool operator==(const ZoneClaim&) const = default;
};

// How a layout was had.
struct LayoutInfo {
    bool cached = false;      // from the cache
    bool unsure = false;      // the ground needed a region that is not loaded: no layout, nothing cached
    bool beyond = false;      // a custom generator laid it beyond growth.reach: marked failed
    uint32_t attempts = 0;
    double ms = 0;            // the time to lay it (0 when cached)
};

class StructureRegistry {
public:
    static StructureRegistry& get();

    // Adds a loaded structure of mod `owner`. False, with the reason, when the name is taken or too long.
    bool add(Mod* owner, structgen::Structure s, std::string* err);
    void clear();   // tests, and before a boot scan
    size_t size() const;
    // Stable while no structure is added: entries are added at boot only.
    const StructureEntry* entry(size_t i) const;
    int find(std::string_view id) const;   // -1 when absent

    // The custom generator of structure `i` (empty: the grower). Drops the cached layouts.
    void set_generator(size_t i, structgen::Generator gen);
    bool has_generator(size_t i) const;

    // The grid instances whose area overlaps zone (zx, zy), in registry order, then by square. `unsure` is set by `ground` and
    // `site` when an answer needed a region that is not loaded; an anchor decided so is left out and counted in `*skipped`.
    // Whether an instance of a structure named in `ids` (registry ids "<mod>:<id>"; empty: any) may reach zone (zx, zy) or within
    // `margin` columns of it, from the squares' chance and anchor column only (no ground: a later rejection still counts). The
    // zone_capture filter (zone_capture.cpp).
    bool may_touch(const std::vector<std::string>& ids, uint64_t world_seed, int32_t zx, int32_t zy, int32_t margin) const;
    std::vector<ZoneInstance> zone_instances(uint64_t world_seed, int32_t zx, int32_t zy, const structgen::GroundFn& ground,
                                             const structgen::SiteFn& site, bool* unsure, uint32_t* skipped) const;

    // Whether a vanilla_dungeon structure is registered.
    bool has_claimers() const;
    // The registry index of the structure that claims the dungeon site of zone (zx, zy) with that cell (claim.h's claim_site), or
    // -1 when the game keeps it.
    int claim_site(uint64_t world_seed, int32_t zx, int32_t zy, const structgen::DungeonCell& cell) const;
    // The claimed instances whose area overlaps zone (zx, zy), from the cells of the zone and its eight neighbours. `unsure` is set
    // by `cells` when a neighbour's region is not loaded.
    std::vector<ZoneClaim> zone_claims(uint64_t world_seed, int32_t zx, int32_t zy, const structgen::CellFn& cells) const;

    // The layout of structure `i`'s instance at column (x, y): from the cache, else laid (with its custom generator when it has one)
    // and kept. Null when `unsure` was set while laying it. `log` (may be null) gets the grower's lines when it is laid.
    std::shared_ptr<const structgen::Layout> layout(size_t i, uint64_t world_seed, int32_t x, int32_t y,
                                                    const structgen::GroundFn& ground, bool* unsure, LayoutInfo* info,
                                                    structgen::GrowLog* log = nullptr);

    size_t cached() const;

private:
    mutable std::mutex mu_;
    std::vector<std::unique_ptr<StructureEntry>> entries_;
    std::vector<structgen::Generator> gens_;   // by entry
    structgen::LayoutCache cache_{32};
};

// Boot: loads the structures of every active mod into the registry (after the mods' packages are open, before their code runs).
// The boot calls begin, then scan_mod for each mod as ModManager::load_native opens its package (before its entry points, so
// its init and its scripts can register a generator), then end (the totals in the log); structures_scan does all three.
void structures_scan();
void structures_scan_begin();
void structures_scan_mod(Mod* m);
void structures_scan_end();
// Inside worldgen_raise, before worldgen.zone: stamps the instances overlapping the event's zone and raises structure.built.
void structures_build_zone();

// The ground and the sites the loader places structures on, for World `w`: the terrain height of a loaded region's column, and
// whether a loaded region's zone holds a game site (a dungeon or palace cell, a settlement or ruins record). Each sets `*unsure`
// when the region is not loaded (and answers 0 / false).
structgen::GroundFn structures_ground(cube_World* w, bool* unsure);
structgen::SiteFn structures_site(const cube_World* w, bool* unsure);
// The region cell of a zone of World `w` (kind 0 and `*unsure` set when its region is not loaded).
structgen::CellFn structures_cells(const cube_World* w, bool* unsure);

// Whether a mod structure takes the game's dungeon site of zone (zx, zy) of World `w`: its entry when one claims it and its layout
// at the zone's centre is valid (laid now when not cached), else null (the game keeps the site). On the zone thread.
const StructureEntry* structures_claimed(cube_World* w, int32_t zx, int32_t zy);
// The generateDungeon detour (installed by structures_scan_end when a vanilla_dungeon structure loaded and worldgen is available).
void install_claim_hook();
void remove_claim_hook();
// Tests: the detour's decision for a generateDungeon call (true: skip the game's dungeon), without the game's function.
bool claim_skips_for_test(cube_World* w, cube_Zone* zone, int32_t x, int32_t y, bool large);

// Site areas (placement.area, both exes). The game keeps a dungeon's area, where its quest starts and its tag shows, as a round
// record of kind 14 centred on the dungeon zone. In region (region_x, region_y) of World `w`, widens the record of each site a
// vanilla_dungeon structure claims to structgen::claim_area_radius; returns how many it widened. Called after region_generate.
int structures_widen_areas(cube_World* w, int32_t region_x, int32_t region_y);
// The region_generate detour (installed by structures_scan_end when a vanilla_dungeon structure loaded).
void install_area_hook();
void remove_area_hook();

// Site titles (placement.title, Cube.exe only). The game names a dungeon by its area's record (kind 14, centred on the dungeon
// zone, with the cell's style and level). The dungeon zone of such a record (false for another kind or a centre out of the world).
bool structures_record_zone(const struct cube_MissionData* record, int32_t* zx, int32_t* zy);
// The structure that claims the dungeon site of that record and has a title, else null. From the record alone (no region read, no
// layout): the world map names records of regions that are not loaded, from its own copies.
const StructureEntry* structures_titled(struct cube_World* w, const struct cube_MissionData* record);
// A title's text with its '@' (at most one) replaced by `name`, the game's random name for the site.
std::wstring structures_title_text(const std::string& title, const std::wstring& name);
// The cube::Speech::regionName detour (installed by structures_scan_end on Cube.exe when a vanilla_dungeon structure has a title).
void install_title_hook();
// A sentence's variables (cube::SpeechContext.variables, a std::map<std::wstring, std::wstring>): the values, in key order, of
// the keys that start with `prefix` ('@scenery_') and whose text holds `random`, the game's random name of the site: the forms
// cube::World::addScenery filled from a name with an '@'. Empty, with *bad set, when the walk meets a node that is not a tree's.
constexpr uint32_t kTreeElementOffset = 0x10;   // a std::tree_node's element (the key, then the value)
constexpr uint32_t kSceneryWalkMax = 4096;      // nodes; a sentence has a few dozen variables
std::vector<::std_wstring*> structures_scenery_forms(const ::std_map* vars, const std::wstring& prefix, const std::wstring& random,
                                                  bool* bad);
// The cube::World::addScenery detour (the same condition as install_title_hook): a claimed site's title in sentences.
void install_scenery_hook();

void fill_structures(KyubuApi& a);

}  // namespace kyubu::game
