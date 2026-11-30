// Zone captures: the dev option [dev] zone_capture writes each generated zone, as the
// game made it, to a capture file that kyubu-structures takes as its ground.
//
// It runs inside worldgen_raise, on the zone thread, before the mods' structures are built: the only point that sees the zone after
// the game's own generators (terrain, dungeons, houses, plants) and before any mod changed it. The zone is not yet in its region
// slot, so only this thread sees it. Filter: [dev] zone_capture_structures names the structures whose zones are wanted (with a
// zone's margin round them, so the ground round a structure comes too); an empty list takes every zone. A file already written is
// not written again: a zone generates the same every time it loads. The second call, after the structures and their structure.built
// handlers, writes <seed>_<x>_<y>.built.kzone: what the mods made of the zone, for kyubu-structures' --compare.
#include <chrono>
#include <cmath>
#include <limits>
#include <mutex>
#include <string>

#include "common.h"
#include "cubeworld/types.h"
#include "loader.h"
#include "log.h"
#include "structgen/zonecap.h"
#include "structures.h"
#include "worldgen.h"

namespace kyubu::game {

namespace sg = kyubu::structgen;

namespace {

constexpr int32_t kSide = sg::kCaptureSide;
constexpr uint32_t kMaxPlants = 1u << 20;   // a guard against a corrupt list

std::string capture_dir() {
    const std::string& d = L().config.zone_capture;
    const bool absolute = d.size() >= 2 && (d[1] == ':' || (d[0] == '\\' && d[1] == '\\') || (d[0] == '/' && d[1] == '/'));
    return absolute ? d : join_path(L().kyubu_dir, d);
}

void read_columns(const cube_Zone* z, sg::ZoneCapture& c) {
    c.columns.assign(sg::kCaptureColumns, {});
    for (int32_t i = 0; i < sg::kCaptureColumns; ++i) {
        const cube_Field& f = z->fields[i];
        sg::CapturedColumn& col = c.columns[i];
        col.base_z = f.base_z;
        if (!f.blocks || f.size <= 0) continue;
        col.blocks.resize(size_t(f.size));
        for (int32_t k = 0; k < f.size; ++k) {
            const cube_Block& b = f.blocks[k];
            col.blocks[k] = {b.color[0], b.color[1], b.color[2], b.type};
        }
    }
}

// The zone's std::list<cube::Plant> (cube::Zone + 4): a sentinel head, nodes of next, prev and the 0x40-byte plant.
void read_plants(const cube_Zone* z, sg::ZoneCapture& c) {
    const std_list_node* head = z->plants.head;
    if (!head) return;
    uint32_t n = 0;
    for (const std_list_node* node = head->next; node && node != head && n < z->plants.size && n < kMaxPlants; node = node->next, ++n) {
        const auto* p = reinterpret_cast<const cube_Plant*>(reinterpret_cast<const uint8_t*>(node) + sizeof(std_list_node));
        sg::CapturedPlant pl;
        pl.type = p->type;
        pl.pos[0] = p->pos.x;
        pl.pos[1] = p->pos.y;
        pl.pos[2] = p->pos.z;
        pl.scale = p->scale;
        pl.rotation = p->rotation;
        pl.color[0] = p->color.x;
        pl.color[1] = p->color.y;
        pl.color[2] = p->color.z;
        pl.flags = p->flags;
        c.plants.push_back(pl);
    }
}

// False, with `why`, when the game's terrainHeight is not there (the capture is then not written).
bool read_terrain(const WorldgenZone* zn, sg::ZoneCapture& c, std::string* why) {
    c.terrain.assign(sg::kCaptureColumns, std::numeric_limits<float>::quiet_NaN());
    const int32_t x0 = zn->zone_x * kSide, y0 = zn->zone_y * kSide;
    for (int32_t ly = 0; ly < kSide; ++ly)
        for (int32_t lx = 0; lx < kSide; ++lx) {
            float h;
            const KyubuResult r = worldgen_terrain_height(zn->world, x0 + lx, y0 + ly, &h, why);
            if (r == KY_E_UNAVAILABLE) return false;
            if (r == KY_OK) c.terrain[size_t(ly * kSide + lx)] = h;
        }
    return true;
}

}  // namespace

void zone_capture_zone(bool built) {
    const Config& cfg = L().config;
    if (cfg.zone_capture.empty()) return;
    const WorldgenZone* zn = worldgen_zone();
    if (!zn || !zn->zone || !zn->zone->fields) return;
    static std::once_flag on_logged;
    const std::string dir = capture_dir();
    std::call_once(on_logged, [&] {
        std::string ids;
        for (const std::string& id : cfg.zone_capture_structures) ids += (ids.empty() ? "" : ", ") + id;
        KWARN("zone_capture: on (dev), writing to %s, zones of: %s", dir.c_str(), ids.empty() ? "every zone" : ids.c_str());
    });
    const uint64_t seed = uint64_t(uint32_t(zn->seed));
    if (!cfg.zone_capture_structures.empty() &&
        !StructureRegistry::get().may_touch(cfg.zone_capture_structures, seed, zn->zone_x, zn->zone_y, kSide))
        return;
    std::string name = sg::capture_file_name(zn->seed, zn->zone_x, zn->zone_y);
    if (built) name.insert(name.size() - 6, ".built");   // <seed>_<x>_<y>.built.kzone: after the structures
    const std::string path = join_path(dir, name);
    if (file_exists(path)) return;

    const auto t0 = std::chrono::steady_clock::now();
    sg::ZoneCapture c;
    c.seed = zn->seed;
    c.zone_x = zn->zone_x;
    c.zone_y = zn->zone_y;
    c.side = uint8_t(zn->side);
    KyubuWorldgenSite site = {};
    site.size = sizeof site;
    if (worldgen_zone_site(zn->world, zn->zone_x, zn->zone_y, &site)) {
        c.site.flags = site.flags;
        c.site.cell_kind = site.cell_kind;
        c.site.cell_style = site.cell_style;
        c.site.record_kind = site.record_kind;
        c.site.cell_power = site.cell_power;
        c.site.cell_level = site.cell_level;
    }
    read_columns(zn->zone, c);
    read_plants(zn->zone, c);
    std::string why;
    if (!read_terrain(zn, c, &why)) {
        static std::once_flag off_logged;
        std::call_once(off_logged, [&] { KERROR("zone_capture: no capture: %s", why.c_str()); });
        return;
    }
    const std::vector<uint8_t> bytes = sg::capture_encode(c);
    if (bytes.empty() || !write_file(path, bytes.data(), bytes.size())) {
        KERROR("zone_capture: could not write %s", path.c_str());
        return;
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    KINFO("zone_capture: wrote %s (%u plants, %zu KB, %.0f ms)", path.c_str(), uint32_t(c.plants.size()), bytes.size() / 1024, ms);
}

}  // namespace kyubu::game
