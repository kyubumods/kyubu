// Structure generation, the part of a layout a zone builds and the layout cache. On
// the grower's fixture (tests/fixtures/structgen/grow_set.structure.toml) laid across a zone corner: the four zones together write
// every block of the whole layout once, a prop is added in one zone only, and a failed layout writes nothing. Then the cache's
// least-recently-used order, and the time budget of the design (a layout and a zone's stamp each under 5 ms) measured on the
// fixtures.
#include "doctest.h"

#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <tuple>
#include <vector>

#include "structgen/cache.h"
#include "structgen/column_run.h"
#include "structgen/stamp.h"
#include "structgen/terrain.h"

using namespace kyubu::structgen;

namespace {

const std::string kDir = KYUBU_SOURCE_DIR "/tests/fixtures/structgen/";

const Structure& load(const char* name) {
    static std::map<std::string, Structure> loaded;
    auto it = loaded.find(name);
    if (it == loaded.end()) {
        Structure s;
        std::string err;
        REQUIRE_MESSAGE(load_structure(kDir + name, &s, &err), err);
        it = loaded.emplace(name, std::move(s)).first;
    }
    return it->second;
}

int32_t hills(int32_t x, int32_t y) { return 60 + ((x / 7 + y / 5) % 9); }

using Cell = std::tuple<int32_t, int32_t, int32_t>;

// Every write of the area, in order, by cell: the last write of a cell is what it holds.
struct Writes {
    std::vector<std::pair<Cell, Block>> list;
    BlockSink sink() {
        return [this](int32_t x, int32_t y, int32_t z, Block b) { list.push_back({{x, y, z}, b}); };
    }
    std::map<Cell, Block> result() const {
        std::map<Cell, Block> m;
        for (const auto& [c, b] : list) m[c] = b;
        return m;
    }
};

}  // namespace

TEST_CASE("structgen stamp: zones across a corner build the whole layout once") {
    const Structure& s = load("grow_set.structure.toml");
    // the anchor on the corner of zones (3, 7), (4, 7), (3, 8), (4, 8)
    const int32_t ax = 4 * kZoneBlocks, ay = 8 * kZoneBlocks;
    int checked = 0;
    for (uint64_t seed = 1; seed <= 40; ++seed) {
        const Layout l = generate(s, seed, ax + int32_t(seed % 5) - 2, ay - int32_t(seed % 3), hills);
        if (l.failed) continue;
        ++checked;
        const Area all{-1000000, -1000000, 1000000, 1000000};
        Writes whole;
        std::vector<uint32_t> all_props;
        const StampCount wn = stamp_area(s, l, all, whole.sink(), &all_props);
        CHECK(wn.pieces == l.pieces.size());
        CHECK(wn.fills == l.fills.size());
        CHECK(all_props.size() == l.props.size());
        std::map<Cell, Block> parts;
        size_t writes = 0;
        std::vector<int> prop_zones(l.props.size(), 0);
        int zones_touched = 0;
        for (int32_t zy = 7; zy <= 8; ++zy)
            for (int32_t zx = 3; zx <= 4; ++zx) {
                const Area za = zone_area(zx, zy);
                Writes w;
                std::vector<uint32_t> props;
                const StampCount n = stamp_area(s, l, za, w.sink(), &props);
                CHECK(n.blocks == w.list.size());
                CHECK(layout_touches(l, za) == (n.blocks > 0 || n.props > 0 || n.pieces > 0));
                if (n.blocks) ++zones_touched;
                writes += w.list.size();
                for (const auto& [c, b] : w.list) {
                    CHECK(std::get<0>(c) >= za.x0);
                    CHECK(std::get<0>(c) < za.x1);
                    CHECK(std::get<1>(c) >= za.y0);
                    CHECK(std::get<1>(c) < za.y1);
                }
                for (const auto& [c, b] : w.result()) {
                    CHECK(parts.count(c) == 0);   // no cell is any other zone's
                    parts[c] = b;
                }
                for (uint32_t p : props) ++prop_zones[p];
            }
        CHECK(writes == whole.list.size());   // the same writes, split
        CHECK(parts == whole.result());       // no gap, no doubled block
        for (int z : prop_zones) CHECK(z == 1);
        CHECK(zones_touched >= 2);            // the layout does cross the border
    }
    CHECK(checked >= 30);
}

TEST_CASE("structgen stamp: the stamping order, piece blocks, and a failed layout") {
    const Structure& s = load("grow_set.structure.toml");
    Layout l = generate(s, 7, 1000, 1000, hills);
    REQUIRE_FALSE(l.failed);
    const Area all{-100000, -100000, 100000, 100000};
    Writes w;
    stamp_area(s, l, all, w.sink(), nullptr);
    // the fills come first (their writes are the first ones), then the pieces' solid blocks
    size_t fill_cells = 0;
    for (const Fill& f : l.fills) {
        const Vec3i d = f.box.size();
        fill_cells += size_t(d.x) * size_t(d.y) * size_t(d.z);
    }
    REQUIRE(w.list.size() > fill_cells);
    for (size_t i = fill_cells; i < w.list.size(); ++i) CHECK(w.list[i].second.type == kPieceType);
    // a piece's block is its voxel
    const PlacedPiece& p = l.pieces.front();
    const Piece& pc = s.pieces[p.piece];
    const auto res = w.result();
    int seen = 0;
    for (int32_t z = 0; z < pc.size.z; ++z)
        for (int32_t y = 0; y < pc.size.y; ++y)
            for (int32_t x = 0; x < pc.size.x; ++x) {
                const Rgb v = pc.voxel({x, y, z});
                if (v.empty()) continue;
                const Vec3i c = placed_to_world(p, {x, y, z});
                auto it = res.find({c.x, c.y, c.z});
                REQUIRE(it != res.end());
                CHECK(it->second == Block{v.r, v.g, v.b, kPieceType});
                ++seen;
            }
    CHECK(seen > 0);
    // failed: nothing
    l.failed = true;
    Writes none;
    std::vector<uint32_t> props;
    CHECK(stamp_area(s, l, all, none.sink(), &props) == StampCount{});
    CHECK(none.list.empty());
    CHECK(props.empty());
}

TEST_CASE("structgen cache: least recently used first out") {
    LayoutCache c(3);
    auto lay = [](int32_t n) {
        auto l = std::make_shared<Layout>();
        l->bounds.max.x = n;
        return std::shared_ptr<const Layout>(l);
    };
    const LayoutKey a{0, 5, 10, 20}, b{0, 5, 11, 20}, d{1, 5, 10, 20}, e{0, 6, 10, 20};
    CHECK(c.get(a) == nullptr);
    c.put(a, lay(1));
    c.put(b, lay(2));
    c.put(d, lay(3));
    REQUIRE(c.get(a) != nullptr);   // a is now the most recent
    CHECK(c.get(a)->bounds.max.x == 1);
    c.put(e, lay(4));               // b, the oldest, goes
    CHECK(c.size() == 3);
    CHECK(c.get(b) == nullptr);
    CHECK(c.get(d) != nullptr);
    CHECK(c.get(e) != nullptr);
    c.put(a, lay(9));               // replaced, not doubled
    CHECK(c.size() == 3);
    CHECK(c.get(a)->bounds.max.x == 9);
    CHECK(c.hits() == 5);
    CHECK(c.misses() == 2);
    c.clear();
    CHECK(c.size() == 0);
}

TEST_CASE("structgen stamp: the time budget (a layout, a zone's stamp)") {
    using Clock = std::chrono::steady_clock;
    for (const char* name : {"grow_set.structure.toml", "test_set.structure.toml"}) {
        const Structure& s = load(name);
        double lay_max = 0, lay_sum = 0, stamp_max = 0, stamp_sum = 0;
        uint64_t blocks = 0;
        const int n = 200;
        for (int i = 0; i < n; ++i) {
            const auto t0 = Clock::now();
            const Layout l = generate(s, uint64_t(i), 5000 + 37 * i, 9000 - 11 * i, hills);
            const auto t1 = Clock::now();
            uint64_t k = 0;
            const StampCount sc = stamp_area(s, l, zone_area(int32_t((5000 + 37 * i) / 256), int32_t((9000 - 11 * i) / 256)),
                                             [&](int32_t, int32_t, int32_t, Block) { ++k; }, nullptr);
            const auto t2 = Clock::now();
            blocks += sc.blocks;
            const double lm = std::chrono::duration<double, std::milli>(t1 - t0).count();
            const double sm = std::chrono::duration<double, std::milli>(t2 - t1).count();
            lay_max = std::max(lay_max, lm);
            stamp_max = std::max(stamp_max, sm);
            lay_sum += lm;
            stamp_sum += sm;
        }
        MESSAGE(std::string(name) << ": layout mean " << lay_sum / n << " ms, max " << lay_max << " ms; stamp mean " << stamp_sum / n
                     << " ms, max " << stamp_max << " ms; " << blocks / n << " blocks a zone");
        CHECK(lay_sum / n < 5.0);
        CHECK(stamp_sum / n < 5.0);
    }
}

TEST_CASE("structgen stamp: fills given as column runs build the same blocks") {
    const Structure& s = load("grow_set.structure.toml");
    const Area all{-1000000, -1000000, 1000000, 1000000};
    int checked = 0;
    for (uint64_t seed = 1; seed <= 40; ++seed) {
        const Layout l = generate(s, seed, 4 * kZoneBlocks + int32_t(seed % 5), 8 * kZoneBlocks, hills);
        if (l.failed) continue;
        ++checked;
        Writes cells, runs;
        const StampCount a = stamp_area(s, l, all, cells.sink(), nullptr);
        const RunSink to_runs = [&](int32_t x, int32_t y, int32_t z0, int32_t z1, Block b) {
            for (int32_t z = z0; z < z1; ++z) runs.list.push_back({{x, y, z}, b});
        };
        const StampCount b = stamp_area(s, l, all, runs.sink(), nullptr, &to_runs);
        CHECK(a == b);
        const auto ca = cells.result(), cb = runs.result();
        REQUIRE(ca.size() == cb.size());
        for (auto i = ca.begin(), j = cb.begin(); i != ca.end(); ++i, ++j) {
            REQUIRE(i->first == j->first);
            CHECK(i->second.r == j->second.r);
            CHECK(i->second.g == j->second.g);
            CHECK(i->second.b == j->second.b);
            CHECK(i->second.type == j->second.type);
        }
    }
    CHECK(checked > 0);
}

namespace {

struct RunCell {
    uint8_t r = 0, g = 0, b = 0, type = 0;
    bool operator==(const RunCell&) const = default;
};
struct RunColumn {
    int32_t base = 0;
    std::vector<RunCell> cells;
};

// cube::Field::setBlock and cube::World::setBlock (0x44E700, 0x44E7A0) as the disassembly has them, with rock of one colour.
void game_field_set(RunColumn& c, int32_t index, const RunCell& b) {
    if (index < 0) {
        c.cells.insert(c.cells.begin(), size_t(-index), RunCell{});
        c.base += index;
        c.cells[0] = b;
        return;
    }
    if (index >= int32_t(c.cells.size())) c.cells.resize(size_t(index) + 1);
    RunCell& at = c.cells[size_t(index)];
    if (!(at.type & 0x80)) {
        at = b;
    } else if (b.type & 0x1F) {
        at = b;
        at.type = uint8_t(at.type | 0x80);
    }
}

void game_set(RunColumn& c, int32_t z, const RunCell& b) {
    if (b.type == 0 && z >= c.base + int32_t(c.cells.size())) return;
    const int32_t old_base = c.base;
    if (z <= 0 && !(b.type & 0x5F)) game_field_set(c, z - old_base, RunCell{255, 255, 255, 0x82});
    else game_field_set(c, z - old_base, b);
    for (int32_t f = z + 1; f < old_base; ++f) game_field_set(c, f - c.base, RunCell{9, 9, 9, 6});
}

// The loader's run, with game_set as the game's setBlock. `grows` counts the calls that made the column longer.
void run_set(RunColumn& c, int32_t z0, int32_t z1, const RunCell& b, int* grows = nullptr) {
    write_column_run(
        [&] { return ColumnView<RunCell>{c.cells.empty() ? nullptr : c.cells.data(), c.base, int32_t(c.cells.size())}; }, z0, z1, b,
        [&](int32_t z) {
            const size_t before = c.cells.size();
            game_set(c, z, b);
            if (grows && c.cells.size() != before) ++*grows;
        });
}

}  // namespace

TEST_CASE("structgen column run: the same column as the game's setBlock, block by block") {
    uint32_t r = 12345;
    auto next = [&](uint32_t n) {
        r = r * 1664525u + 1013904223u;
        return (r >> 8) % n;
    };
    static const uint8_t kTypes[] = {0, 0x40, 1, 6, 12, 0x41, 0x21, 0x80, 0x82};
    for (int round = 0; round < 4000; ++round) {
        RunColumn a;
        a.base = int32_t(next(40)) - 20;
        a.cells.resize(next(30));
        for (RunCell& c : a.cells) c = RunCell{uint8_t(next(256)), uint8_t(next(256)), uint8_t(next(256)), kTypes[next(9)]};
        RunColumn b = a;
        for (int w = 0; w < 4; ++w) {
            const int32_t z0 = int32_t(next(80)) - 40, z1 = z0 + int32_t(next(30));
            const RunCell block{uint8_t(next(256)), uint8_t(next(256)), uint8_t(next(256)), kTypes[next(9)]};
            for (int32_t z = z0; z < z1; ++z) game_set(a, z, block);
            run_set(b, z0, z1, block);
            REQUIRE(a.base == b.base);
            REQUIRE(a.cells == b.cells);
        }
    }
}

TEST_CASE("structgen column run: a run above the column grows it once") {
    RunColumn c;
    c.base = 10;
    c.cells.resize(5);
    int grows = 0;
    run_set(c, 15, 90, RunCell{1, 2, 3, 6}, &grows);
    CHECK(grows == 1);
    CHECK(c.cells.size() == 80);
    CHECK(c.cells.back() == RunCell{1, 2, 3, 6});
}
