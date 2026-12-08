// kyubu-structures, a structure built on real terrain: the world (a capture folder or a made-up
// ground), the mod hosted (modhost.h) and the instances built on the world (capworld.h), shared by the window and --shot/--report.
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "capworld.h"
#include "modhost.h"

namespace kstructures {

struct TerrainSource {
    std::string folder;              // a folder of .kzone captures; empty: the made-up ground below
    Ground ground = Ground::Flat;
    bool use_mod = true;             // run the mod's generator and structure.built handler (from `mod_dll`, or the one beside the file)
    std::string mod_dll;
    bool forced = false;             // one instance at the column below, whatever the placement would say
    int32_t anchor_x = 0, anchor_y = 0;
};

struct TerrainRun {
    TerrainSource source;
    World world;
    std::unique_ptr<ModHost> host;   // kept between runs: a mod's DLL is loaded once
    std::string host_error;          // why the mod is not running, when it is not
    std::vector<Instance> instances;
    std::vector<std::string> skipped;   // instances not built: their anchor's ground is not captured
    sg::Area view;                   // what is drawn: the first laid instance's view (instance_view), else the whole world
    double ms = 0;                   // the last build
};

// Loads the world and the mod (once) and builds every instance on a fresh copy of the world. False with `err` when the world cannot
// be had; a mod that does not run is not an error (host_error; the structure is then laid by the grower and nothing is reshaped).
bool run_terrain(const sg::Structure& s, const std::string& structure_path, TerrainRun* run, std::string* err);

// What is drawn of one instance: its layout's columns and 48 round them.
sg::Area instance_view(const Instance& in);

// The report: the world, the mod, each instance with its zones and the counts in its view, the refused calls. One line each.
std::vector<std::string> terrain_report(const TerrainRun& run, const sg::Structure& s);

// ---- the walk camera: a player's eye, standing on the ground

constexpr float kEyeHeight = 2.6f;   // blocks over the feet (the player is about 2.8 high)
// The feet's z at column (x, y) for a walker whose feet were at `feet`: the floor under them, stepping up at most 1.5 blocks and
// needing 3 blocks of room over the floor (so it walks into a tunnel, not up onto the hill over it); `feet` when there is none
// within 64 blocks down. NaN `feet`: the highest ground of the column.
float walk_floor(const World& w, float x, float y, float feet);   // x, y in blocks from draw_origin
// A camera at `eye` looking along yaw (0: towards -y, 90: towards -x, the orbit camera's angles) and pitch (positive: down).
kanimator::Camera walk_camera(Vec3 eye, float yaw_deg, float pitch_deg);
// The box of what the view area draws (its columns, from the lowest to the highest top in it), for framing.
sg::Box view_box(const World& w, const sg::Area& a);   // in blocks from draw_origin

}  // namespace kstructures
