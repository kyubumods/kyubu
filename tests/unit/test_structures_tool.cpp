// kyubu-structures, the tool's pure code (section 4): the terrain stand-ins, stamping and the
// scene, connector states, picking, the batch check, and the piece view's sidecar editing and file stamps. On the structgen fixtures
// (tests/fixtures/structgen).
#include "doctest.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "check.h"
#include "pieceedit.h"
#include "scene.h"
#include "structgen/terrain.h"

using namespace kstructures;
namespace sg = kyubu::structgen;

namespace {

const std::string kDir = KYUBU_SOURCE_DIR "/tests/fixtures/structgen/";

const sg::Structure& fixture(const char* name) {
    static std::vector<std::pair<std::string, sg::Structure>> cache;
    for (const auto& c : cache)
        if (c.first == name) return c.second;
    sg::Structure s;
    std::string err;
    REQUIRE_MESSAGE(sg::load_structure(kDir + name + ".structure.toml", &s, &err), err);
    cache.emplace_back(name, std::move(s));
    return cache.back().second;
}

float max_z(const Mesh& m) {
    float z = -1e30f;
    for (const auto& v : m.tris) z = std::max(z, v.z);
    return z;
}

}  // namespace

TEST_CASE("structures tool: the terrain stand-ins") {
    const sg::GroundFn flat = ground_fn(Ground::Flat), slope = ground_fn(Ground::Slope), hills = ground_fn(Ground::Hills);
    CHECK(flat(-1000, 77) == kGroundBase);
    CHECK(slope(0, 5) == kGroundBase);
    CHECK(slope(3, -9) == kGroundBase + 1);
    CHECK(slope(-1, 0) == kGroundBase - 1);
    CHECK(hills(0, 0) == kGroundBase);
    int32_t lo = 1 << 30, hi = -(1 << 30);
    for (int32_t y = -300; y <= 300; y += 7)
        for (int32_t x = -300; x <= 300; x += 5) {
            const int32_t h = hills(x, y);
            lo = std::min(lo, h);
            hi = std::max(hi, h);
            CHECK(std::abs(hills(x + 1, y) - h) <= 3);   // no cliffs: neighbours differ by a few blocks at most
        }
    CHECK(hi - lo >= 10);
    CHECK(hi - lo <= 64);
    CHECK(hills(123, -456) == ground_fn(Ground::Hills)(123, -456));   // the same function every time
    Ground g;
    CHECK(ground_from_name("hills", &g));
    CHECK(g == Ground::Hills);
    CHECK_FALSE(ground_from_name("mountains", &g));
}

TEST_CASE("structures tool: stamping puts terrain, then fills, then the pieces' whole boxes") {
    const sg::Structure& s = fixture("grow_set");   // surface rule; the start, the hall, has a foundation
    const sg::GroundFn ground = ground_fn(Ground::Slope);
    const sg::Layout l = sg::generate(s, 7, 0, 0, ground);
    REQUIRE_FALSE(l.failed);
    const Cells c = stamp(s, l, ground, 6);
    REQUIRE_FALSE(c.region.empty());
    CHECK(c.region.min.x == l.bounds.min.x - 6);
    CHECK(c.region.max.y == l.bounds.max.y + 6);
    CHECK(c.region.min.z <= l.bounds.min.z - 3);
    // every voxel of every piece is in the cells, and every empty voxel of a piece is air
    for (size_t i = 0; i < l.pieces.size(); ++i) {
        const sg::PlacedPiece& p = l.pieces[i];
        const sg::Piece& piece = s.pieces[p.piece];
        for (int32_t z = 0; z < piece.size.z; ++z)
            for (int32_t y = 0; y < piece.size.y; ++y)
                for (int32_t x = 0; x < piece.size.x; ++x) {
                    const sg::Vec3i w = sg::placed_to_world(p, {x, y, z});
                    if (piece.voxel({x, y, z}).empty()) {
                        CHECK(c.kind_at(w) == CellKind::Empty);
                    } else {
                        REQUIRE(c.kind_at(w) == CellKind::Piece);
                        CHECK(c.owner[c.index(w)] == int(i));
                    }
                }
    }
    // a column far from the layout holds terrain from the bottom of the region up to its ground, and air above
    const sg::Vec3i corner{c.region.min.x, c.region.min.y, 0};
    const int32_t g = ground(corner.x, corner.y);
    CHECK(c.kind_at({corner.x, corner.y, g}) == CellKind::Terrain);
    CHECK(c.kind_at({corner.x, corner.y, c.region.min.z}) == CellKind::Terrain);
    CHECK(c.kind_at({corner.x, corner.y, g + 1}) == CellKind::Empty);
    // without terrain the region is the layout's bounds
    const Cells bare = stamp(s, l, sg::GroundFn());
    CHECK(bare.region == l.bounds);
    CHECK(bare.ground.empty());
}

TEST_CASE("structures tool: connector states") {
    const sg::Structure& s = fixture("grow_set");
    const sg::Layout l = sg::generate(s, 3, 0, 0, ground_fn(Ground::Flat));
    REQUIRE(sg::validate_layout(s, l).empty());
    auto st = connector_states(s, l);
    REQUIRE(st.size() == l.pieces.size());
    size_t matched = 0, capped = 0;
    for (const auto& per : st)
        for (ConnState c : per) {
            CHECK(c != ConnState::Open);   // a valid layout closes every connector
            (c == ConnState::Matched ? matched : capped)++;
        }
    CHECK(matched > 0);
    CHECK(capped > 0);
    // take a cap away: the connector it closed is open
    sg::Layout cut = l;
    size_t cap = 0;
    while (cap < cut.pieces.size() && s.pieces[cut.pieces[cap].piece].tags != std::vector<std::string>{"cap"}) ++cap;
    REQUIRE(cap < cut.pieces.size());
    cut.pieces.erase(cut.pieces.begin() + long(cap));
    size_t open = 0;
    for (const auto& per : connector_states(s, cut))
        for (ConnState c : per) open += c == ConnState::Open;
    CHECK(open == 1);
    const std::vector<std::string> sum = layout_summary(s, l);
    REQUIRE(sum.size() >= 4);
    CHECK(sum[1] == "connectors: " + std::to_string(matched) + " matched, " + std::to_string(capped) + " capped, 0 open");
}

TEST_CASE("structures tool: the scene, its slice and cut box, and picking") {
    const sg::Structure& s = fixture("grow_set");
    const sg::Layout l = sg::generate(s, 3, 0, 0, ground_fn(Ground::Flat));
    const Cells c = stamp(s, l, sg::GroundFn());
    SceneOptions o;
    o.terrain = false;
    const Scene all = build_scene(s, l, c, o);
    CHECK_FALSE(all.solid.empty());
    CHECK(all.glass.empty());
    CHECK_FALSE(all.marks.empty());
    CHECK(max_z(all.solid) == float(l.bounds.max.z));
    size_t props = 0;
    for (const Label& lb : all.labels) props += lb.text == "torch" || lb.text == "chest" || lb.text == "bench";
    CHECK(props == l.props.size());

    SceneOptions named = o;
    named.piece_labels = true;
    const Scene with_names = build_scene(s, l, c, named);
    REQUIRE(with_names.labels.size() == all.labels.size() + l.pieces.size());
    for (const Label& lb : with_names.labels) CHECK(lb.at.z <= float(l.bounds.max.z) + 1.0f);   // above the pieces, not far off
    CHECK(with_names.labels.back().at.z > float(l.bounds.min.z));

    o.slice_z = l.bounds.min.z + 2;   // the floor and one layer of wall
    const Scene sliced = build_scene(s, l, c, o);
    CHECK(max_z(sliced.solid) == float(o.slice_z + 1));
    CHECK(sliced.solid.tris.size() != all.solid.tris.size());

    // a ray straight down onto the start piece hits its roof, and with the slice its floor (the room inside opens)
    const sg::Box hall = sg::placed_box(l.pieces[0]);
    const Vec3 above{float(hall.min.x + hall.max.x) * 0.5f + 0.25f, float(hall.min.y + hall.max.y) * 0.5f + 0.25f, 200};
    SceneOptions plain;
    Pick p = pick_cell(c, plain, above, {0, 0, -1});
    REQUIRE(p.hit);
    CHECK(p.owner == 0);
    CHECK(p.face == sg::Dir::ZPos);
    CHECK(p.cell.z == hall.max.z - 1);
    SceneOptions low = plain;
    low.slice_z = hall.min.z + 1;
    p = pick_cell(c, low, above, {0, 0, -1});
    REQUIRE(p.hit);
    CHECK(p.cell.z == hall.min.z);
    // a cut box over the whole layout leaves nothing to draw or to pick
    SceneOptions cut = plain;
    cut.cut = true;
    cut.cut_box = l.bounds;
    CHECK_FALSE(pick_cell(c, cut, above, {0, 0, -1}).hit);
    cut.terrain = false;
    CHECK(build_scene(s, l, c, cut).solid.empty());
    // a ray from the side enters by a side face
    p = pick_cell(c, plain, {float(c.region.min.x) - 50, above.y, float(hall.min.z) + 2.5f}, {1, 0, 0});
    REQUIRE(p.hit);
    CHECK(p.face == sg::Dir::XNeg);
}

TEST_CASE("structures tool: the piece view lays one piece at the origin") {
    const sg::Structure& s = fixture("test_set");
    const int room = s.find_piece("room_a");
    REQUIRE(room >= 0);
    const sg::Layout l = piece_layout(s, uint32_t(room));
    REQUIRE(l.pieces.size() == 1);
    CHECK(l.pieces[0].pos == sg::Vec3i{0, 0, 0});
    CHECK(l.bounds == sg::Box{{0, 0, 0}, s.pieces[size_t(room)].size});
    SceneOptions o;
    o.piece_view = true;
    o.selected_connector = 1;
    const Scene sc = build_scene(s, l, stamp(s, l, sg::GroundFn(), 0), o);
    size_t conn_labels = 0;
    for (const Label& lb : sc.labels) conn_labels += lb.text.find("door2x3") != std::string::npos || lb.text.find("hatch") != std::string::npos;
    CHECK(conn_labels == s.pieces[size_t(room)].connectors.size());
}

TEST_CASE("structures tool: the batch check") {
    CheckOptions o;
    o.count = 200;
    const CheckReport good = run_check(fixture("test_set"), o);
    CHECK(good.layouts == 200);
    CHECK(good.bad == 0);
    CHECK(check_exit_code(good) == 0);
    CHECK(good.pieces_min >= 1);
    CHECK(good.largest.x * good.largest.y * good.largest.z > 0);
    CHECK(format_report(good, o).find("\nok\n") != std::string::npos);

    o.count = 20;
    const CheckReport bad = run_check(fixture("tower"), o);   // its required floors need its custom generator
    CHECK(bad.bad == 20);
    CHECK(bad.failed == 20);
    CHECK(bad.missing_required == 20);
    CHECK(bad.overlaps == 0);
    CHECK(check_exit_code(bad) == kExitBad);
    CHECK(bad.examples.size() == 10);
    CHECK(format_report(bad, o).find("BAD 20 of 20") != std::string::npos);
    // the same seeds give the same report
    CHECK(run_check(fixture("tower"), o).largest == bad.largest);
}

TEST_CASE("structures tool: writing connectors into a sidecar") {
    sg::Connector c;
    c.name = "north \"door\"";
    c.kind = "door2x3";
    c.facing = sg::Dir::YPos;
    c.cells = {{3, 7, 1}, {5, 8, 4}};
    CHECK(connector_toml(c) ==
          "[[connector]]\nname = \"north \\\"door\\\"\"\nkind = \"door2x3\"\nfacing = \"+y\"\nat = [3, 7, 1]\nsize = [2, 1, 3]\n");
    sg::Connector h;
    h.kind = "hatch";
    h.facing = sg::Dir::ZPos;
    h.cells = {{1, 1, 4}, {2, 2, 5}};
    h.tags = {"up"};
    CHECK(connector_toml(h, "\r\n") == "[[connector]]\r\nkind = \"hatch\"\r\nfacing = \"+z\"\r\nat = [1, 1, 4]\r\ntags = [\"up\"]\r\n");

    const std::string text =
        "# head\r\ntags = [\"room\"]\r\n\r\n[[connector]]\r\nkind = \"door2x3\"   # old\r\nfacing = \"+y\"\r\nat = [3, 7, 1]\r\n"
        "size = [2, 1, 3]\r\n\r\n# the chest\r\n[[marker]]\r\ncolor = [255, 127, 0]\r\nprop = \"chest\"\r\n\r\n[[connector]]\r\n"
        "kind = \"hatch\"\r\nfacing = \"+z\"\r\nat = [3, 3, 4]\r\n";
    const std::string out = replace_connectors(text, {h});
    CHECK(out ==
          "# head\r\ntags = [\"room\"]\r\n\r\n# the chest\r\n[[marker]]\r\ncolor = [255, 127, 0]\r\nprop = \"chest\"\r\n\r\n"
          "[[connector]]\r\nkind = \"hatch\"\r\nfacing = \"+z\"\r\nat = [1, 1, 4]\r\ntags = [\"up\"]\r\n");
    CHECK(replace_connectors("tags = []\n", {}) == "tags = []\n");
}

TEST_CASE("structures tool: a connector put on a face, and the check before a save") {
    const sg::Structure& s = fixture("test_set");
    const sg::Piece& room = s.pieces[size_t(s.find_piece("room_a"))];   // 8 x 8 x 5
    sg::Connector c;
    std::string err;
    // the -x wall, clicked near its top corner: 2 across (y) by 3 up (z), moved in to fit
    REQUIRE(connector_on_face(room, {0, 7, 4}, sg::Dir::XNeg, 2, 3, "door2x3", &c, &err));
    CHECK(c.facing == sg::Dir::XNeg);
    CHECK(c.cells == sg::Box{{0, 6, 2}, {1, 8, 5}});
    REQUIRE(connector_on_face(room, {2, 3, 0}, sg::Dir::ZNeg, 1, 1, "hatch", &c, &err));
    CHECK(c.cells == sg::Box{{2, 3, 0}, {3, 4, 1}});
    CHECK_FALSE(connector_on_face(room, {3, 3, 0}, sg::Dir::ZPos, 1, 1, "hatch", &c, &err));   // the floor's top: inside
    CHECK(err.find("outer layer") != std::string::npos);

    std::vector<uint8_t> cub;
    REQUIRE(read_file(kDir + "set_a/room_a.cub", &cub));
    std::string text;
    REQUIRE(read_text(kDir + "set_a/room_a.piece.toml", &text));
    std::vector<sg::Connector> conns = room.connectors;
    REQUIRE(connector_on_face(room, {7, 2, 1}, sg::Dir::XPos, 2, 3, "door2x3", &c, &err));
    conns.push_back(c);
    const std::string edited = replace_connectors(text, conns);
    REQUIRE_MESSAGE(check_sidecar(s, room, cub, edited, &err), err);
    sg::Piece back;
    const sg::PieceContext ctx{&s.def.kinds, &s.def.markers};
    REQUIRE(sg::parse_piece("room_a", cub, edited, ctx, &back, &err));
    CHECK(back.connectors == conns);
    CHECK(back.props == room.props);   // the markers are untouched
    conns.back().kind = "portal";      // not a kind of the structure
    CHECK_FALSE(check_sidecar(s, room, cub, replace_connectors(text, conns), &err));
    CHECK(err.find("portal") != std::string::npos);
}

TEST_CASE("structures tool: file stamps see a changed piece") {
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / "kyubu_structures_stamps";
    fs::remove_all(tmp);
    fs::create_directories(tmp / "pieces");
    const auto write = [](const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; };
    write(tmp / "a.structure.toml", "x");
    write(tmp / "pieces" / "r.cub", "12");
    write(tmp / "pieces" / "r.piece.toml", "t");
    write(tmp / "pieces" / "notes.txt", "n");
    const std::string path = (tmp / "a.structure.toml").string();
    const std::vector<FileStamp> a = watch_stamps(path, {"pieces"});
    CHECK(a.size() == 3);   // the structure, the model and the sidecar; not the notes
    CHECK(watch_stamps(path, {"pieces"}) == a);
    write(tmp / "pieces" / "r.cub", "123");   // another size
    CHECK_FALSE(watch_stamps(path, {"pieces"}) == a);
    const std::vector<FileStamp> b = watch_stamps(path, {"pieces"});
    write(tmp / "pieces" / "s.cub", "1");      // a new piece
    CHECK(watch_stamps(path, {"pieces"}).size() == b.size() + 1);
    CHECK(piece_folder(path, {"pieces"}, "r") == path.substr(0, path.find_last_of("/\\") + 1) + "pieces");
    CHECK(piece_folder(path, {"pieces"}, "q").empty());
    fs::remove_all(tmp);
}
