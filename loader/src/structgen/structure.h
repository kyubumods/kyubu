// Structure generation, structures.
//
// A structure is `<id>.structure.toml`: the connector kinds, the piece folders, the start piece, the grower's rules, the terrain
// rule, the placement rule, the piece set's marker table and the prop tables. Loading reads the file, loads every piece of the
// folders against the kinds and the marker table, then checks what the file names against the pieces. Every error names the
// file, the key and the reason: "cellar.structure.toml: growth.cap.door2x3: piece 'door_cap' has no connector of kind 'door2x3'".
//
// The file (every key but `kinds`, `pieces` and `start` is optional):
//
//   kinds = ["door2x3", "hatch"]   # the connector kinds; a piece's connector of another kind is refused
//   pieces = ["pieces"]            # folders, relative to this file: each <name>.cub there with its <name>.piece.toml
//   start = "entrance"             # the piece put at the anchor
//   grid = 8                       # 0 (default) none, else a grid the tool snaps connectors to (1 to 256)
//
//   [growth]
//   budget = 12                    # at most this many pieces, the start and caps included (default 16, 1 to 1000)
//   depth = 6                      # at most this many steps from the start (default 8, 1 to 100); caps may go one step beyond
//   branch = 0.5                   # chance that a piece's second and later open connectors grow (default 1); read to millionths
//   tries = 20                     # pieces tried at one connector before it is capped (default 20, 1 to 1000)
//   layout_tries = 8               # whole layouts tried before the layout is marked failed (default 8, 1 to 100)
//   reach = 48                     # every block within this many blocks of the anchor in x and y (default 64, 1 to 4096) ...
//   height = [-32, 16]             # ... and within this z range around the anchor (default [-64, 64])
//   [growth.cap]                   # the piece that closes an open connector, one for every kind; it has that one connector
//   door2x3 = "door_cap"
//   [growth.follow]                # a piece grown from a piece tagged `corridor` must carry one of these tags; the union over
//   corridor = ["room", "stairs"]  # the parent's tags; a parent with no listed tag may be followed by any piece
//   [growth.weights]               # replaces a piece's sidecar weight in this structure
//   room_b = 3
//   [[growth.require]]             # a layout without these is retried; exactly one of `tag` and `piece`
//   tag = "boss"
//   count = 1                      # at least this many (default 1)
//   min_depth = 4                  # at this depth or more (default 0)
//
//   [terrain]
//   rule = "surface"               # "surface" (default), "buried" or "fixed"
//   depth = 12                     # buried: the anchor this many blocks under the ground (1 to 1000)
//   z = 60                         # fixed: the anchor's z
//   clear = 3                      # surface: air this many columns round the start piece, above its floor (0 to 16, default 0;
//                                  # terrain.h); half the start piece's longer side plus this must be at most growth.reach
//
//   [placement]
//   mode = "grid"                  # "grid" (default) or "vanilla_dungeon"; the keys below are grid's
//   spacing = 4                    # squares of this many zones a side, at most one instance each (default 4, 1 to 64)
//   chance = 0.5                   # chance a square holds one (default 1); read to millionths
//   under_water = false            # anchors under water allowed (default false)
//   height = [10, 120]             # optional: the ground height at the anchor in this range
//   slope = 6                      # optional: the ground height under the start piece varies by at most this
//   rise = 4                       # optional, rule surface: the ground round the start piece is at most this above the anchor's
//                                  # ground (placement.h)
//
//   [placement]                    # the other mode: join the dungeon pools of biomes, taking some of the game's own sites (claim.h)
//   mode = "vanilla_dungeon"
//   biomes = ["normal", "snow"]    # needed: snow, normal, desert, jungle, lava, ocean
//   weight = 1                     # optional, 1 to 100: 1 is as common as one of the game's dungeon types
//   level = [1, 20]                # optional: the site's area level in this range (both ends included)
//   title = "@ Cellar"             # optional: the site's name on the world map and in the place banner, instead of the game's
//                                  # ("Castle"...); one '@' is replaced by the game's random name for the site, as in "@ Castle"
//   A vanilla_dungeon structure needs growth.reach at most 383, so that it stays within the dungeon zone and one zone around it.
//
//   [[marker]]                     # the piece set's marker table (the format of piece.h); a piece's own entry wins
//   color = [255, 255, 0]
//   prop = "torch"
//
//   [props.chest]                  # one entry for every prop kind of the pieces' markers
//   becomes = "object"             # "object", "light", "spawn", "model" or "none" (a prop that only marks a place)
//   params = { object = "chest" }  # text parameters for the worldgen API; a marker's own params win
//   [[props.chest.choice]]         # optional: one is picked by weight per prop, its params added
//   weight = 3
//   params = { loot = "coins" }
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "structgen/piece.h"

namespace kyubu::structgen {

using Params = std::vector<std::pair<std::string, std::string>>;

enum class TerrainRule : uint8_t { Surface, Buried, Fixed };
enum class PropBecomes : uint8_t { Object, Light, Spawn, None, Model };

struct Requirement {
    std::string tag;     // exactly one of tag and piece
    std::string piece;
    uint32_t count = 1;
    uint32_t min_depth = 0;
    bool operator==(const Requirement&) const = default;
};

struct Growth {
    uint32_t budget = 16;
    uint32_t depth = 8;
    uint32_t branch_ppm = 1000000;   // millionths
    uint32_t tries = 20;
    uint32_t layout_tries = 8;
    int32_t reach = 64;
    int32_t z_min = -64, z_max = 64;
    std::vector<std::pair<std::string, std::string>> caps;                 // kind, piece; tables come sorted by key
    std::vector<std::pair<std::string, std::vector<std::string>>> follow;  // tag, tags that may follow
    std::vector<std::pair<std::string, uint32_t>> weights;                 // piece, weight
    std::vector<Requirement> require;
    bool operator==(const Growth&) const = default;
};

struct Terrain {
    TerrainRule rule = TerrainRule::Surface;
    int32_t depth = 0;   // buried
    int32_t z = 0;       // fixed
    int32_t clear = 0;   // surface: the clearing round the start piece, in columns
    bool operator==(const Terrain&) const = default;
};

enum class PlacementMode : uint8_t { Grid, VanillaDungeon };

// The game's dungeon styles, cube::RegionCell.style of a kind 3 cell, by number.
inline constexpr int kDungeonStyleCount = 6;
// A dungeon site's biome, by number; a vanilla_dungeon structure names the ones whose pools it joins.
inline constexpr int kBiomeCount = 6;
enum Biome : uint8_t { kBiomeSnow = 0, kBiomeNormal, kBiomeDesert, kBiomeJungle, kBiomeLava, kBiomeOcean };
inline constexpr const char* kBiomeNames[kBiomeCount] = {"snow", "normal", "desert", "jungle", "lava", "ocean"};
inline constexpr uint32_t kMaxPoolWeight = 100;   // placement.weight at most
// The largest growth.reach of a vanilla_dungeon structure: from the zone's centre column (128), 383 columns stay within the zone
// and one zone on each side.
inline constexpr int32_t kClaimMaxReach = 383;
inline constexpr int32_t kClaimMaxArea = 542;   // placement.area at most: the corner of kClaimMaxReach's square, 383 x sqrt(2), rounded up

struct Placement {
    PlacementMode mode = PlacementMode::Grid;
    // grid
    uint32_t spacing = 4;
    uint32_t chance_ppm = 1000000;
    bool under_water = false;
    bool has_height = false;
    int32_t height_min = 0, height_max = 0;
    int32_t slope = -1;   // -1: no limit
    int32_t rise = -1;    // -1: no limit
    // vanilla_dungeon
    uint32_t biomes = 0;   // bit i: kBiomeNames[i]
    uint32_t weight = 1;   // in a biome's pool; 1 is as common as one of the game's dungeon types
    bool has_level = false;
    int32_t level_min = 0, level_max = 0;
    std::string title;   // empty: the game's own label
    int32_t area = 0;    // the horizontal radius from the anchor that holds the whole structure, in blocks; 0: unset (claim_area)
    bool operator==(const Placement&) const = default;
};

struct PropChoice {
    uint32_t weight = 1;
    Params params;
    bool operator==(const PropChoice&) const = default;
};

struct PropTable {
    std::string kind;
    PropBecomes becomes = PropBecomes::None;
    Params params;
    std::vector<PropChoice> choices;
    bool operator==(const PropTable&) const = default;
};

// What the file says, before its pieces are loaded.
struct StructureDef {
    std::string id;     // the file's name without ".structure.toml"
    std::string file;   // as errors name it
    std::vector<std::string> kinds;
    std::vector<std::string> piece_dirs;
    std::string start;
    uint32_t grid = 0;
    Growth growth;
    Terrain terrain;
    Placement placement;
    std::vector<MarkerRule> markers;
    std::vector<PropTable> props;   // sorted by kind
};

// A loaded structure: the file, its pieces, and the names resolved to indices.
struct Structure {
    StructureDef def;
    std::vector<Piece> pieces;          // by folder in the file's order, then by name; a placed piece's `piece` indexes this
    uint32_t start = 0;
    std::vector<uint32_t> cap_of_kind;  // by index of def.kinds
    std::vector<uint32_t> weight;       // by piece: the sidecar's, or growth.weights's

    int find_piece(std::string_view name) const;   // -1 when absent
    int find_kind(std::string_view kind) const;
    const PropTable* prop_table(std::string_view kind) const;
};

const char* terrain_rule_name(TerrainRule r);
const char* prop_becomes_name(PropBecomes b);

// The structure id of a file name, "cellar" for "x/cellar.structure.toml"; empty when the name does not end so.
std::string structure_id_of(std::string_view path);

// Reads the file's text. `file` is how errors name it. False with the reason in `err`.
bool parse_structure(std::string_view file, std::string_view text, StructureDef* out, std::string* err);

// Checks the file against its pieces (loaded with the def's kinds and marker table) and resolves the names: the start, the caps
// (one per kind, each with a connector of its kind), the pieces and tags that growth names, a prop table for every prop kind.
bool link_structure(StructureDef def, std::vector<Piece> pieces, Structure* out, std::string* err);

// Reads `<dir>/<id>.structure.toml`, loads the pieces of its folders and links them.
bool load_structure(const std::string& path, Structure* out, std::string* err);

}  // namespace kyubu::structgen
