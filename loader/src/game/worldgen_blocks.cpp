// The block calls of worldgen.zone (docs/game-api.md, worldgen): worldgen_block_get,
// worldgen_block_set, worldgen_fill and worldgen_stamp.
//
// They work on the zone of the event this thread is in. That zone is not yet in its region slot, so world_block's walk would not
// find it: the read takes its column straight from cube::Zone.fields, with world_block's rules (zone_block). A write is the
// game's own cube::World::setBlock with the zone given, so the column grows the game's way (rock below a lowered base, water at
// z 0 and below for an empty block). The loader clips first: a write outside the zone's 256 by 256 columns, or outside
// KY_WORLDGEN_Z_MIN to KY_WORLDGEN_Z_MAX, is not made, and is counted against the mod (worldgen_raise logs the count once per zone).
// No lock is taken (WorldAccess's worldgen branch): only this thread sees the zone.
#include <algorithm>
#include <cstring>
#include <string>

#include "call.h"
#include "cubeworld/functions.h"
#include "cubeworld/types.h"
#include "game.h"
#include "modmanager.h"
#include "structgen/column_run.h"
#include "structgen/layout.h"
#include "symbols.h"
#include "terrain.h"
#include "worldgen.h"

namespace kyubu::game {

namespace {

constexpr int32_t kZoneSide = 256;
constexpr uint64_t kMaxFillCells = uint64_t(1) << 24;
constexpr uint8_t kKindMask = KY_BLOCK_KIND_MASK;
constexpr uint32_t kStampFlags = KY_STAMP_AIR | KY_STAMP_INTERIOR;

WorldgenSetBlockFn g_test_set = nullptr;

// One call's writes into the event's zone: clips, calls setBlock, counts.
class Writer {
public:
    explicit Writer(GameCall& g) : g_(g), z_(worldgen_zone()) {}
    ~Writer() {
        if (clipped_ && z_ && g_.mod()) z_->clipped[g_.mod()->id] += clipped_;
    }

    // False, with the call refused, when the game's setBlock is not there.
    bool ready() {
        if (g_test_set) return true;
        std::string why;
        fn_ = (cw_cube_World_setBlock_fn)verified_symbol(CW_SYM_cube_World_setBlock, &why);
        if (!fn_) g_.refuse(KY_E_UNAVAILABLE, std::string(CW_SYM_cube_World_setBlock) + ": " + why);
        return fn_ != nullptr;
    }
    bool inside(int64_t x, int64_t y, int64_t z) const {
        const int64_t x0 = int64_t(z_->zone_x) * kZoneSide, y0 = int64_t(z_->zone_y) * kZoneSide;
        return x >= x0 && x < x0 + kZoneSide && y >= y0 && y < y0 + kZoneSide && z >= KY_WORLDGEN_Z_MIN && z <= KY_WORLDGEN_Z_MAX;
    }
    void put(int64_t x, int64_t y, int64_t z, const KyubuBlock& b) {
        if (!inside(x, y, z)) {
            ++clipped_;
            return;
        }
        cube_Block cb;
        static_assert(sizeof cb == sizeof b, "KyubuBlock is cube::Block");
        std::memcpy(&cb, &b, sizeof cb);
        if (g_test_set)
            g_test_set(z_->world, int32_t(x), int32_t(y), int32_t(z), &cb, z_->zone);
        else
            fn_(z_->world, nullptr, int32_t(x), int32_t(y), int32_t(z), &cb, z_->zone);
        ++written_;
    }
    // Cells z0 to z1 - 1 of a column already clipped to the zone and the z range.
    void run(int64_t x, int64_t y, int64_t z0, int64_t z1, const KyubuBlock& b) {
        if (g_test_set) {
            for (int64_t z = z0; z < z1; ++z) put(x, y, z, b);
            return;
        }
        worldgen_write_run(int32_t(x), int32_t(y), int32_t(z0), int32_t(z1), b);
        written_ += uint32_t(z1 - z0);
    }
    void count_clipped(uint64_t n) { clipped_ += uint32_t(n > 0xFFFFFFFFu ? 0xFFFFFFFFu : n); }
    uint32_t written() const { return written_; }
    uint32_t clipped() const { return clipped_; }

private:
    GameCall& g_;
    const WorldgenZone* z_;
    cw_cube_World_setBlock_fn fn_ = nullptr;
    uint32_t written_ = 0, clipped_ = 0;
};

void report(const Writer& w, uint32_t* written, uint32_t* clipped) {
    if (written) *written = w.written();
    if (clipped) *clipped = w.clipped();
}

KyubuResult KYUBU_CALL k_worldgen_block_get(KyubuModHandle self, int32_t x, int32_t y, int32_t z, KyubuBlock* out) {
    GameCall g(self, Prim::worldgen, "worldgen_block_get");
    if (!g) return g.result();
    if (!out) return g.refuse(KY_E_INVALID_ARG, "out is NULL");
    const WorldgenZone* zn = worldgen_zone();
    const int64_t x0 = int64_t(zn->zone_x) * kZoneSide, y0 = int64_t(zn->zone_y) * kZoneSide;
    if (x < x0 || x >= x0 + kZoneSide || y < y0 || y >= y0 + kZoneSide) return KY_E_NOT_FOUND;
    return zone_block(zn->zone, x, y, z, out);
}

KyubuResult KYUBU_CALL k_worldgen_block_set(KyubuModHandle self, int32_t x, int32_t y, int32_t z, const KyubuBlock* block) {
    GameCall g(self, Prim::worldgen, "worldgen_block_set");
    if (!g) return g.result();
    if (!block) return g.refuse(KY_E_INVALID_ARG, "block is NULL");
    Writer w(g);
    if (!w.ready()) return g.result();
    w.put(x, y, z, *block);
    return w.written() ? KY_OK : KY_E_REFUSED;
}

KyubuResult KYUBU_CALL k_worldgen_blocks_get(KyubuModHandle self, KyubuWorldgenCell* cells, uint32_t count) {
    GameCall g(self, Prim::worldgen, "worldgen_blocks_get");
    if (!g) return g.result();
    if (!cells && count) return g.refuse(KY_E_INVALID_ARG, "cells is NULL");
    const WorldgenZone* zn = worldgen_zone();
    const int64_t x0 = int64_t(zn->zone_x) * kZoneSide, y0 = int64_t(zn->zone_y) * kZoneSide;
    for (uint32_t i = 0; i < count; ++i)
        if (cells[i].x < x0 || cells[i].x >= x0 + kZoneSide || cells[i].y < y0 || cells[i].y >= y0 + kZoneSide) return KY_E_NOT_FOUND;
    for (uint32_t i = 0; i < count; ++i) {
        const KyubuResult r = zone_block(zn->zone, cells[i].x, cells[i].y, cells[i].z, &cells[i].block);
        if (r != KY_OK) return r;
    }
    return KY_OK;
}

KyubuResult KYUBU_CALL k_worldgen_blocks_set(KyubuModHandle self, const KyubuWorldgenCell* cells, uint32_t count, uint32_t* written) {
    GameCall g(self, Prim::worldgen, "worldgen_blocks_set");
    if (!g) return g.result();
    if (!cells && count) return g.refuse(KY_E_INVALID_ARG, "cells is NULL");
    Writer w(g);
    if (!w.ready()) return g.result();
    for (uint32_t i = 0; i < count; ++i) w.put(cells[i].x, cells[i].y, cells[i].z, cells[i].block);
    report(w, written, nullptr);
    return KY_OK;
}

KyubuResult KYUBU_CALL k_worldgen_fill(KyubuModHandle self, int32_t x0, int32_t y0, int32_t z0, int32_t x1, int32_t y1, int32_t z1,
                                       const KyubuBlock* block, uint32_t* written, uint32_t* clipped) {
    GameCall g(self, Prim::worldgen, "worldgen_fill");
    if (!g) return g.result();
    if (!block) return g.refuse(KY_E_INVALID_ARG, "block is NULL");
    if (x1 < x0 || y1 < y0 || z1 < z0) return g.refuse(KY_E_INVALID_ARG, "the box has max < min on an axis");
    const uint64_t cells = uint64_t(int64_t(x1) - x0) * uint64_t(int64_t(y1) - y0) * uint64_t(int64_t(z1) - z0);
    if (cells > kMaxFillCells) return g.refuse(KY_E_INVALID_ARG, "the box has more than 2^24 cells");
    Writer w(g);
    if (!w.ready()) return g.result();
    // Clip the box to the zone and the z range first, so a box mostly outside costs nothing; the cells cut off are counted.
    const WorldgenZone* zn = worldgen_zone();
    const int64_t zx0 = int64_t(zn->zone_x) * kZoneSide, zy0 = int64_t(zn->zone_y) * kZoneSide;
    const int64_t cx0 = std::max<int64_t>(x0, zx0), cx1 = std::min<int64_t>(x1, zx0 + kZoneSide);
    const int64_t cy0 = std::max<int64_t>(y0, zy0), cy1 = std::min<int64_t>(y1, zy0 + kZoneSide);
    const int64_t cz0 = std::max<int64_t>(z0, KY_WORLDGEN_Z_MIN), cz1 = std::min<int64_t>(z1, int64_t(KY_WORLDGEN_Z_MAX) + 1);
    uint64_t inner = 0;
    if (cx0 < cx1 && cy0 < cy1 && cz0 < cz1) {
        inner = uint64_t(cx1 - cx0) * uint64_t(cy1 - cy0) * uint64_t(cz1 - cz0);
        if (!worldgen_write_ready(nullptr)) return g.refuse(KY_E_UNAVAILABLE, "cube::World::setBlock is not usable");
        for (int64_t x = cx0; x < cx1; ++x)
            for (int64_t y = cy0; y < cy1; ++y) w.run(x, y, cz0, cz1, *block);
    }
    w.count_clipped(cells - inner);
    report(w, written, clipped);
    return KY_OK;
}

KyubuResult KYUBU_CALL k_worldgen_stamp(KyubuModHandle self, const KyubuVoxelModel* model, int32_t x, int32_t y, int32_t z,
                                        int32_t rotation, uint32_t flags, uint32_t* written, uint32_t* clipped) {
    GameCall g(self, Prim::worldgen, "worldgen_stamp");
    if (!g) return g.result();
    if (!model || model->size < sizeof(KyubuVoxelModel)) return g.refuse(KY_E_INVALID_ARG, "model is NULL or short");
    const int32_t sx = model->size_x, sy = model->size_y, sz = model->size_z;
    if (sx < 1 || sy < 1 || sz < 1 || sx > KY_STAMP_MAX_SIDE || sy > KY_STAMP_MAX_SIDE || sz > KY_STAMP_MAX_SIDE)
        return g.refuse(KY_E_INVALID_ARG, "a side of the model is outside 1 to KY_STAMP_MAX_SIDE");
    if (!model->voxels) return g.refuse(KY_E_INVALID_ARG, "model->voxels is NULL");
    if (flags & ~kStampFlags) return g.refuse(KY_E_INVALID_ARG, "unknown flag");
    Writer w(g);
    if (!w.ready()) return g.result();
    const int rot = int(((rotation % 4) + 4) % 4);
    const structgen::Vec3i size{sx, sy, sz};
    const KyubuBlock air = {{0, 0, 0}, uint8_t((flags & KY_STAMP_INTERIOR) ? KY_BLOCK_INTERIOR : 0)};
    for (int32_t vz = 0; vz < sz; ++vz)
        for (int32_t vy = 0; vy < sy; ++vy)
            for (int32_t vx = 0; vx < sx; ++vx) {
                KyubuBlock b = model->voxels[vx + sx * (vy + sy * vz)];
                if ((b.type & kKindMask) == KY_BLOCK_AIR) {
                    if (!(flags & KY_STAMP_AIR)) continue;
                    b = air;
                } else if (flags & KY_STAMP_INTERIOR) {
                    b.type = uint8_t(b.type | KY_BLOCK_INTERIOR);
                }
                const structgen::Vec3i c = structgen::rotate_cell({vx, vy, vz}, size, rot);
                w.put(int64_t(x) + c.x, int64_t(y) + c.y, int64_t(z) + c.z, b);
            }
    report(w, written, clipped);
    return KY_OK;
}

}  // namespace

void worldgen_set_block_for_test(WorldgenSetBlockFn fn) { g_test_set = fn; }

namespace {
cw_cube_World_setBlock_fn g_own_set = nullptr;
}  // namespace

bool worldgen_write_ready(std::string* why) {
    if (g_test_set) return true;
    std::string err;
    g_own_set = (cw_cube_World_setBlock_fn)verified_symbol(CW_SYM_cube_World_setBlock, &err);
    if (!g_own_set && why) *why = std::string(CW_SYM_cube_World_setBlock) + ": " + err;
    return g_own_set != nullptr;
}

void worldgen_write_block(int32_t x, int32_t y, int32_t z, const KyubuBlock& b) {
    const WorldgenZone* zn = worldgen_zone();
    if (!zn) return;
    cube_Block cb;
    std::memcpy(&cb, &b, sizeof cb);
    if (g_test_set)
        g_test_set(zn->world, x, y, z, &cb, zn->zone);
    else if (g_own_set)
        g_own_set(zn->world, nullptr, x, y, z, &cb, zn->zone);
}

void worldgen_write_run(int32_t x, int32_t y, int32_t z0, int32_t z1, const KyubuBlock& b) {
    const WorldgenZone* zn = worldgen_zone();
    if (!zn) return;
    cube_Block cb;
    std::memcpy(&cb, &b, sizeof cb);
    if (g_test_set || !zn->zone->fields) {
        for (int32_t z = z0; z < z1; ++z) worldgen_write_block(x, y, z, b);
        return;
    }
    if (!g_own_set || x < 0 || y < 0) return;
    cube_Field& f = zn->zone->fields[(y % kZoneSide) * kZoneSide + x % kZoneSide];
    structgen::write_column_run(
        [&f] { return structgen::ColumnView<cube_Block>{f.blocks, f.base_z, f.size}; }, z0, z1, cb,
        [&](int32_t z) { g_own_set(zn->world, nullptr, x, y, z, &cb, zn->zone); });
}

void fill_worldgen(KyubuApi& a) {
    a.worldgen_block_get = k_worldgen_block_get;
    a.worldgen_block_set = k_worldgen_block_set;
    a.worldgen_blocks_get = k_worldgen_blocks_get;
    a.worldgen_blocks_set = k_worldgen_blocks_set;
    a.worldgen_fill = k_worldgen_fill;
    a.worldgen_stamp = k_worldgen_stamp;
}

}  // namespace kyubu::game
