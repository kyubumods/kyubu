// Structure generation, structure loading: `.structure.toml` read, its pieces loaded
// from its folders, the names it uses checked against them; every error names the file, the key and the reason. On the fixtures in
// tests/fixtures/structgen and on small texts and pieces built here.
#include "doctest.h"

#include <cstdint>
#include <string>
#include <vector>

#include "structgen/structure.h"

using namespace kyubu::structgen;

namespace {

const std::string kDir = KYUBU_SOURCE_DIR "/tests/fixtures/structgen/";

bool contains(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }

const char* kBase = R"(kinds = ["door"]
pieces = ["p"]
start = "a"
[growth.cap]
door = "cap"
)";

std::string parse_error(const std::string& text) {
    StructureDef d;
    std::string err;
    CHECK_FALSE(parse_structure("t.structure.toml", text, &d, &err));
    return err;
}

// A 4x4x4 box piece with a door connector on +x, made in memory.
Piece box_piece(const std::string& name, const std::string& sidecar, const std::vector<std::string>* kinds = nullptr,
                const std::vector<MarkerRule>* markers = nullptr, std::vector<std::pair<Vec3i, Rgb>> voxels = {}) {
    std::vector<uint8_t> d(12 + 4 * 4 * 4 * 3, 0);
    d[0] = d[4] = d[8] = 4;
    for (auto& [c, v] : voxels) {
        const size_t i = 12 + (size_t(c.z) * 16 + size_t(c.y) * 4 + c.x) * 3;
        d[i] = v.r, d[i + 1] = v.g, d[i + 2] = v.b;
    }
    Piece p;
    std::string err;
    REQUIRE_MESSAGE(parse_piece(name, d, sidecar, PieceContext{kinds, markers}, &p, &err), err);
    return p;
}

const char* kDoor = "[[connector]]\nkind = \"door\"\nfacing = \"+x\"\nat = [3, 1, 1]\n";

std::string link_error(const std::string& text, std::vector<Piece> pieces) {
    StructureDef d;
    std::string err;
    REQUIRE_MESSAGE(parse_structure("t.structure.toml", text, &d, &err), err);
    Structure s;
    CHECK_FALSE(link_structure(d, pieces, &s, &err));
    return err;
}

}  // namespace

TEST_CASE("structgen structure: the fixture loads with its pieces, kinds and rules") {
    Structure s;
    std::string err;
    REQUIRE_MESSAGE(load_structure(kDir + "test_set.structure.toml", &s, &err), err);
    const StructureDef& d = s.def;
    CHECK(d.id == "test_set");
    CHECK(d.kinds == std::vector<std::string>{"door2x3", "hatch"});
    CHECK(d.grid == 8);

    // Pieces by name within the folder.
    REQUIRE(s.pieces.size() == 5);
    const char* names[5] = {"corridor", "door_cap", "hall", "hatch_cap", "room_a"};
    for (int i = 0; i < 5; ++i) CHECK(s.pieces[i].name == names[i]);
    CHECK(s.start == 2);
    CHECK(s.find_piece("room_a") == 4);
    CHECK(s.find_piece("nope") == -1);
    CHECK(s.cap_of_kind == std::vector<uint32_t>{1, 3});
    CHECK(s.weight == std::vector<uint32_t>{4, 0, 0, 0, 3});   // room_a's sidecar weight 5 replaced by growth.weights

    // The set's marker table reaches the pieces: the torches of the hall and of room_a.
    REQUIRE(d.markers.size() == 1);
    CHECK(d.markers[0].prop == "torch");
    const Piece& hall = s.pieces[2];
    REQUIRE(hall.props.size() == 1);
    CHECK(hall.props[0].kind == "torch");
    CHECK(hall.props[0].cells == Box{{1, 1, 3}, {2, 2, 4}});
    CHECK(hall.foundation);
    const Piece& room = s.pieces[4];
    REQUIRE(room.props.size() == 3);
    CHECK(room.props[0].kind == "bench");
    CHECK(room.props[1].kind == "chest");
    CHECK(room.props[2].kind == "torch");

    const Growth& g = d.growth;
    CHECK(g.budget == 10);
    CHECK(g.depth == 5);
    CHECK(g.branch_ppm == 350000);
    CHECK(g.tries == 20);
    CHECK(g.layout_tries == 8);
    CHECK(g.reach == 40);
    CHECK(g.z_min == -16);
    CHECK(g.z_max == 12);
    REQUIRE(g.follow.size() == 2);
    CHECK(g.follow[0].first == "corridor");   // tables come sorted by key
    CHECK(g.follow[0].second == std::vector<std::string>{"room", "corridor"});
    CHECK(g.follow[1].first == "entrance");
    CHECK(g.follow[1].second == std::vector<std::string>{"corridor"});
    REQUIRE(g.require.size() == 1);
    CHECK(g.require[0] == Requirement{"room", "", 1, 2});

    CHECK(d.terrain == Terrain{TerrainRule::Buried, 12, 0});
    CHECK(d.placement.spacing == 3);
    CHECK(d.placement.chance_ppm == 500000);
    CHECK_FALSE(d.placement.under_water);
    CHECK(d.placement.has_height);
    CHECK(d.placement.height_min == 20);
    CHECK(d.placement.height_max == 140);
    CHECK(d.placement.slope == 6);

    REQUIRE(d.props.size() == 3);
    CHECK(d.props[0].kind == "bench");
    const PropTable* chest = s.prop_table("chest");
    REQUIRE(chest);
    CHECK(chest->becomes == PropBecomes::Object);
    CHECK(chest->params == Params{{"object", "chest"}});
    REQUIRE(chest->choices.size() == 2);
    CHECK(chest->choices[0] == PropChoice{3, {{"loot", "coins"}}});
    CHECK(chest->choices[1] == PropChoice{1, {{"loot", "potion"}}});
    CHECK(s.prop_table("torch")->becomes == PropBecomes::Light);
    CHECK(s.prop_table("bench")->becomes == PropBecomes::None);
    CHECK(s.prop_table("door") == nullptr);
    CHECK(std::string(terrain_rule_name(TerrainRule::Buried)) == "buried");
    CHECK(std::string(prop_becomes_name(PropBecomes::Spawn)) == "spawn");
}

TEST_CASE("structgen structure: a bad piece in the folder fails the structure, naming file, piece and connector") {
    Structure s;
    std::string err;
    const std::string path = kDir + "bad_set.structure.toml";
    CHECK_FALSE(load_structure(path, &s, &err));
    CHECK(err.rfind(path + ": pieces: piece 'bad_connector': connector 'door'", 0) == 0);
    CHECK(contains(err, "not on the piece's +y face"));

    CHECK_FALSE(load_structure(kDir + "none.structure.toml", &s, &err));
    CHECK(contains(err, "none.structure.toml: cannot read the file"));
}

TEST_CASE("structgen structure: defaults, the id and the chances") {
    StructureDef d;
    std::string err;
    REQUIRE_MESSAGE(parse_structure("dir/my-ruin_2.structure.toml", kBase, &d, &err), err);
    CHECK(d.id == "my-ruin_2");
    CHECK(d.grid == 0);
    CHECK(d.growth == Growth{16, 8, 1000000, 20, 8, 64, -64, 64, {{"door", "cap"}}, {}, {}, {}});
    CHECK(d.terrain == Terrain{});
    CHECK(d.placement == Placement{});
    CHECK(d.markers.empty());
    CHECK(d.props.empty());

    CHECK(structure_id_of("a/b\\cellar.structure.toml") == "cellar");
    CHECK(structure_id_of("cellar.toml") == "");
    CHECK(structure_id_of(".structure.toml") == "");

    for (auto [text, ppm] : std::vector<std::pair<const char*, uint32_t>>{
             {"0", 0}, {"1", 1000000}, {"0.0", 0}, {"1.0", 1000000}, {"0.25", 250000}, {"0.000001", 1}, {"0.7", 700000}}) {
        REQUIRE_MESSAGE(parse_structure("t.structure.toml", std::string(kBase) + "[placement]\nchance = " + text + "\n", &d, &err), err);
        CHECK_MESSAGE(d.placement.chance_ppm == ppm, text);
    }
    REQUIRE(parse_structure("t.structure.toml", std::string(kBase) + "[terrain]\nrule = \"fixed\"\nz = -20\n", &d, &err));
    CHECK(d.terrain == Terrain{TerrainRule::Fixed, 0, -20});
    // a prop that becomes one of the mods' models
    REQUIRE_MESSAGE(parse_structure("t.structure.toml",
                                    std::string(kBase) + "[props.banner]\nbecomes = \"model\"\nparams = { model = \"kd:banner\", scale = \"0.15\" }\n",
                                    &d, &err), err);
    REQUIRE(d.props.size() == 1);
    CHECK(d.props[0].becomes == PropBecomes::Model);
    CHECK(d.props[0].params == Params{{"model", "kd:banner"}, {"scale", "0.15"}});
    CHECK(std::string(prop_becomes_name(PropBecomes::Model)) == "model");
}

TEST_CASE("structgen structure: file errors name the file, the key and the reason") {
    const std::string b = kBase;
    const std::string F = "t.structure.toml: ";
    struct Case {
        std::string text, want;
    };
    const std::vector<Case> cases = {
        {"kinds = [", F + "line 1: "},
        {"colour = 1\n" + b, F + "unknown key 'colour'"},
        {"pieces = [\"p\"]\nstart = \"a\"\n", F + "kinds is missing"},
        {"kinds = []\npieces = [\"p\"]\nstart = \"a\"\n", F + "kinds must list at least one connector kind"},
        {"kinds = [\"d\", \"d\"]\npieces = [\"p\"]\nstart = \"a\"\n", F + "kinds lists 'd' twice"},
        {"kinds = [\"door\"]\nstart = \"a\"\n", F + "pieces is missing"},
        {"kinds = [\"door\"]\npieces = [\"p\"]\n", F + "start is missing"},
        {"kinds = [\"door\"]\npieces = [\"p\"]\nstart = 3\n", F + "start must be a non-empty string"},
        {"grid = 300\n" + b, F + "grid must be an integer from 0 to 256"},
        {"kinds = [\"door\"]\npieces = [\"p\"]\nstart = \"a\"\ngrowth = 3\n", F + "growth must be a table ([growth])"},
        {b + "[growth]\nbudget = 0\n", F + "growth.budget must be an integer from 1 to 1000"},
        {b + "[growth]\ndepth = \"x\"\n", F + "growth.depth must be an integer from 1 to 100"},
        {b + "[growth]\nbranch = 1.5\n", F + "growth.branch must be a number from 0 to 1"},
        {b + "[growth]\nbranch = \"half\"\n", F + "growth.branch must be a number from 0 to 1"},
        {b + "[growth]\nheight = [5, -5]\n", F + "growth.height must be [low, high] with -4096 <= low <= high <= 4096"},
        {b + "[growth]\nbudgte = 3\n", F + "growth: unknown key 'budgte'"},
        {b + "[growth.follow]\nroom = []\n", F + "growth.follow.room must list at least one tag"},
        {b + "[growth.follow]\nroom = \"corridor\"\n", F + "growth.follow.room must be an array of strings"},
        {b + "[growth.weights]\na = -1\n", F + "growth.weights.a must be an integer from 0 to 1000000"},
        {b + "[[growth.require]]\ncount = 2\n", F + "growth.require #1: needs exactly one of 'tag' and 'piece'"},
        {b + "[[growth.require]]\ntag = \"x\"\nmin_depth = 200\n", F + "growth.require #1: min_depth must be an integer from 0 to 100"},
        {b + "hatch = \"cap\"\n",F + "growth.cap.hatch: 'hatch' is not one of the kinds"},
        {"kinds = [\"door\", \"hatch\"]\npieces = [\"p\"]\nstart = \"a\"\n[growth.cap]\ndoor = \"cap\"\n",
         F + "growth.cap.hatch is missing: every kind needs the piece that closes an open connector"},
        {b + "[terrain]\nrule = \"floating\"\n", F + "terrain.rule must be \"surface\", \"buried\" or \"fixed\", not \"floating\""},
        {b + "[terrain]\nrule = \"buried\"\n", F + "terrain.depth is missing (the rule \"buried\" needs it)"},
        {b + "[terrain]\nrule = \"fixed\"\n", F + "terrain.z is missing (the rule \"fixed\" needs it)"},
        {b + "[terrain]\ndepth = 4\n", F + "terrain.depth is for the rule \"buried\" only"},
        {b + "[terrain]\nrule = \"buried\"\ndepth = 0\n", F + "terrain.depth must be an integer from 1 to 1000"},
        {b + "[terrain]\nrule = \"buried\"\ndepth = 4\nclear = 2\n", F + "terrain.clear is for the rule \"surface\" only"},
        {b + "[terrain]\nclear = 17\n", F + "terrain.clear must be an integer from 0 to 16"},
        {b + "[placement]\nrise = -1\n", F + "placement.rise must be an integer from 0 to 100000"},
        {b + "[terrain]\nrule = \"fixed\"\nz = 5\n[placement]\nrise = 3\n",
         F + "placement.rise is for the terrain rule \"surface\" only (it is measured from the ground at the anchor)"},
        {b + "[placement]\nspacing = 0\n", F + "placement.spacing must be an integer from 1 to 64"},
        {b + "[placement]\nchance = -0.1\n", F + "placement.chance must be a number from 0 to 1"},
        {b + "[placement]\nunder_water = 1\n", F + "placement.under_water must be true or false"},
        {b + "[placement]\nslope = -2\n", F + "placement.slope must be an integer from 0 to 100000"},
        {b + "[[marker]]\ncolor = [1, 2, 3]\n", F + "marker #1: needs exactly one of 'prop' and 'block'"},
        {b + "[[marker]]\ncolor = [1, 2, 3]\nprop = \"a\"\n[[marker]]\ncolor = [1, 2, 3]\nprop = \"b\"\n",
         F + "marker #2: colour 1,2,3 is listed twice"},
        {b + "[props.chest]\nparams = { a = \"b\" }\n", F + "props.chest.becomes is missing"},
        {b + "[props.chest]\nbecomes = \"loot\"\n", F + "props.chest.becomes must be \"object\", \"light\", \"spawn\", \"model\" or \"none\", not \"loot\""},
        {b + "[props.chest]\nbecomes = \"object\"\nparams = { n = 3 }\n", F + "props.chest.params.n must be a string"},
        {b + "[props.chest]\nbecomes = \"object\"\nloot = 1\n", F + "props.chest: unknown key 'loot'"},
        {b + "[props.chest]\nbecomes = \"object\"\n[[props.chest.choice]]\nweight = 0\n", F + "props.chest.choice: every weight is 0"},
        {b + "[props.chest]\nbecomes = \"object\"\nchoice = 3\n", F + "props.chest.choice must be written as [[props.chest.choice]] tables"},
    };
    for (const Case& c : cases) {
        const std::string err = parse_error(c.text);
        CHECK_MESSAGE(err.rfind(c.want, 0) == 0, "got: " << err << "\nwant: " << c.want);
    }

    StructureDef d;
    std::string err;
    CHECK_FALSE(parse_structure("x/cellar.toml", kBase, &d, &err));
    CHECK(err == "x/cellar.toml: a structure's file name must end in .structure.toml");
    CHECK_FALSE(parse_structure("x/Cellar.structure.toml", kBase, &d, &err));
    CHECK(err == "x/Cellar.structure.toml: the structure id 'Cellar' may hold only a-z, 0-9, _ and -");
}

TEST_CASE("structgen structure: names the file uses must match its pieces") {
    const std::vector<std::string> kinds = {"door"};
    const std::string F = "t.structure.toml: ";
    const std::string b = kBase;
    auto good = [&] {
        return std::vector<Piece>{box_piece("a", std::string("tags = [\"room\"]\nweight = 2\n") + kDoor, &kinds),
                                  box_piece("cap", std::string("tags = [\"cap\"]\n") + kDoor, &kinds)};
    };

    StructureDef d;
    std::string err;
    REQUIRE(parse_structure("t.structure.toml", b + "[growth.weights]\ncap = 7\n", &d, &err));
    Structure s;
    REQUIRE_MESSAGE(link_structure(d, good(), &s, &err), err);
    CHECK(s.start == 0);
    CHECK(s.cap_of_kind == std::vector<uint32_t>{1});
    CHECK(s.weight == std::vector<uint32_t>{2, 7});
    CHECK(s.find_kind("door") == 0);
    CHECK(s.find_kind("hatch") == -1);

    CHECK(link_error(b, {}) == F + "pieces: the folders hold no piece (a <name>.cub with its <name>.piece.toml)");
    CHECK(link_error(b, {good()[0], good()[0], good()[1]}) == F + "pieces: two pieces are named 'a'");
    CHECK(link_error("kinds = [\"door\"]\npieces = [\"p\"]\nstart = \"b\"\n[growth.cap]\ndoor = \"cap\"\n", good()) ==
          F + "start: no piece is named 'b'");
    CHECK(link_error(b, {box_piece("a", "", &kinds), good()[1]}) ==
          F + "start: piece 'a' has no connector, so nothing can grow from it");
    CHECK(link_error("kinds = [\"door\"]\npieces = [\"p\"]\nstart = \"a\"\n[growth.cap]\ndoor = \"wall\"\n", good()) ==
          F + "growth.cap.door: no piece is named 'wall'");
    {
        const std::vector<std::string> two = {"door", "hatch"};
        const std::string text = "kinds = [\"door\", \"hatch\"]\npieces = [\"p\"]\nstart = \"a\"\n[growth.cap]\ndoor = \"cap\"\nhatch = \"cap\"\n";
        CHECK(link_error(text, {box_piece("a", kDoor, &two), box_piece("cap", kDoor, &two)}) ==
              F + "growth.cap.hatch: piece 'cap' has no connector of kind 'hatch'");
    }
    CHECK(link_error(b, {good()[0], box_piece("cap", std::string(kDoor) + "[[connector]]\nkind = \"door\"\nfacing = \"-x\"\n"
                                                                        "at = [0, 1, 1]\n", &kinds)}) ==
          F + "growth.cap.door: piece 'cap' has 2 connectors; a cap closes one connector and opens none");
    CHECK(link_error(b + "[growth.follow]\nrom = [\"cap\"]\n", good()) == F + "growth.follow.rom: no piece has the tag 'rom'");
    CHECK(link_error(b + "[growth.follow]\nroom = [\"hall\"]\n", good()) == F + "growth.follow.room: no piece has the tag 'hall'");
    CHECK(link_error(b + "[growth.weights]\nb = 1\n", good()) == F + "growth.weights.b: no piece is named 'b'");
    CHECK(link_error(b + "[[growth.require]]\npiece = \"boss\"\n", good()) == F + "growth.require #1.piece: no piece is named 'boss'");
    CHECK(link_error(b + "[[growth.require]]\ntag = \"boss\"\n", good()) == F + "growth.require #1.tag: no piece has the tag 'boss'");
    CHECK(link_error(b + "[growth]\ndepth = 3\n[[growth.require]]\ntag = \"room\"\nmin_depth = 4\n", good()) ==
          F + "growth.require #1.min_depth: 4 is beyond growth.depth 3");
    // The clearing must stay within growth.reach: half the 4-wide start (2) plus `clear`.
    CHECK(link_error(b + "[growth]\nreach = 5\n[terrain]\nclear = 4\n", good()) ==
          F + "terrain.clear: 4 plus half the start piece (2) is beyond growth.reach 5");
    REQUIRE(parse_structure("t.structure.toml", b + "[growth]\nreach = 6\n[terrain]\nclear = 4\n", &d, &err));
    CHECK_MESSAGE(link_structure(d, good(), &s, &err), err);
    CHECK(s.def.terrain.clear == 4);

    // A prop kind of the pieces' markers needs a prop table.
    const std::vector<MarkerRule> markers = [] {
        MarkerRule m;
        m.color = {255, 0, 0};
        m.prop = "chest";
        return std::vector<MarkerRule>{m};
    }();
    std::vector<Piece> with_chest = good();
    with_chest[0] = box_piece("a", kDoor, &kinds, &markers, {{{1, 1, 1}, {255, 0, 0}}});
    CHECK(link_error(b, with_chest) == F + "props.chest is missing: piece 'a' has a 'chest' marker");
    REQUIRE(parse_structure("t.structure.toml", b + "[props.chest]\nbecomes = \"object\"\n", &d, &err));
    CHECK_MESSAGE(link_structure(d, with_chest, &s, &err), err);
}
