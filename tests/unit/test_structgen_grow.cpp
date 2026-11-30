// Structure generation, the grower and layout validation. On the fixture
// tests/fixtures/structgen/grow_set.structure.toml (set_a and the crossing of set_b) over 1,000 seeds, and on layouts broken by
// hand. The digest over the 1,000 layouts is fixed, so every build of the library that passes grows the same layouts.
#include "doctest.h"

#include <cstdint>
#include <string>
#include <vector>

#include "structgen/grow.h"
#include "structgen/rng.h"

using namespace kyubu::structgen;

namespace {

const std::string kDir = KYUBU_SOURCE_DIR "/tests/fixtures/structgen/";

const Structure& grow_set() {
    static Structure s;
    static bool loaded = false;
    if (!loaded) {
        std::string err;
        REQUIRE_MESSAGE(load_structure(kDir + "grow_set.structure.toml", &s, &err), err);
        loaded = true;
    }
    return s;
}

bool has_line(const std::vector<std::string>& lines, const std::string& part) {
    for (const std::string& l : lines)
        if (l.find(part) != std::string::npos) return true;
    return false;
}

const Vec3i kAnchor{1000, -2000, 80};

}  // namespace

TEST_CASE("structgen grow: 1,000 seeds give valid layouts or failed ones, the same on every build") {
    const Structure& s = grow_set();
    const int junction = s.find_piece("junction"), room = s.find_piece("room_a");
    REQUIRE(junction >= 0);

    uint64_t digest = 0;
    int failed = 0, retried = 0, joined = 0, budget_caps = 0, with_junction = 0, max_pieces = 0;
    uint32_t most_attempts = 0;
    for (uint64_t seed = 0; seed < 1000; ++seed) {
        GrowLog log;
        uint32_t attempts = 0;
        const Layout l = grow(s, seed, kAnchor, &log, &attempts);
        digest = mix64(digest ^ layout_hash(l));
        if (attempts > most_attempts) most_attempts = attempts;
        if (attempts > 1) ++retried;
        joined += has_line(log.lines, "joined") ? 1 : 0;
        budget_caps += has_line(log.lines, "capped (budget)") ? 1 : 0;

        // Same inputs, same layout.
        if (seed % 100 == 0) CHECK(grow(s, seed, kAnchor) == l);

        const std::vector<std::string> problems = validate_layout(s, l);
        if (l.failed) {
            ++failed;
            CHECK_FALSE(problems.empty());
            continue;
        }
        CHECK_MESSAGE(problems.empty(), "seed " << seed << ": " << (problems.empty() ? "" : problems[0]));

        // The grower's own rules.
        CHECK(l.pieces.size() <= s.def.growth.budget);
        const Box limits{{kAnchor.x - 48, kAnchor.y - 48, kAnchor.z - 16}, {kAnchor.x + 49, kAnchor.y + 49, kAnchor.z + 17}};
        CHECK(intersection(l.bounds, limits) == l.bounds);
        CHECK(l.bounds == layout_bounds(l));
        std::vector<int> depth;
        validate_layout(s, l, &depth);
        int rooms = 0;
        for (size_t i = 0; i < l.pieces.size(); ++i) {
            const uint32_t p = l.pieces[i].piece;
            CHECK(depth[i] <= int(s.def.growth.depth) + 1);
            if (p == uint32_t(room)) ++rooms;
            if (p == uint32_t(junction)) ++with_junction;
        }
        CHECK(rooms == 2);   // required 2, max 2
        CHECK(s.pieces[l.pieces[1].piece].has_tag("corridor"));   // the hall's door takes a corridor or the junction
        if (int(l.pieces.size()) > max_pieces) max_pieces = int(l.pieces.size());

        // Props: the hall's torch and each room's chest and bench, turned with their piece, with the tables' params.
        int chests = 0, torches = 0;
        for (const Prop& p : l.props) {
            const PlacedPiece& pp = l.pieces[size_t(p.piece)];
            CHECK(intersection(placed_box(pp), Box{p.pos, p.pos + p.size}) == Box{p.pos, p.pos + p.size});
            if (p.kind == "chest") {
                ++chests;
                CHECK(p.facing == rotate_dir(Dir::YNeg, pp.rot));
                CHECK(p.params[0] == std::pair<std::string, std::string>{"loot", "cellar"});   // the marker's own wins
                CHECK(p.params.back() == std::pair<std::string, std::string>{"object", "chest"});
            }
            if (p.kind == "torch") ++torches;
        }
        CHECK(chests == 2);
        CHECK(torches == 3);   // the hall's and one in each room
    }
    MESSAGE("failed " << failed << ", retried " << retried << ", most attempts " << most_attempts << ", joins in " << joined
                      << ", budget caps in " << budget_caps << ", junctions " << with_junction << ", most pieces " << max_pieces);
    CHECK(failed < 10);           // fewer than 1 in 100
    CHECK(retried > 0);           // the retry path runs
    CHECK(with_junction > 0);     // and so does branching
    CHECK(digest == 0xF3A22E9D7C658F66ull);      // the same layouts on every build
}

TEST_CASE("structgen grow: the first piece, the props' params and the log") {
    const Structure& s = grow_set();
    GrowLog log;
    const Layout l = grow(s, 7, kAnchor, &log);
    REQUIRE_FALSE(l.failed);
    REQUIRE(!l.pieces.empty());
    const PlacedPiece& start = l.pieces[0];
    CHECK(start.piece == s.start);
    const Vec3i turned = rotate_size(start.size, start.rot);
    CHECK(start.pos == Vec3i{kAnchor.x - turned.x / 2, kAnchor.y - turned.y / 2, kAnchor.z});
    CHECK(log.lines[0] == "attempt 0");
    CHECK(log.lines[1].rfind("start 'hall' turn ", 0) == 0);
    CHECK(has_line(log.lines, ": capped ("));

    // A chest's params: the marker's, then the choice's not already there, then the table's.
    for (const Prop& p : l.props)
        if (p.kind == "chest") {
            REQUIRE(p.params.size() >= 2);
            CHECK(p.params.front().first == "loot");
            CHECK(p.params.back().first == "object");
            CHECK((p.params.size() == 2 || p.params[1] == std::pair<std::string, std::string>{"count", "2"}));
        }

    // Another world seed or anchor, another layout; the same, the same.
    CHECK(grow(s, 7, kAnchor) == l);
    CHECK_FALSE(grow(s, 8, kAnchor) == l);
    CHECK_FALSE(grow(s, 7, kAnchor + Vec3i{1, 0, 0}) == l);
}

TEST_CASE("structgen grow: a requirement that cannot be met marks the layout failed after the layout tries") {
    std::string err;
    StructureDef d;
    Structure base = grow_set();
    d = base.def;
    d.growth.require = {Requirement{"", "room_a", 3, 0}};   // room_a has max 2
    d.growth.layout_tries = 3;
    Structure s;
    REQUIRE_MESSAGE(link_structure(d, base.pieces, &s, &err), err);
    GrowLog log;
    uint32_t attempts = 0;
    const Layout l = grow(s, 5, kAnchor, &log, &attempts);
    CHECK(l.failed);
    CHECK(attempts == 3);
    CHECK(log.lines.back() == "failed after 3 attempts");
    CHECK(has_line(log.lines, "invalid: growth.require #1: 2 of 3 'room_a' at depth 0 or more"));
}

TEST_CASE("structgen grow: tight limits cap every connector") {
    std::string err;
    Structure base = grow_set();
    StructureDef d = base.def;
    d.growth.require.clear();
    d.growth.depth = 1;   // one piece after the hall, then caps
    Structure s;
    REQUIRE_MESSAGE(link_structure(d, base.pieces, &s, &err), err);
    GrowLog log;
    const Layout l = grow(s, 1, kAnchor, &log);
    CHECK_FALSE(l.failed);
    CHECK(validate_layout(s, l).empty());
    CHECK(has_line(log.lines, "capped (at depth 1)"));
    std::vector<int> depth;
    validate_layout(s, l, &depth);
    for (size_t i = 1; i < l.pieces.size(); ++i) {
        const bool cap = s.pieces[l.pieces[i].piece].has_tag("cap");
        CHECK(depth[i] == (cap ? 2 : 1));
    }

    d.growth.depth = 6;
    d.growth.budget = 2;   // room for the hall and its cap only
    REQUIRE_MESSAGE(link_structure(d, base.pieces, &s, &err), err);
    log.lines.clear();
    const Layout m = grow(s, 1, kAnchor, &log);
    CHECK(m.pieces.size() == 2);
    CHECK(has_line(log.lines, "capped (budget)"));
}

TEST_CASE("structgen validate: each rule broken by hand") {
    const Structure& s = grow_set();
    Layout good;
    for (uint64_t seed = 0; good.pieces.size() < 6; ++seed) good = grow(s, seed, kAnchor);
    REQUIRE(validate_layout(s, good).empty());

    CHECK(validate_layout(s, Layout{}) == std::vector<std::string>{"the layout has no piece"});

    Layout l = good;
    l.pieces[0].piece = uint32_t(s.find_piece("corridor"));
    CHECK(has_line(validate_layout(s, l), "piece 0 'corridor' is not the start 'hall'"));

    l = good;
    l.pieces[0].piece = 99;
    CHECK(validate_layout(s, l) == std::vector<std::string>{"piece 0: index 99 is not a piece of the set"});

    // The last piece moved away: its connector and its partner are open, it is not reached.
    l = good;
    l.pieces.back().pos.x += 1000;
    const std::vector<std::string> moved = validate_layout(s, l);
    const std::string last = "piece " + std::to_string(l.pieces.size() - 1) + " '" + s.pieces[l.pieces.back().piece].name + "'";
    CHECK(has_line(moved, last + " connector "));
    CHECK(has_line(moved, " is open"));
    CHECK(has_line(moved, last + " is not reached from the start"));

    // A copy of a piece on top of it: an overlap.
    l = good;
    l.pieces.push_back(l.pieces[1]);
    CHECK(has_line(validate_layout(s, l), "piece 1 '" + s.pieces[l.pieces[1].piece].name + "' overlaps piece " +
                                              std::to_string(l.pieces.size() - 1)));

    // A third room: over its max, and the requirement still met.
    l = good;
    PlacedPiece extra;
    extra.piece = uint32_t(s.find_piece("room_a"));
    extra.size = s.pieces[extra.piece].size;
    extra.pos = {kAnchor.x + 500, kAnchor.y, kAnchor.z};
    l.pieces.push_back(extra);
    l.pieces.push_back(extra);
    l.pieces.back().pos.x += 100;
    CHECK(has_line(validate_layout(s, l), "piece 'room_a' is placed 4 times, its max is 2"));

    // The rooms dropped: the requirement fails.
    l = good;
    std::vector<PlacedPiece> kept;
    for (const PlacedPiece& p : l.pieces)
        if (p.piece != uint32_t(s.find_piece("room_a"))) kept.push_back(p);
    l.pieces = kept;
    CHECK(has_line(validate_layout(s, l), "growth.require #1: 0 of 2 tagged 'room' at depth 2 or more"));

    // Depths: the start 0, every other piece 1 or more.
    std::vector<int> depth;
    CHECK(validate_layout(s, good, &depth).empty());
    REQUIRE(depth.size() == good.pieces.size());
    CHECK(depth[0] == 0);
    for (size_t i = 1; i < depth.size(); ++i) CHECK(depth[i] >= 1);
}

TEST_CASE("structgen grow: connector cells and facings in the world") {
    const Structure& s = grow_set();
    const Layout l = grow(s, 3, kAnchor);
    REQUIRE(l.pieces.size() >= 2);
    // The hall's door meets the second piece face to face.
    const PlacedPiece& hall = l.pieces[0];
    const Box door = placed_connector_cells(s, hall, 0);
    const Dir f = placed_connector_facing(s, hall, 0);
    CHECK(f == rotate_dir(Dir::YPos, hall.rot));
    CHECK(door.size() == rotate_box(Box{{0, 0, 0}, {2, 1, 3}}, {2, 1, 3}, hall.rot).size());
    const PlacedPiece& next = l.pieces[1];
    bool met = false;
    for (size_t c = 0; c < s.pieces[next.piece].connectors.size(); ++c)
        met = met || (placed_connector_cells(s, next, c) == translate(door, dir_vec(f)) &&
                      placed_connector_facing(s, next, c) == opposite(f));
    CHECK(met);
}
