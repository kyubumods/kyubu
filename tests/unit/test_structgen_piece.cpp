// Structure generation, piece loading: a `.cub` and its `.piece.toml`, the checks of
// the spec (connectors on the surface, known kinds, every marker colour listed) on the fixtures in tests/fixtures/structgen and on
// small models built here.
#include "doctest.h"

#include <cstdint>
#include <string>
#include <vector>

#include "structgen/piece.h"

using namespace kyubu::structgen;

namespace {

const std::string kDir = KYUBU_SOURCE_DIR "/tests/fixtures/structgen/";

const std::vector<std::string> kKinds = {"door2x3", "hatch"};

std::vector<MarkerRule> set_table() {
    MarkerRule torch;
    torch.color = {255, 255, 0};
    torch.prop = "torch";
    MarkerRule chest;   // the piece's own entry for this colour wins
    chest.color = {255, 127, 0};
    chest.prop = "crate";
    return {torch, chest};
}

// A model of `s` cells, all empty, then the given voxels.
std::vector<uint8_t> cub(Vec3i s, const std::vector<std::pair<Vec3i, Rgb>>& voxels) {
    std::vector<uint8_t> d(12 + size_t(s.x) * s.y * s.z * 3, 0);
    auto put32 = [&](size_t o, uint32_t v) {
        for (int i = 0; i < 4; ++i) d[o + i] = uint8_t(v >> (8 * i));
    };
    put32(0, s.x), put32(4, s.y), put32(8, s.z);
    for (auto& [c, v] : voxels) {
        const size_t i = 12 + (size_t(c.z) * s.y * s.x + size_t(c.y) * s.x + c.x) * 3;
        d[i] = v.r, d[i + 1] = v.g, d[i + 2] = v.b;
    }
    return d;
}

std::string parse_error(const std::vector<uint8_t>& model, const std::string& side, const PieceContext& ctx = {}) {
    Piece p;
    std::string err;
    CHECK_FALSE(parse_piece("t", model, side, ctx, &p, &err));
    return err;
}

bool contains(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

}  // namespace

TEST_CASE("structgen piece: the good fixture loads with its connectors, props and table") {
    const auto set = set_table();
    PieceContext ctx{&kKinds, &set};
    Piece p;
    std::string err;
    REQUIRE_MESSAGE(load_piece(kDir + "room_a.cub", ctx, &p, &err), err);
    CHECK(p.name == "room_a");
    CHECK(p.size == Vec3i{8, 8, 5});
    CHECK(p.tags == std::vector<std::string>{"room"});
    CHECK(p.has_tag("room"));
    CHECK_FALSE(p.has_tag("corridor"));
    CHECK(p.weight == 5);
    CHECK(p.max_count == 2);
    CHECK_FALSE(p.foundation);

    REQUIRE(p.connectors.size() == 2);
    CHECK(p.connectors[0].name == "door");
    CHECK(p.connectors[0].kind == "door2x3");
    CHECK(p.connectors[0].facing == Dir::YPos);
    CHECK(p.connectors[0].cells == Box{{3, 7, 1}, {5, 8, 4}});
    CHECK(p.connectors[1].kind == "hatch");
    CHECK(p.connectors[1].facing == Dir::ZPos);
    CHECK(p.connectors[1].cells == Box{{3, 3, 4}, {4, 4, 5}});
    CHECK(connector_label(p.connectors[0], 0) == "'door'");
    CHECK(connector_label(p.connectors[1], 1) == "#2");

    // Own entries first, then the set's torch; the set's crate is replaced by the piece's chest.
    REQUIRE(p.markers.size() == 4);
    CHECK(p.markers[0].prop == "chest");
    CHECK(p.markers[2].block == Rgb{240, 240, 240});
    CHECK(p.markers[3].prop == "torch");

    // Props in scan order (z, then y, then x of the first voxel).
    REQUIRE(p.props.size() == 3);
    CHECK(p.props[0].kind == "bench");
    CHECK(p.props[0].cells == Box{{5, 1, 1}, {7, 2, 2}});
    CHECK(p.props[1].kind == "chest");
    CHECK(p.props[1].cells == Box{{2, 2, 1}, {3, 3, 2}});
    CHECK(p.props[1].facing == Dir::YNeg);
    CHECK(p.props[1].params == std::vector<std::pair<std::string, std::string>>{{"loot", "cellar"}});
    CHECK(p.props[2].kind == "torch");
    CHECK(p.props[2].cells == Box{{1, 1, 3}, {2, 2, 4}});
    CHECK(p.props[2].facing == Dir::XPos);

    // The markers left the model: air for the chest and torch, stone for the bench, the trim's colour for the white voxels.
    CHECK(p.voxel({2, 2, 1}).empty());
    CHECK(p.voxel({1, 1, 3}).empty());
    CHECK(p.voxel({5, 1, 1}) == Rgb{110, 110, 110});
    CHECK(p.voxel({6, 1, 1}) == Rgb{110, 110, 110});
    CHECK(p.voxel({1, 0, 4}) == Rgb{240, 240, 240});
    CHECK(p.voxel({0, 0, 0}) == Rgb{110, 110, 110});
    CHECK(p.voxel({3, 7, 2}).empty());   // the door opening
    CHECK(p.voxel({-1, 0, 0}).empty());
    CHECK(p.voxel({8, 0, 0}).empty());
}

TEST_CASE("structgen piece: the bad fixtures are refused with the reason") {
    const auto set = set_table();
    PieceContext ctx{&kKinds, &set};
    Piece p;
    std::string err;

    // The spec's scenario: a connector inside the model's volume names the piece and the connector.
    CHECK_FALSE(load_piece(kDir + "bad_connector.cub", ctx, &p, &err));
    CHECK(err == "piece 'bad_connector': connector 'door' at [3, 6, 1] facing +y: it is not on the piece's +y face (y must be 7)");

    CHECK_FALSE(load_piece(kDir + "bad_marker.cub", ctx, &p, &err));
    CHECK(err == "piece 'bad_marker': marker colour 0,255,255 (2 voxels, the first at [3, 3, 1]) has no entry in the marker table");

    // The good piece against a structure that does not know its hatch.
    const std::vector<std::string> doors = {"door2x3"};
    PieceContext narrow{&doors, &set};
    CHECK_FALSE(load_piece(kDir + "room_a.cub", narrow, &p, &err));
    CHECK(err == "piece 'room_a': connector #2: kind 'hatch' is not one of the structure's kinds");

    // Without the set's table the torch colour is unlisted.
    PieceContext no_set{&kKinds, nullptr};
    CHECK_FALSE(load_piece(kDir + "room_a.cub", no_set, &p, &err));
    CHECK(contains(err, "marker colour 255,255,0 (1 voxels, the first at [1, 1, 3]) has no entry"));

    CHECK_FALSE(load_piece(kDir + "missing.cub", ctx, &p, &err));
    CHECK(contains(err, "piece 'missing': cannot read"));
    CHECK_FALSE(load_piece(kDir + "room_a.piece.toml", ctx, &p, &err));
    CHECK(contains(err, "must be a .cub file"));
}

TEST_CASE("structgen piece: connector checks on every face") {
    const auto model = cub({4, 3, 2}, {});
    auto side = [](const char* facing, const char* at, const char* size = "[1, 1, 1]") {
        return std::string("[[connector]]\nkind = \"k\"\nfacing = \"") + facing + "\"\nat = " + at + "\nsize = " + size + "\n";
    };
    struct Ok { const char* facing; const char* at; };
    for (Ok ok : {Ok{"+x", "[3, 1, 0]"}, Ok{"-x", "[0, 2, 1]"}, Ok{"+y", "[1, 2, 0]"}, Ok{"-y", "[3, 0, 1]"}, Ok{"+z", "[2, 1, 1]"},
                  Ok{"-z", "[0, 0, 0]"}}) {
        Piece p;
        std::string err;
        CHECK_MESSAGE(parse_piece("t", model, side(ok.facing, ok.at), {}, &p, &err), ok.facing, " ", err);
    }
    CHECK(parse_error(model, side("+x", "[2, 1, 0]")) == "piece 't': connector #1 at [2, 1, 0] facing +x: it is not on the piece's +x face (x must be 3)");
    CHECK(parse_error(model, side("-z", "[0, 0, 1]")) == "piece 't': connector #1 at [0, 0, 1] facing -z: it is not on the piece's -z face (z must be 0)");
    CHECK(contains(parse_error(model, side("+x", "[3, 2, 0]", "[1, 2, 1]")), "its cells leave the model (size [4, 3, 2])"));
    CHECK(contains(parse_error(model, side("+x", "[-1, 0, 0]")), "its cells leave the model"));
    CHECK(contains(parse_error(model, side("+y", "[0, 1, 0]", "[2, 2, 1]")), "one cell thick along its facing"));
    CHECK(contains(parse_error(model, side("+y", "[0, 2, 0]", "[0, 1, 1]")), "size must be positive"));
    CHECK(contains(parse_error(model, side("up", "[0, 2, 0]")), "connector #1: facing must be one of"));
    CHECK(contains(parse_error(model, "[[connector]]\nfacing = \"+x\"\nat = [3, 0, 0]\n"), "connector #1: kind must be a non-empty string"));
    CHECK(contains(parse_error(model, "[[connector]]\nkind = \"k\"\nfacing = \"+x\"\n"), "connector #1: at is missing"));
    CHECK(contains(parse_error(model, "[[connector]]\nkind = \"k\"\nfacing = \"+x\"\nat = [3, 0]\n"), "at must be an array of three integers"));
    CHECK(contains(parse_error(model, "[[connector]]\nkind = \"k\"\nfacing = \"+x\"\nat = [3, 0, 0]\nwidth = 2\n"),
                   "connector #1: unknown key 'width'"));
    // Two connectors facing one way may not share a cell; a corner cell may open to two sides.
    const std::string two = side("+x", "[3, 0, 0]", "[1, 2, 1]") + "name = \"a\"\n" + side("+x", "[3, 1, 0]");
    CHECK(contains(parse_error(model, two), "connector #2 shares cells with connector 'a'"));
    Piece p;
    std::string err;
    CHECK_MESSAGE(parse_piece("t", model, side("+x", "[3, 0, 0]") + side("-y", "[3, 0, 0]"), {}, &p, &err), err);
    // Any kind is accepted without a structure's list.
    CHECK(p.connectors.size() == 2);
}

TEST_CASE("structgen piece: marker colours and props") {
    CHECK(is_marker_colour({255, 0, 0}));
    CHECK(is_marker_colour({127, 127, 0}));
    CHECK(is_marker_colour({255, 255, 255}));
    CHECK_FALSE(is_marker_colour({0, 0, 0}));
    CHECK_FALSE(is_marker_colour({110, 110, 110}));
    CHECK_FALSE(is_marker_colour({255, 0, 1}));
    CHECK_FALSE(is_marker_colour({63, 0, 0}));

    const Rgb red{255, 0, 0}, stone{100, 100, 100};
    const std::string door = "[[marker]]\ncolor = [255, 0, 0]\nprop = \"door\"\n";
    // Two separate boxes of one colour are two props; ordinary colours need no entry.
    {
        const auto model = cub({5, 2, 3}, {{{0, 0, 0}, red}, {{0, 0, 1}, red}, {{3, 1, 0}, red}, {{4, 1, 0}, red}, {{2, 0, 0}, stone}});
        Piece p;
        std::string err;
        REQUIRE_MESSAGE(parse_piece("t", model, door, {}, &p, &err), err);
        REQUIRE(p.props.size() == 2);
        CHECK(p.props[0].cells == Box{{0, 0, 0}, {1, 1, 2}});
        CHECK(p.props[1].cells == Box{{3, 1, 0}, {5, 2, 1}});
        CHECK(p.voxel({0, 0, 1}).empty());
        CHECK(p.voxel({2, 0, 0}) == stone);
    }
    // A colour outside the palette may be listed and becomes a prop.
    {
        const auto model = cub({2, 2, 2}, {{{1, 1, 1}, {10, 20, 30}}});
        Piece p;
        std::string err;
        REQUIRE_MESSAGE(parse_piece("t", model, "[[marker]]\ncolor = [10, 20, 30]\nprop = \"spawn\"\nparams = { recipe = \"skeleton\" }\n",
                                    {}, &p, &err),
                        err);
        REQUIRE(p.props.size() == 1);
        CHECK(p.props[0].params.size() == 1);
    }
    // An L of one colour is not a box.
    {
        const auto model = cub({3, 3, 1}, {{{0, 0, 0}, red}, {{1, 0, 0}, red}, {{0, 1, 0}, red}});
        CHECK(parse_error(model, door) == "piece 't': the 'door' marker (colour 255,0,0) at [0, 0, 0] is not a box: 3 voxels in a 2x2x1 box");
    }
    const auto one = cub({1, 1, 1}, {{{0, 0, 0}, red}});
    CHECK(contains(parse_error(one, door + door), "marker #2: colour 255,0,0 is listed twice"));
    CHECK(contains(parse_error(one, "[[marker]]\ncolor = [255, 0, 0]\n"), "marker #1: needs exactly one of 'prop' and 'block'"));
    CHECK(contains(parse_error(one, "[[marker]]\ncolor = [255, 0, 0]\nprop = \"d\"\nblock = [1, 2, 3]\n"), "needs exactly one"));
    CHECK(contains(parse_error(one, "[[marker]]\ncolor = [255, 0, 0]\nblock = [1, 2, 3]\nfacing = \"+x\"\n"), "a plain block takes no"));
    CHECK(contains(parse_error(one, "[[marker]]\ncolor = [256, 0, 0]\nprop = \"d\"\n"), "color has a channel outside 0 to 255"));
    CHECK(contains(parse_error(one, "[[marker]]\ncolor = [0, 0, 0]\nprop = \"d\"\n"), "color 0,0,0 is the empty voxel"));
    CHECK(contains(parse_error(one, "[[marker]]\ncolor = [255, 0, 0]\nprop = \"d\"\nparams = { n = 3 }\n"), "params.n must be a string"));
    CHECK(contains(parse_error(one, "marker = 3\n"), "marker must be written as [[marker]] tables"));
}

TEST_CASE("structgen piece: the sidecar's own keys and the .cub") {
    const auto one = cub({1, 1, 1}, {});
    Piece p;
    std::string err;
    REQUIRE(parse_piece("t", one, "", {}, &p, &err));
    CHECK(p.weight == 1);
    CHECK(p.max_count == 0);
    CHECK(p.tags.empty());
    REQUIRE(parse_piece("t", one, "foundation = true\nweight = 0\n", {}, &p, &err));
    CHECK(p.foundation);
    CHECK(p.weight == 0);

    CHECK(parse_error(one, "wieght = 3\n") == "piece 't': unknown key 'wieght'");
    CHECK(contains(parse_error(one, "weight = -1\n"), "weight must be an integer from 0 to 1000000"));
    CHECK(contains(parse_error(one, "max = 1.5\n"), "max must be an integer"));
    CHECK(contains(parse_error(one, "tags = [\"room\", 3]\n"), "tags must be an array of non-empty strings"));
    CHECK(contains(parse_error(one, "foundation = 1\n"), "foundation must be true or false"));
    CHECK(contains(parse_error(one, "tags = [\n"), "piece 't': sidecar line "));

    CHECK(parse_error({1, 2, 3}, "") == "piece 't': the .cub is shorter than its 12-byte header");
    auto bad = one;
    bad.push_back(0);
    CHECK(parse_error(bad, "") == "piece 't': the .cub's length does not match its size");
    CHECK(contains(parse_error(cub({0, 1, 1}, {}), ""), "the .cub has an invalid size 0x1x1"));
}
