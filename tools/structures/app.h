// kyubu-structures' window: Win32, Direct3D 9 and Dear ImGui, as kyubu-voxedit's (tools/voxedit/app.cpp).
#pragma once
#include <cstdint>
#include <string>

#include "preview.h"
#include "scene.h"

namespace kstructures {

struct AppOptions {
    std::string path;         // a .structure.toml to open, or empty
    std::string models_dir;   // props drawn as the models of this folder; empty: stand-in boxes
    uint64_t seed = 1;
    Ground ground = Ground::Flat;
    bool has_terrain = false;   // open on real terrain (--terrain)
    TerrainSource terrain;
};

// Opens the window and runs until it is closed. 0 after a normal close, 1 when the window or the device cannot be made.
int run_app(const AppOptions& options);

}  // namespace kstructures
