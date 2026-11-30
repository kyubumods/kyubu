// structure_check_proto: checks that a mod structure stands in the world as its layout says.
// `structure_check_proto:compare [<mod id>:<id>]` (default structure_demo:cellar) arms the check; from the next frames on, the nearest
// checked instance within kSearch blocks of the player (structure_find) is taken, its placed pieces read (structure_layout), and the
// blocks those pieces stamp worked out again with the loader's own structgen sources from the structure's files in the owning mod's
// folder (game_dir\mods\<mod id>\assets\structures\<id>.structure.toml). Each block is then read back with world_block. Until every
// one is in a loaded zone the check waits (one line a change). The verdict line is "structure_check: MATCH" or
// "structure_check: MISMATCH". The fills are not checked (the API lists only their number), except the clearing (terrain.clear): its cells outside
// the pieces must be air.
// Client side (the console), the client's World; a folder mod only (a zipped owner is reported).
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "kyubu.hpp"
#include "structgen/stamp.h"
#include "structgen/structure.h"

namespace sg = kyubu::structgen;

namespace {

constexpr double kUnitsPerBlock = 65536.0;
constexpr int32_t kSearch = 512;     // blocks round the player
constexpr uint32_t kMaxPieces = 256;
constexpr int kEvery = 15;           // frames between two tries while waiting

kyubu::Mod* g_mod = nullptr;
std::string g_id;                    // armed when not empty
int g_frame = 0;
std::string g_last;                  // the last waiting line, logged once

void say(KyubuPrintFn print, void* ctx, const char* text) {
    print(ctx, text);
    g_mod->info("%s", text);
}

void wait_line(const std::string& s) {
    if (s == g_last) return;
    g_last = s;
    g_mod->info("structure_check: waiting: %s", s.c_str());
}

void done() {
    g_id.clear();
    g_last.clear();
}

// One try; returns once the check has a verdict or must wait.
void attempt() {
    KyubuCreature player = 0;
    KyubuCreatureInfo info;
    if (g_mod->creature_player(player) != KY_OK || g_mod->creature_get(player, info) != KY_OK) return wait_line("no player");
    const int32_t px = int32_t(info.pos[0] / kUnitsPerBlock), py = int32_t(info.pos[1] / kUnitsPerBlock);

    KyubuStructureInstance found[16];
    for (auto& f : found) f.size = sizeof f;
    uint32_t count = 0;
    KyubuResult r = g_mod->structure_find(g_id.c_str(), px, py, kSearch, found, 16, &count);
    if (r == KY_E_NOT_FOUND) {
        g_mod->error("structure_check: error: unknown structure %s", g_id.c_str());
        return done();
    }
    if (r != KY_OK) return wait_line("structure_find result " + std::to_string(int(r)));
    const KyubuStructureInstance* inst = nullptr;
    for (uint32_t i = 0; i < count && i < 16 && !inst; ++i)
        if (!(found[i].flags & KY_INSTANCE_UNCHECKED)) inst = &found[i];
    if (!inst) return wait_line("no checked instance within " + std::to_string(kSearch) + " blocks (" + std::to_string(count) + " unchecked)");

    KyubuStructureLayout lay{};
    lay.size = sizeof lay;
    std::vector<KyubuStructurePiece> pieces(kMaxPieces);
    for (auto& p : pieces) p.size = sizeof p;
    uint32_t pc = 0;
    r = g_mod->structure_layout(inst->id, inst->anchor[0], inst->anchor[1], &lay, pieces.data(), kMaxPieces, &pc);
    if (r == KY_E_UNAVAILABLE) return wait_line("structure_layout: the anchor's region is not loaded");
    if (r != KY_OK) {
        g_mod->error("structure_check: error: structure_layout result %d for %s at %d %d", int(r), inst->id, inst->anchor[0], inst->anchor[1]);
        return done();
    }
    if (lay.flags & KY_LAYOUT_FAILED) {
        g_mod->error("structure_check: error: the layout at %d %d failed (nothing is built there)", inst->anchor[0], inst->anchor[1]);
        return done();
    }
    if (pc > kMaxPieces) {
        g_mod->error("structure_check: error: %u pieces, more than %u", pc, kMaxPieces);
        return done();
    }

    // The structure's files, from the owner's folder.
    const std::string id = inst->id;
    const size_t colon = id.find(':');
    char dir[260] = {};
    if (colon == std::string::npos || g_mod->api()->game_dir(dir, sizeof dir) != KY_OK) {
        g_mod->error("structure_check: error: cannot name the files of %s", id.c_str());
        return done();
    }
    const std::string file = std::string(dir) + "\\mods\\" + id.substr(0, colon) + "\\assets\\structures\\" + id.substr(colon + 1) + ".structure.toml";
    sg::Structure s;
    std::string err;
    if (!sg::load_structure(file, &s, &err)) {
        g_mod->error("structure_check: error: %s (a zipped mod is not read)", err.c_str());
        return done();
    }

    // The pieces as placed, checked against the boxes the API gives.
    sg::Layout l;
    for (uint32_t i = 0; i < pc; ++i) {
        const KyubuStructurePiece& p = pieces[i];
        const int k = s.find_piece(p.name);
        if (k < 0) {
            g_mod->error("structure_check: error: piece %s of the layout is not in %s", p.name, file.c_str());
            return done();
        }
        sg::PlacedPiece pp;
        pp.piece = uint32_t(k);
        pp.pos = {p.pos[0], p.pos[1], p.pos[2]};
        pp.rot = uint8_t(p.rotation & 3);
        pp.size = s.pieces[size_t(k)].size;
        const sg::Box b = sg::placed_box(pp);
        if (b.min.x != p.box_min[0] || b.min.y != p.box_min[1] || b.min.z != p.box_min[2] || b.max.x != p.box_max[0] || b.max.y != p.box_max[1] ||
            b.max.z != p.box_max[2]) {
            g_mod->error("structure_check: error: piece %u (%s) box differs from the API's", i, p.name);
            return done();
        }
        l.pieces.push_back(pp);
    }
    struct Want {
        int32_t x, y, z;
        sg::Block b;
    };
    std::vector<Want> want;
    const sg::Area all{lay.box_min[0], lay.box_min[1], lay.box_max[0], lay.box_max[1]};
    sg::stamp_area(s, l, all, [&](int32_t x, int32_t y, int32_t z, sg::Block b) { want.push_back({x, y, z, b}); }, nullptr);

    // Read them back.
    uint32_t unknown = 0, match = 0, bad = 0, shown = 0;
    std::vector<KyubuBlock> got(want.size());
    for (size_t i = 0; i < want.size(); ++i) {
        const KyubuResult br = g_mod->world_block(want[i].x, want[i].y, want[i].z, &got[i]);
        if (br == KY_E_NOT_FOUND) ++unknown;
        else if (br != KY_OK) {
            g_mod->error("structure_check: error: world_block result %d", int(br));
            return done();
        }
    }
    if (unknown) return wait_line(std::to_string(unknown) + " of " + std::to_string(want.size()) + " blocks in zones not loaded");
    for (size_t i = 0; i < want.size(); ++i) {
        const Want& w = want[i];
        const KyubuBlock& g = got[i];
        const bool ok = (g.type & KY_BLOCK_KIND_MASK) == w.b.type && g.color[0] == w.b.r && g.color[1] == w.b.g && g.color[2] == w.b.b;
        if (ok) {
            ++match;
            continue;
        }
        ++bad;
        if (shown++ < 8)
            g_mod->warn("structure_check: block %d %d %d: want %u,%u,%u type %u, world %u,%u,%u type 0x%02X", w.x, w.y, w.z, w.b.r, w.b.g, w.b.b, w.b.type,
                        g.color[0], g.color[1], g.color[2], g.type);
    }
    // Cells of the pieces' boxes that no piece voxel writes: the carve made them air; counted, not judged (the game may grow or
    // drop something in later steps, and markers left air).
    uint64_t open = 0, open_solid = 0;
    for (const sg::PlacedPiece& pp : l.pieces) {
        const sg::Box b = sg::placed_box(pp);
        const sg::Piece& pc_ = s.pieces[pp.piece];
        for (int32_t z = b.min.z; z < b.max.z; ++z)
            for (int32_t y = b.min.y; y < b.max.y; ++y)
                for (int32_t x = b.min.x; x < b.max.x; ++x) {
                    if (!pc_.voxel(sg::world_to_placed(pp, {x, y, z})).empty()) continue;
                    KyubuBlock g;
                    if (g_mod->world_block(x, y, z, &g) != KY_OK) continue;
                    ++open;
                    if ((g.type & KY_BLOCK_KIND_MASK) != KY_BLOCK_AIR) ++open_solid;
                }
    }
    // The clearing (terrain.clear, rule surface): the start piece's box widened by `clear`, from its floor + 1 to `clear` above
    // its top; its cells outside every piece's box must be air (a piece's own air voxels are counted above). Judged.
    uint64_t clear_cells = 0, clear_solid = 0;
    const int32_t c = s.def.terrain.clear;
    if (c > 0 && s.def.terrain.rule == sg::TerrainRule::Surface && !l.pieces.empty()) {
        const sg::Box sb = sg::placed_box(l.pieces[0]);
        for (int32_t z = sb.min.z + 1; z < sb.max.z + c; ++z)
            for (int32_t y = sb.min.y - c; y < sb.max.y + c; ++y)
                for (int32_t x = sb.min.x - c; x < sb.max.x + c; ++x) {
                    bool in_piece = false;
                    for (const sg::PlacedPiece& pp : l.pieces) {
                        const sg::Box b = sg::placed_box(pp);
                        if (x >= b.min.x && x < b.max.x && y >= b.min.y && y < b.max.y && z >= b.min.z && z < b.max.z) {
                            in_piece = true;
                            break;
                        }
                    }
                    if (in_piece) continue;
                    KyubuBlock g;
                    if (g_mod->world_block(x, y, z, &g) != KY_OK) continue;
                    ++clear_cells;
                    if ((g.type & KY_BLOCK_KIND_MASK) != KY_BLOCK_AIR && clear_solid++ < 8)
                        g_mod->warn("structure_check: clearing cell %d %d %d is not air (type 0x%02X)", x, y, z, g.type);
                }
    }
    g_mod->info("structure_check: %s at %d %d %d: box %d..%d, %d..%d, %d..%d; %u pieces, %u props, %u fills; %zu blocks, %u match, %u differ; "
                "%llu open cells, %llu not air; clearing %d: %llu cells, %llu not air",
                id.c_str(), inst->anchor[0], inst->anchor[1], inst->anchor[2], lay.box_min[0], lay.box_max[0], lay.box_min[1], lay.box_max[1], lay.box_min[2],
                lay.box_max[2], pc, lay.prop_count, lay.fill_count, want.size(), match, bad, (unsigned long long)open, (unsigned long long)open_solid, c,
                (unsigned long long)clear_cells, (unsigned long long)clear_solid);
    if (clear_solid) bad += uint32_t(clear_solid);
    if (bad == 0 && !want.empty()) g_mod->info("structure_check: MATCH");
    else g_mod->warn("structure_check: MISMATCH (%u of %zu blocks)", bad, want.size());
    done();
}

void KYUBU_CALL cmd_compare(const char* args, KyubuPrintFn print, void* ctx, void*) {
    std::string a = args ? args : "";
    while (!a.empty() && a.front() == ' ') a.erase(a.begin());
    while (!a.empty() && a.back() == ' ') a.pop_back();
    g_id = a.empty() ? "structure_demo:cellar" : a;
    g_last.clear();
    g_frame = 0;
    char buf[160];
    std::snprintf(buf, sizeof buf, "structure_check: comparing the nearest %s with its layout", g_id.c_str());
    say(print, ctx, buf);
}

}  // namespace

struct StructureCheck {
    explicit StructureCheck(kyubu::Mod& m) : mod(m) {
        if (m.side() != KY_SIDE_CLIENT) return;
        g_mod = &m;
        mod.on("frame.begin", [](KyubuEvent&) {
            if (g_id.empty() || g_frame++ % kEvery) return;
            attempt();
        });
        if (m.api()->register_command(m.handle(), "structure_check_proto:compare",
                                      "structure_check_proto:compare [<mod id>:<id>]: compare the nearest instance's blocks with its layout (default structure_demo:cellar)",
                                      cmd_compare, nullptr) != KY_OK)
            mod.warn("structure_check: could not register the command");
        mod.info("structure_check: loaded");
    }
    kyubu::Mod& mod;
};

KYUBU_MOD("structure_check_proto", KY_SIDE_CLIENT, StructureCheck)
