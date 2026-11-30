// Zone captures: one generated zone as the game made it, before any mod structure,
// written by the loader's dev option zone_capture and read by kyubu-structures as its ground.
//
// A capture is game-derived data: it never enters the repository (tools/check_public_files.py refuses *.kzone).
//
// The file, little-endian: the header (magic "KZON", version, seed, zone x and y, side, the site record, the payload's raw and
// compressed sizes), then the zlib-compressed payload: the 65,536 columns in the zone's order (local y * 256 + local x), each its
// base z, its block count and its blocks (r, g, b, type); the game's terrain height of each column (a float, NaN where unknown);
// the plants. Pure: nothing here reads the game.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace kyubu::structgen {

inline constexpr uint32_t kCaptureVersion = 1;
inline constexpr int32_t kCaptureSide = 256;                       // columns per axis
inline constexpr int32_t kCaptureColumns = kCaptureSide * kCaptureSide;

struct CapturedBlock {
    uint8_t r = 0, g = 0, b = 0, type = 0;
    bool operator==(const CapturedBlock&) const = default;
};

struct CapturedColumn {
    int32_t base_z = 0;                    // the z of blocks[0]; below it the game answers solid rock
    std::vector<CapturedBlock> blocks;     // base_z up; above them air (water at z 0 and below)
    bool operator==(const CapturedColumn&) const = default;
};

// A cube::Plant (mapping/types/world.toml): a model drawn without collision (grass, flowers, torches, signs).
struct CapturedPlant {
    int32_t type = 0;                      // the model
    int64_t pos[3] = {0, 0, 0};            // world units, 65,536 a block
    float scale = 0, rotation = 0;
    float color[3] = {0, 0, 0};
    uint32_t flags = 0;
    bool operator==(const CapturedPlant&) const = default;
};

// KyubuWorldgenSite without its size and structure name.
struct CapturedSite {
    uint32_t flags = 0;
    uint8_t cell_kind = 0, cell_style = 0, record_kind = 0, cell_power = 0;
    int32_t cell_level = 0;
    bool operator==(const CapturedSite&) const = default;
};

struct ZoneCapture {
    int32_t seed = 0;
    int32_t zone_x = 0, zone_y = 0;
    uint8_t side = 0;                      // KyubuSide of the World it came from
    CapturedSite site;
    std::vector<CapturedColumn> columns;   // kCaptureColumns, local y * 256 + local x
    std::vector<float> terrain;            // kCaptureColumns: the game's terrain height (cube::World::terrainHeight)
    std::vector<CapturedPlant> plants;
    bool operator==(const ZoneCapture&) const;
};

// The file's bytes. Empty when the capture is malformed (columns or terrain not kCaptureColumns long).
std::vector<uint8_t> capture_encode(const ZoneCapture& c);
// Reads a file's bytes; false with `err` set for a short, foreign, newer or corrupt file.
bool capture_decode(const uint8_t* data, size_t len, ZoneCapture* out, std::string* err);
// "<seed>_<zone x>_<zone y>.kzone"
std::string capture_file_name(int32_t seed, int32_t zone_x, int32_t zone_y);

// The block at world x, y, z with world_block's rules (loader terrain.cpp zone_block): solid grey 200 under the column, the
// column's block, else air (white water at z 0 and below, also for an empty non-interior block there). False outside the zone.
bool capture_block(const ZoneCapture& c, int32_t x, int32_t y, int32_t z, CapturedBlock* out);
// The z of the column's highest block that is not air or water, or base_z - 1 when it has none (worldgen_ground_height's rule).
bool capture_top(const ZoneCapture& c, int32_t x, int32_t y, int32_t* z);

// Writes a block as the game's cube::World::setBlock does while a zone is made (the loader's worldgen_write_block): air above the
// column is not stored; an empty non-interior block at z 0 or below becomes water; the column grows up to hold the block, or down,
// with the cells between the block and the old bottom filled with rock (grey here: the game tints it by a noise the capture does
// not hold); a cell flagged under water takes only a block that is not air, and keeps the flag. False outside the zone.
bool capture_set(ZoneCapture& c, int32_t x, int32_t y, int32_t z, CapturedBlock b);

}  // namespace kyubu::structgen
