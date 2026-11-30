// kyubu-structures, the ground of real terrain: a set of zones, captured from
// the game by the loader's [dev] zone_capture (structgen/zonecap.h) or made up from a terrain stand-in, with the structure built on
// them zone by zone as the loader builds it: the layout stamped into each zone it touches, then the mod's structure.built code run
// on that zone (modhost.h serves it the worldgen calls of this world).
//
// Drawn as shape and colours only: each block in its own colour with the flat face tones of the
// rest of the tool, plants as small markers. Pure: no windows.h, no Direct3D.
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "kyubu_api.h"
#include "scene.h"
#include "structgen/build.h"
#include "structgen/placement.h"
#include "structgen/zonecap.h"

namespace kstructures {

using sg::CapturedBlock;
using sg::ZoneCapture;

// The kind bits of a block's type, and the kinds the tool tells apart.
inline constexpr uint8_t kKindMask = 0x1F, kKindAir = 0, kKindSolid = 1, kKindWater = 2, kKindTree = 7, kKindLeaves = 8;
inline bool solid_kind(const CapturedBlock& b) {
    const uint8_t k = b.type & kKindMask;
    return k != kKindAir && k != kKindWater;
}

struct World {
    int32_t seed = 0;                    // the game's world seed (the capture's); the structures' placement takes it as uint32
    bool made_up = false;                // from a stand-in, not a capture
    std::string source;                  // the folder, or the stand-in's name
    using Key = std::pair<int32_t, int32_t>;
    std::map<Key, ZoneCapture> zones;    // as built on
    std::map<Key, ZoneCapture> raw;      // as loaded

    bool empty() const { return zones.empty(); }
    const ZoneCapture* zone_of(int32_t x, int32_t y) const;
    ZoneCapture* zone_of(int32_t x, int32_t y);
    // The rules of the game's getBlock (capture_block); false outside the zones.
    bool block(int32_t x, int32_t y, int32_t z, CapturedBlock* out) const;
    bool raw_block(int32_t x, int32_t y, int32_t z, CapturedBlock* out) const;
    // worldgen_ground_height's: the highest block that is not air or water.
    bool top(int32_t x, int32_t y, int32_t* z) const;
    // The game's terrain height of the column (cube::World::terrainHeight); false outside or where the capture has none.
    bool terrain(int32_t x, int32_t y, float* h) const;
    // The structures' ground: worldgen_terrain_z, floor(terrain) + 1. `*unsure` set where the column is not held.
    sg::GroundFn ground(bool* unsure) const;
    // The loader's structures_site: a zone with a dungeon, palace, settlement or ruins. `*unsure` set where the zone is not held.
    sg::SiteFn site(bool* unsure) const;
    // The columns held, as one box round all zones.
    sg::Area area() const;
    void reset() { zones = raw; }
};

// Every <seed>_<x>_<y>.kzone of the folder (not the .built ones). False with `err` when there is none, one does not read, or two
// seeds are mixed.
bool load_world(const std::string& dir, World* out, std::string* err);
// The .built.kzone files of the folder (what the game made with its structures), keyed by zone. Empty when there are none.
std::map<World::Key, ZoneCapture> load_built(const std::string& dir, std::string* err);

// A made-up world of the zones covering `area`, from a terrain stand-in: each column grass on earth on rock up to the stand-in's
// height, its terrain height half a block under the grass's top, so the surface rule anchors on the grass as in the game.
World made_up_world(Ground g, const sg::Area& area);

// ---- building

// What the mod's structure.built code is given for one zone: the event's data (world and zone are null). The host runs the mod
// with `w`'s zone (data.zone_x, data.zone_y) as the zone being made.
using BuiltFn = std::function<void(World& w, const KyubuStructureBuiltData& data)>;

struct BuiltZone {
    int32_t zx = 0, zy = 0;
    uint32_t pieces = 0, blocks = 0;     // the structure's own blocks written into the zone
};
struct Instance {
    sg::Anchor anchor;                   // the square's draw
    int32_t z = 0;                       // the anchor's z (the start piece's)
    sg::Layout layout;
    uint32_t attempts = 0;
    std::vector<BuiltZone> zones;        // the held zones it was built in
    uint32_t missing = 0;                // zones it reaches that are not held
};

// The instances of `s` whose area reaches a held zone, by the placement rules of the world's seed. A made-up world has one, at
// column (0, 0). Instances whose anchor column is not held are left out.
// `skipped` (may be null) gets a line for each anchor left out that way.
std::vector<sg::Anchor> find_instances(const World& w, const sg::Structure& s, std::vector<std::string>* skipped = nullptr);
// Builds each instance as the loader does, zone by zone (structures_build_zone): the layout (the mod's generator when `gen` is
// given), stamped into every held zone it touches with worldgen_write_block's rules, then `built` for that zone. `new_layout`
// runs before each instance's layout (the host numbers the generator's attempts from 0 there, as the loader). `full_id` is the
// event's id, the loader's "<mod id>:<id>" (empty: s.def.id); the layout and the placement take s.def.id, as the loader's.
std::vector<Instance> build_on_world(World& w, const sg::Structure& s, const std::vector<sg::Anchor>& anchors, const sg::Generator* gen,
                                     const BuiltFn& built, const std::function<void()>& new_layout = {}, const std::string& full_id = {});

// ---- plants

enum class PlantState : uint8_t { Ok, Floating, Buried };
const char* plant_state_name(PlantState s);
// A plant stands on the block under its foot (its position's block): floating when that block is air, buried when the foot's
// block is solid ground. One in a tree's trunk or leaves, or over water, is where the game puts such plants: ok. `raw`: on the
// world as loaded.
PlantState plant_state(const World& w, const sg::CapturedPlant& p, bool raw = false);

// ---- drawing

// Where the drawing's blocks count from: the corner of the held zones. Meshes, cameras, view boxes and the walker work in blocks
// from it, since a float holds a captured world's coordinates (about 8.4 million) only to the whole block, which made the view
// shake and warp up close.
struct DrawOrigin {
    int32_t x = 0, y = 0;
};
DrawOrigin draw_origin(const World& w);

struct WorldView {
    sg::Area area;                       // the columns drawn (clipped to the held zones)
    int32_t slice_z = INT32_MAX;         // blocks above are not drawn
    bool shaped = true;                  // the world as built on, else as loaded
    bool mark_changed = false;           // blocks the building changed are tinted magenta
    bool plants = true;
};
// The blocks' exposed faces in their colours (water a flat blue), with face_shade's tones; a column next to one that is not held
// shows no wall. Both meshes are in blocks from draw_origin.
Mesh mesh_world(const World& w, const WorldView& v);
// The plants of the area as small boxes in their colour, red when floating or buried.
Mesh mesh_plants(const World& w, const WorldView& v);

struct WorldCounts {
    uint32_t changed = 0;                // blocks that differ from the raw world in the area
    uint32_t plants = 0, floating = 0, buried = 0;
    uint32_t made_bad = 0;               // plants fine on the raw world and floating or buried on the shaped one
};
WorldCounts count_world(const World& w, const sg::Area& area);

// A 64-bit digest of the shaped zones (every column's base and blocks), in zone order: two builds agree when they print the same.
uint64_t world_digest(const World& w);

// The blocks of `a` that differ from `b` in the zones both hold (only those of `only` when it is given); at most `max_listed`
// are listed in `lines` ("x y z: a vs b"), shape differences first. `colour_only` (may be null) gets how many of them differ in
// colour alone (the same type): the rock the game puts under a column it grows downward is tinted by a noise the capture does
// not hold, so the preview's is grey.
uint64_t compare_zones(const std::map<World::Key, ZoneCapture>& a, const std::map<World::Key, ZoneCapture>& b,
                       std::vector<std::string>* lines, size_t max_listed, uint64_t* colour_only = nullptr,
                       const std::vector<World::Key>* only = nullptr);

}  // namespace kstructures
