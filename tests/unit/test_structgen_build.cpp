// Structure generation, the builder of custom generators. On the fixture
// tests/fixtures/structgen/tower.structure.toml (set_c): a generator stacks tower_floor five times on tower_base and caps it, and
// the layout passes the grower's validation; broken generators are found by the same validation.
#include "doctest.h"

#include <string>
#include <vector>

#include "structgen/build.h"

using namespace kyubu::structgen;

namespace {

const std::string kDir = KYUBU_SOURCE_DIR "/tests/fixtures/structgen/";
const Vec3i kAnchor{-300, 450, 70};

const Structure& tower() {
    static Structure s;
    static bool loaded = false;
    if (!loaded) {
        std::string err;
        REQUIRE_MESSAGE(load_structure(kDir + "tower.structure.toml", &s, &err), err);
        loaded = true;
    }
    return s;
}

bool has_line(const std::vector<std::string>& lines, const std::string& part) {
    for (const std::string& l : lines)
        if (l.find(part) != std::string::npos) return true;
    return false;
}

// The tower: the base centred on the anchor, `floors` floors each at a drawn turn, then the roof unless `roof` is false.
Generator tower_gen(int floors, bool roof = true) {
    return [floors, roof](Builder& b) {
        const uint32_t base = uint32_t(b.piece("tower_base"));
        const uint32_t floor = uint32_t(b.piece("tower_floor"));
        const Vec3i a = b.anchor();
        int top = b.place(base, {a.x - 2, a.y - 2, a.z}, 0);
        uint32_t up = uint32_t(b.connector(base, "up"));
        for (int i = 0; i < floors; ++i) {
            top = b.attach(uint32_t(top), up, floor, uint32_t(b.connector(floor, "down")), int(b.rng().below(4)));
            up = uint32_t(b.connector(floor, "up"));
        }
        if (roof) b.cap(uint32_t(top), up);
    };
}

}  // namespace

TEST_CASE("structgen build: a code-built tower of five floors passes validation") {
    const Structure& s = tower();
    const int floor = s.find_piece("tower_floor");
    for (uint64_t seed = 0; seed < 50; ++seed) {
        GrowLog log;
        uint32_t attempts = 0;
        const Layout l = build(s, tower_gen(5), seed, kAnchor, &log, &attempts);
        REQUIRE_MESSAGE(validate_layout(s, l).empty(), seed);
        CHECK_FALSE(l.failed);
        CHECK(attempts == 1);
        REQUIRE(l.pieces.size() == 7);   // the base, five floors, the roof
        CHECK(l.pieces[0].piece == s.start);
        CHECK(l.pieces[6].piece == uint32_t(s.find_piece("tower_roof")));
        // Five floors, one above the other: the same column, each on the one below.
        for (int i = 1; i <= 5; ++i) {
            const PlacedPiece& p = l.pieces[size_t(i)];
            CHECK(p.piece == uint32_t(floor));
            CHECK(placed_box(p) == Box{{kAnchor.x - 2, kAnchor.y - 2, kAnchor.z + 4 * i}, {kAnchor.x + 3, kAnchor.y + 3, kAnchor.z + 4 * i + 4}});
        }
        CHECK(placed_box(l.pieces[6]) == Box{{kAnchor.x, kAnchor.y, kAnchor.z + 24}, {kAnchor.x + 1, kAnchor.y + 1, kAnchor.z + 25}});
        // Each floor's torch, turned with it, with the table's params.
        REQUIRE(l.props.size() == 5);
        for (size_t i = 0; i < 5; ++i) {
            CHECK(l.props[i].kind == "torch");
            CHECK(l.props[i].piece == int(i + 1));
            CHECK(placed_box(l.pieces[i + 1]).contains(l.props[i].pos));
            CHECK(l.props[i].params == Params{{"radius", "6"}});
        }
        CHECK(l.bounds == Box{{kAnchor.x - 2, kAnchor.y - 2, kAnchor.z}, {kAnchor.x + 3, kAnchor.y + 3, kAnchor.z + 25}});
        CHECK(has_line(log.lines, "placed 'tower_roof'"));
    }
    // The turns are drawn from the attempt's generator: the same seed builds the same layout, and not every seed the same.
    CHECK(build(s, tower_gen(5), 7, kAnchor) == build(s, tower_gen(5), 7, kAnchor));
    bool differ = false;
    for (uint64_t seed = 1; seed < 20 && !differ; ++seed) differ = build(s, tower_gen(5), seed, kAnchor) != build(s, tower_gen(5), 0, kAnchor);
    CHECK(differ);
}

TEST_CASE("structgen build: generators held to the grower's validation") {
    const Structure& s = tower();
    // Four floors: the requirement of five fails, every attempt, so the layout is marked failed.
    GrowLog log;
    uint32_t attempts = 0;
    Layout l = build(s, tower_gen(4), 1, kAnchor, &log, &attempts);
    CHECK(l.failed);
    CHECK(attempts == s.def.growth.layout_tries);
    CHECK(has_line(log.lines, "invalid: growth.require #1: 4 of 5 tagged 'floor'"));
    CHECK(has_line(log.lines, "failed after 3 attempts"));

    // No roof: the top hatch is open.
    l = build_once(s, tower_gen(5, false), 1, kAnchor);
    CHECK(has_line(validate_layout(s, l), "piece 5 'tower_floor' connector 'up' is open"));

    // A floor placed by hand into the base, one block aside: an overlap, and it is not reached.
    Builder b(s, 1, kAnchor);
    tower_gen(5)(b);
    const int extra = b.place(uint32_t(s.find_piece("tower_floor")), {kAnchor.x - 1, kAnchor.y - 2, kAnchor.z}, 0);
    CHECK(extra == 7);
    CHECK_FALSE(b.fits(b.layout().pieces[7]));
    CHECK(b.open_connectors().size() == 2);   // the extra floor's two hatches meet nothing of another piece
    l = b.finish();
    const std::vector<std::string> problems = validate_layout(s, l);
    CHECK(has_line(problems, "piece 0 'tower_base' overlaps piece 7 'tower_floor'"));
    CHECK(has_line(problems, "piece 7 'tower_floor' is not reached from the start"));
    CHECK(b.layout().pieces.empty());   // finish() empties the builder

    // A generator that gives up: failed without validation, every attempt.
    l = build(s, [](Builder& bb) { bb.fail("no room"); }, 1, kAnchor, &log);
    CHECK(l.failed);
}

TEST_CASE("structgen build: the calls one by one") {
    const Structure& s = tower();
    GrowLog log;
    Builder b(s, 5, kAnchor, &log);
    const uint32_t base = uint32_t(b.piece("tower_base"));
    const uint32_t floor = uint32_t(b.piece("tower_floor"));
    CHECK(b.piece("nothing") == -1);
    CHECK(b.connector(floor, "down") == 0);
    CHECK(b.connector(floor, "up") == 1);
    CHECK(b.connector(floor, "side") == -1);
    CHECK(b.connector(99, "up") == -1);

    CHECK(b.place(99, kAnchor, 0) == -1);
    CHECK(has_line(log.lines, "place: no piece 99"));
    CHECK(b.place(base, kAnchor, 5) == 0);
    CHECK(b.layout().pieces[0].rot == 1);
    CHECK(b.in_limits(b.layout().pieces[0]));
    PlacedPiece far = b.layout().pieces[0];
    far.pos.x += 1000;
    CHECK_FALSE(b.in_limits(far));
    CHECK(b.fits(far));

    // The base's roof hatch faces up: a floor's up hatch cannot meet it, its down hatch can.
    CHECK(b.attach(0, 0, floor, 1) == -1);
    CHECK(has_line(log.lines, "attach: 'tower_floor' connector 'up' cannot meet piece 0 connector 'up'"));
    CHECK(b.attach(0, 5, floor, 0) == -1);
    CHECK(b.attach(0, 0, floor, 0, 2) == 1);
    CHECK(b.layout().pieces[1].rot == 2);
    CHECK(b.open_connectors() == std::vector<std::pair<uint32_t, uint32_t>>{{1, 1}});
    CHECK(b.cap(1, 1) == 2);
    CHECK(b.open_connectors().empty());

    Prop p;
    p.kind = "banner";
    p.pos = kAnchor + Vec3i{0, 0, 40};
    b.add_prop(p);
    b.fill(Box{{kAnchor.x - 4, kAnchor.y - 4, kAnchor.z - 3}, {kAnchor.x + 5, kAnchor.y + 5, kAnchor.z}}, Block{90, 80, 70, 1});
    b.fill(Box{}, Block{});   // empty: ignored
    const Layout l = b.finish();
    REQUIRE(l.props.size() == 2);
    CHECK(l.props[0].kind == "torch");   // the pieces' props first, then the added ones
    CHECK(l.props[1] == p);
    REQUIRE(l.fills.size() == 1);
    CHECK(l.fills[0].block == Block{90, 80, 70, 1});
    CHECK(l.bounds.min == Vec3i{kAnchor.x - 4, kAnchor.y - 4, kAnchor.z - 3});
    CHECK(l.bounds.max.z == kAnchor.z + 41);
    CHECK(validate_layout(s, l) == std::vector<std::string>{"growth.require #1: 1 of 5 tagged 'floor' at depth 0 or more"});
}
