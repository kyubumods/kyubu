// Creature kinds: the manifest table, the type numbers (the world's id map, a server's table), the traits' detour bodies and what
// stops a mod at load.
#include "doctest.h"

#include <windows.h>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "api.h"
#include "channels.h"
#include "creature_body.h"
#include "creature_kinds.h"
#include "log.h"
#include "rig.h"
#include "loader.h"
#include "manifest.h"
#include "modmanager.h"
#include "net_transport.h"
#include "registry.h"
#include "riding.h"

using namespace kyubu;
namespace fs = std::filesystem;

namespace {

const std::string kHead = "id = \"kmod\"\nname = \"x\"\nversion = \"1.0.0\"\nkyubu = \"^1.7\"\nsides = [\"client\", \"server\"]\n";
const std::string kKind = "[[creature_kind]]\nid = \"dragon\"\nname = \"Dragon\"\nlike = \"dragon\"\nbody = \"b\"\nsize = [10.0, 10.0, 9]\nscale = 0.25\n";

std::string errors_of(const std::string& text) {
    std::vector<std::string> e;
    Manifest::parse(text, "mod.toml", e);
    std::string all;
    for (auto& s : e) all += s + "\n";
    return all;
}

bool has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

uint32_t number(Registries& r, const char* id) {
    uint32_t n = 0;
    return r.lookup(game::kKindRegistry, id, &n) == KY_OK ? n : 0;
}

void add(Registries& r, const std::string& mod, const std::string& kind) {
    REQUIRE(r.add_defined(mod, game::kKindRegistry, mod + ":" + kind, nullptr, 0) == KY_OK);
}

// a load order that is not the id order: b before a
int order_of(const std::string& o) { return o == "b" ? 0 : 1; }

}  // namespace

TEST_CASE("creature kinds: the manifest table") {
    std::vector<std::string> e;
    auto m = Manifest::parse(kHead + "gate = true\n" + kKind, "mod.toml", e);
    REQUIRE(m);
    REQUIRE(m->creature_kinds.size() == 1);
    const CreatureKindDecl& d = m->creature_kinds[0];
    CHECK(d.id == "dragon");
    CHECK(d.name == "Dragon");
    CHECK(d.like == 101);
    CHECK(d.body == "b");
    CHECK(d.size[2] == 9.0f);

    CHECK(has(errors_of(kHead + kKind), "must set gate = true"));
    const std::string gated = kHead + "gate = true\n";
    CHECK(has(errors_of(gated + kKind + kKind), "creature_kind 'dragon': the id is declared twice"));
    auto with = [&](const char* key, const char* value) {
        std::string k = kKind;
        const size_t at = k.find(std::string("\n") + key + " = ") + 1;
        k.replace(at, k.find('\n', at) - at, std::string(key) + " = " + value);
        return errors_of(gated + k);
    };
    CHECK(with("name", "\"123456789012345\"").empty());                          // 15 characters
    CHECK(has(with("name", "\"1234567890123456\""), "expected 1 to 15 characters"));
    CHECK(has(with("name", "\"\""), "expected 1 to 15 characters"));
    CHECK(has(with("like", "\"unicorn\""), "'unicorn' is not a creature type of the game"));
    CHECK(with("like", "\"GREEN_SLIME\"").empty());
    CHECK(has(with("body", "\"\""), "key 'body' is required"));
    CHECK(has(with("size", "[1, 1]"), "key 'size'"));
    CHECK(has(with("size", "[1, 0, 1]"), "key 'size'"));
    CHECK(has(with("id", "\"Big Dragon\""), "key 'id'"));
    CHECK(d.scale == 0.25f);
    CHECK(d.clip.empty());
    CHECK(has(with("scale", "0"), "key 'scale'"));
    CHECK(has(with("scale", "9"), "key 'scale'"));
    CHECK(has(with("scale", "\"big\""), "key 'scale'"));
    CHECK(errors_of(gated + kKind + "clip = \"sleep\"\n").empty());
    CHECK(has(errors_of(gated + kKind + "clip = \"\"\n"), "key 'clip'"));
}

TEST_CASE("creature kinds: numbers from 156, by mod id then kind id") {
    Registries R;
    R.init_builtin();
    add(R, "b", "wolf");
    add(R, "a", "snake");
    add(R, "a", "bat");
    R.freeze(order_of);
    CHECK(number(R, "a:bat") == 156);
    CHECK(number(R, "a:snake") == 157);
    CHECK(number(R, "b:wolf") == 158);
    uint32_t n = 0;
    CHECK(R.add("a", game::kKindRegistry, "a:other", nullptr, 0, &n) != KY_OK);   // only the manifest adds one
}

TEST_CASE("creature kinds: a kind added later, and a kind removed") {
    Registries R;
    R.init_builtin();
    add(R, "b", "one");
    add(R, "b", "two");
    R.freeze(order_of);
    const std::string saved = R.idmap_json();   // b:one 156, b:two 157

    // the next start has a third kind that sorts first: the saved ones keep their numbers
    Registries N;
    N.init_builtin();
    add(N, "a", "new");
    add(N, "b", "one");
    add(N, "b", "two");
    N.freeze(order_of);
    CHECK(number(N, "a:new") == 156);   // before a world is entered
    N.reset_numbers(game::kKindRegistry);
    N.apply_idmap(saved, nullptr);
    CHECK(number(N, "b:one") == 156);
    CHECK(number(N, "b:two") == 157);
    CHECK(number(N, "a:new") == 158);

    // a kind with no mod any more keeps its number reserved, however often the world is entered
    Registries G;
    G.init_builtin();
    add(G, "b", "two");
    add(G, "c", "late");
    G.freeze(order_of);
    std::string map = saved;
    for (int pass = 0; pass < 2; ++pass) {
        CAPTURE(pass);
        G.apply_idmap(map, nullptr);
        CHECK(number(G, "b:two") == 157);
        CHECK(number(G, "c:late") == 158);   // not 156, which b:one holds
        map = G.idmap_json();
        CHECK(has(map, "\"b:one\": 156"));
    }
    // a world without an id map starts from the plain numbering, with nothing reserved
    G.reset_numbers(game::kKindRegistry);
    CHECK(number(G, "b:two") == 156);
    CHECK(number(G, "c:late") == 157);
    CHECK_FALSE(has(G.idmap_json(), "b:one"));
}

TEST_CASE("creature kinds: no number left") {
    Registries R;
    R.init_builtin();
    for (int i = 0; i < 101; ++i) add(R, "a", fmt("k%03d", i));
    R.freeze(order_of);
    CHECK(number(R, "a:k000") == 156);
    CHECK(number(R, "a:k099") == 255);
    uint32_t n = 0;
    CHECK(R.lookup(game::kKindRegistry, "a:k100", &n) == KY_E_NOT_FOUND);   // left out: its mod is refused

    // a world whose map already holds all 100: a new kind has no number there, and the map does not gain it
    const std::string full = R.idmap_json();
    Registries N;
    N.init_builtin();
    add(N, "z", "extra");
    N.freeze(order_of);
    N.reset_numbers(game::kKindRegistry);
    N.apply_idmap(full, nullptr);
    CHECK(number(N, "z:extra") == 0);
    CHECK_FALSE(has(N.idmap_json(), "z:extra"));

    // a number no kind can have is not taken over
    Registries M;
    M.init_builtin();
    add(M, "a", "x");
    add(M, "a", "y");
    M.freeze(order_of);
    M.apply_idmap(R"({"registries":{"kyubu:creature_kinds":{"a:x":101,"a:y":156}}})", nullptr);
    CHECK(number(M, "a:y") == 156);
    CHECK(number(M, "a:x") == 157);
}

namespace {

// The singleton's registries put aside for fresh ones, a mods folder of the test's, and the loader put back afterwards.
struct Boot {
    Loader& l = L();
    const std::string saved_mods = l.mods_dir, saved_kyubu = l.kyubu_dir;
    const KyubuHost saved_host = l.host.host;
    const KyubuHostMode saved_mode = l.mode;
    Registries::State saved = Registries::get().swap_for_tests({});
    std::string dir;
    Boot() {
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        const fs::path p = fs::path(tmp) / ("kyubu-kinds-" + std::to_string(GetCurrentProcessId()));
        std::error_code ec;
        fs::remove_all(p, ec);
        fs::create_directories(p / "mods");
        dir = narrow(p.wstring());
        l.mods_dir = dir + "/mods";
        l.kyubu_dir = dir + "/kyubu";
        l.host.host = KY_HOST_SERVER;
        Registries::get().init_builtin();
        game::creature_kinds_clear();
        game::creature_body_forget_named();
    }
    ~Boot() {
        game::creature_kinds_clear();
        game::remove_creature_kind_hooks();
        l.mods_dir = dir + "/none";
        ModManager::get().discover_and_resolve();   // leave no mods behind for other tests
        l.mods_dir = saved_mods;
        l.kyubu_dir = saved_kyubu;
        l.host.host = saved_host;
        l.mode = saved_mode;
        Registries::get().swap_for_tests(std::move(saved));
    }
    void add_mod(const std::string& id, const std::string& more) {
        fs::create_directories(fs::path(widen(dir + "/mods/" + id)));
        write_text(dir + "/mods/" + id + "/mod.toml",
                   "id = \"" + id + "\"\nname = \"x\"\nversion = \"1.0.0\"\nkyubu = \"^1.7\"\nsides = [\"client\", \"server\"]\n" + more);
    }
    void load() {
        ModManager::get().discover_and_resolve();
        ModManager::get().load_native();
    }
    // The mod's register phase: a model, and the body "b" of the rig `rig` with `model` for every piece.
    KyubuResult body(const std::string& id, const std::string& rig, const std::string& model, std::string* why,
                     const std::vector<KyubuBodyClip>& clips = {}) {
        Mod* m = ModManager::get().find(id);
        Registries::get().add(id, "kyubu:models", id + ":piece", "piece.cub", 9, nullptr);
        kanimator::RigLoad parsed = kanimator::parse_rig(rig, "test.rig.toml");
        std::vector<std::string> nodes;
        for (const kanimator::Node& n : parsed.rig.nodes)
            if (n.model.kind != kanimator::Model::Kind::None) nodes.push_back(n.name);
        std::vector<KyubuBodyPiece> pieces;
        std::vector<const char*> models;
        for (const std::string& n : nodes) {
            pieces.push_back({n.c_str(), 0});
            models.push_back(model.c_str());
        }
        KyubuBodyDesc d = {};
        d.size = sizeof d;
        d.name = "b";
        d.rig_text = rig.c_str();
        d.piece_count = (uint32_t)pieces.size();
        d.pieces = pieces.data();
        d.piece_models = models.empty() ? nullptr : models.data();
        d.clip_count = (uint32_t)clips.size();
        d.clips = clips.empty() ? nullptr : clips.data();
        KyubuBody out = 0;
        char buf[512] = {};
        const KyubuResult r = api_table()->body_define(m->handle(KY_SIDE_SERVER), &d, &out, buf, sizeof buf);
        if (why) *why = buf;
        return r;
    }
    bool freeze_and_resolve() {
        game::creature_kinds_declare();
        Registries::get().freeze([](const std::string& o) { return ModManager::get().order_of(o); });
        return game::creature_kinds_resolve();
    }
};

std::string dragon_rig() {
    std::ifstream f(KYUBU_SOURCE_DIR "/tests/fixtures/rig/dragon.rig.toml", std::ios::binary);
    REQUIRE(f.good());
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

const std::string kGatedKind = "gate = true\n[[creature_kind]]\nid = \"thing\"\nname = \"Thing\"\nbody = \"b\"\nsize = [1, 1, 2]\nscale = 0.5\n";

const char* kNod = "duration = 500\nend = \"loop\"\n\n[[track]]\npart = \"head\"\nchannel = \"rot\"\nmode = \"add\"\n"
                   "keys = [ { t = 0.0, v = [0, 0, 0] }, { t = 1.0, v = [10, 0, 0] } ]\n";

// The game's draw calls, counted. Every slot holds the same stand-in model of 4 x 4 x 4 voxels.
struct Drawn {
    static inline int draws = 0, out_of_sight = 0, bursts = 0;
    static inline std::vector<uint32_t> slots;
    static inline uint8_t model[0x60] = {};
    static void* model_at(uint32_t slot) {
        slots.push_back(slot);
        return model;
    }
    static void __fastcall colour(void*, void*, const float*) {}
    static void __fastcall matrices(void*, void*, const float* w, const float*, const float*) {
        if (w[14] < -50000.0f) ++out_of_sight;
    }
    static void __fastcall draw(void*, void*) { ++draws; }
    static void __fastcall burst(void*, void*, void*, const float*, const float*, const float*, float, float, float, const float*, int) { ++bursts; }

    Drawn() {
        draws = out_of_sight = bursts = 0;
        slots.clear();
        const int32_t four = 4;
        for (int k = 0; k < 3; ++k) std::memcpy(model + 0x44 + 4 * k, &four, 4);
        const game::BodyGameCalls calls = {model_at, colour, matrices, draw, burst};
        game::creature_body_set_game_for_test(&calls);
    }
    ~Drawn() {
        game::creature_body_set_game_for_test(nullptr);
        game::creature_body_world_exit();
    }
};

// A creature in memory, run through the draw hooks as the game would: the draw site, then the end of draw_creature.
struct Beast {
    std::vector<uint8_t> room = std::vector<uint8_t>(sizeof(cube_Creature), 0);
    cube_Creature* c = reinterpret_cast<cube_Creature*>(room.data());
    uint32_t stack[16] = {}, record[1] = {}, frame[8] = {};
    float view[16] = {}, proj[16] = {}, white[4] = {1, 1, 1, 1};

    Beast(uint64_t id, uint32_t type) {
        c->id = id;
        c->data.entity_type = type;
        c->data.hp = 10;
        record[0] = (uint32_t)(uintptr_t)c;
        frame[2] = (uint32_t)(uintptr_t)this;   // the shader: only handed on
        frame[3] = (uint32_t)(uintptr_t)view;
        frame[4] = (uint32_t)(uintptr_t)proj;
        frame[7] = (uint32_t)(uintptr_t)white;
    }
    void draw() {
        stack[8] = 0;
        KyubuCpuContext ctx = {};
        ctx.esi = (uint32_t)(uintptr_t)c;
        ctx.esp = (uint32_t)(uintptr_t)stack;
        game::body_on_draw_site(&ctx);
        ctx = {};
        ctx.edi = (uint32_t)(uintptr_t)record;
        ctx.ebp = (uint32_t)(uintptr_t)frame;
        game::body_on_draw_end(&ctx);
    }
    bool hidden() const { return stack[8] == 0xFFFFFFFFu; }
    void die() {
        c->data.hp = 0;
        room[0x1D10] = 1;   // the game's draw flag
        KyubuCpuContext ctx = {};
        ctx.esi = (uint32_t)(uintptr_t)c;
        game::body_on_death_site(&ctx);
    }
};

uint32_t model_slot(const char* id) {
    uint32_t n = 0;
    REQUIRE(Registries::get().lookup("kyubu:models", id, &n) == KY_OK);
    return n;
}

}  // namespace

TEST_CASE("creature kinds: the body is bound at world enter and worn from the first draw") {
    Boot b;
    b.add_mod("kb", kGatedKind);
    b.load();
    const std::string rig = dragon_rig();
    std::string why;
    REQUIRE_MESSAGE(b.body("kb", rig, "kb:piece", &why) == KY_OK, why);
    REQUIRE_FALSE(b.freeze_and_resolve());
    b.l.host.host = KY_HOST_CLIENT;
    Drawn game_calls;
    const uint32_t first_slot = model_slot("kb:piece");

    game::creature_body_world_enter();
    CHECK_FALSE(Drawn::slots.empty());   // bound here, before any creature
    Beast beast(900, 156);
    beast.draw();
    CHECK(beast.hidden());
    CHECK(Drawn::out_of_sight == 1);     // one model in the body: drawn once far below
    const int pieces = Drawn::draws - 1;
    CHECK(pieces == 26);                 // and the body, on this same first draw
    game::BodyPeek p;
    REQUIRE(game::creature_body_peek(900, &p));
    CHECK(p.scale == 0.5f);
    CHECK(p.clip == -1);                 // no clips: the rest pose
    CHECK(p.slot == first_slot);
    Drawn::draws = 0;
    beast.draw();
    CHECK(Drawn::draws == pieces);
    CHECK(Drawn::out_of_sight == 1);     // warmed once a world

    // another world numbers the model differently
    game::creature_body_world_exit();
    Registries::get().apply_idmap(R"({"registries":{"kyubu:models":{"kb:piece":2900}}})", nullptr);
    REQUIRE(model_slot("kb:piece") == 2900);
    game::creature_body_world_enter();
    beast.draw();
    REQUIRE(game::creature_body_peek(900, &p));
    CHECK(p.slot == 2900);

    // a body not bound at world enter is bound at its first use
    game::creature_body_world_exit();
    Drawn::draws = 0;
    beast.draw();
    CHECK(Drawn::draws == pieces);

    // a vanilla creature, and a type no mod has here, wear nothing and the game's draw is left alone
    for (uint32_t type : {101u, 200u}) {
        CAPTURE(type);
        Beast other(901, type);
        Drawn::draws = 0;
        other.draw();
        CHECK_FALSE(other.hidden());
        CHECK(Drawn::draws == 0);
        CHECK_FALSE(game::creature_has_body(901));
    }

    // the same creature becomes another type: the kind's body goes with the kind
    beast.c->data.entity_type = 19;
    beast.draw();
    CHECK_FALSE(game::creature_has_body(900));
    CHECK_FALSE(beast.hidden());

    // dead: burst once, not drawn; back with hp: drawn again
    beast.c->data.entity_type = 156;
    beast.draw();
    beast.die();
    CHECK(Drawn::bursts == pieces);
    Drawn::draws = 0;
    beast.draw();
    CHECK(Drawn::draws == 0);
    beast.c->data.hp = 10;
    beast.draw();
    CHECK(Drawn::draws == pieces);
}

TEST_CASE("creature kinds: the clip a kind's body plays before the mod plays one") {
    const std::vector<KyubuBodyClip> clips = {{"walk", kNod}, {"idle", kNod}, {"sleep", kNod}};
    struct Case {
        const char* manifest;
        std::vector<KyubuBodyClip> clips;
        int want;
    };
    const Case cases[] = {{"clip = \"sleep\"\n", clips, 2},
                          {"", clips, 1},                         // "idle" when the body has it
                          {"", {{"walk", kNod}}, 0}};             // else the first
    for (const Case& cs : cases) {
        CAPTURE(cs.want);
        Boot b;
        b.add_mod("kb", kGatedKind + cs.manifest);
        b.load();
        std::string why;
        REQUIRE_MESSAGE(b.body("kb", dragon_rig(), "kb:piece", &why, cs.clips) == KY_OK, why);
        REQUIRE_FALSE(b.freeze_and_resolve());
        b.l.host.host = KY_HOST_CLIENT;
        Drawn game_calls;
        game::creature_body_world_enter();
        Beast beast(900, 156);
        beast.draw();
        game::BodyPeek p;
        REQUIRE(game::creature_body_peek(900, &p));
        CHECK(p.clip == cs.want);
        CHECK(p.loop);
    }

    // a clip the body does not have stops the mod
    Boot b;
    b.add_mod("kb", kGatedKind + "clip = \"fly\"\n");
    b.load();
    std::string why;
    REQUIRE(b.body("kb", dragon_rig(), "kb:piece", &why, clips) == KY_OK);
    CHECK(b.freeze_and_resolve());
    Mod* bad = ModManager::get().find("kb");
    CHECK(bad->state == ModState::Failed);
    CHECK_MESSAGE(has(bad->reason, "its body 'b' has no clip 'fly'"), bad->reason);
}


TEST_CASE("creature kinds: two mods load, each kind with a number of its own") {
    Boot b;
    b.add_mod("kb", kGatedKind);
    b.add_mod("ka", kGatedKind);
    b.load();
    const std::string rig = dragon_rig();
    std::string why;
    REQUIRE_MESSAGE(b.body("ka", rig, "ka:piece", &why) == KY_OK, why);   // a server defines a body by ids
    REQUIRE(b.body("kb", rig, "kb:piece", &why) == KY_OK);
    CHECK_FALSE(b.freeze_and_resolve());
    const auto all = game::creature_kind_all();
    REQUIRE(all.size() == 2);
    CHECK(all[0].id == "ka:thing");
    CHECK(all[0].number == 156);
    CHECK(all[1].id == "kb:thing");
    CHECK(all[1].number == 157);

    KyubuCreatureKind k = {};
    k.size = sizeof k;
    const KyubuModHandle h = ModManager::get().find("ka")->handle(KY_SIDE_SERVER);
    REQUIRE(api_table()->creature_kind_list(h, 1, &k) == KY_OK);
    CHECK(std::string(k.id) == "kb:thing");
    CHECK(k.number == 157);
    CHECK(k.like == -1);
    CHECK(k.box[2] == 2.0f);
    CHECK(api_table()->creature_kind_list(h, 2, &k) == KY_E_NOT_FOUND);
}

TEST_CASE("creature kinds: a mod whose kind cannot load is refused") {
    Boot b;
    b.add_mod("kok", kGatedKind);
    b.add_mod("kbad", kGatedKind);
    b.add_mod("kdep", "[dependencies]\nkbad = \"*\"\n");
    b.load();
    const std::string rig = dragon_rig();
    std::string why;
    REQUIRE(b.body("kok", rig, "kok:piece", &why) == KY_OK);
    const char* reason = nullptr;
    SUBCASE("its rig does not parse") {
        CHECK(b.body("kbad", "", "kbad:piece", &why) == KY_E_INVALID_ARG);
        reason = "its body 'b' was refused: ";
    }
    SUBCASE("a model id of its body is not registered") {
        CHECK(b.body("kbad", rig, "kbad:nothing", &why) == KY_OK);   // before the freeze the id may still come
        reason = "the model id kbad:nothing is not registered";
    }
    SUBCASE("it defines no body of that name") { reason = "its body 'b' was not defined"; }
    CHECK(b.freeze_and_resolve());
    Mod* bad = ModManager::get().find("kbad");
    CHECK(bad->state == ModState::Failed);
    CHECK_MESSAGE(has(bad->reason, reason), bad->reason);
    CHECK(ModManager::get().find("kdep")->state == ModState::Failed);   // it needs the refused mod
    CHECK(ModManager::get().find("kok")->state == ModState::Loaded);
    CHECK_FALSE(game::creature_kind_find("kbad:thing", nullptr));
    CHECK(game::creature_kind_find("kok:thing", nullptr));
    CHECK_FALSE(has(Registries::get().idmap_json(), "kbad:thing"));
    // the join gate is set from the loaded mods, so the refused one is not in it
    for (Mod* m : ModManager::get().ordered()) CHECK(m->id != "kbad");
}

TEST_CASE("creature kinds: a mod whose kind finds every number used is refused") {
    Boot b;
    std::string many = "gate = true\n";
    for (int i = 0; i < 100; ++i)
        many += fmt("[[creature_kind]]\nid = \"k%03d\"\nname = \"K\"\nbody = \"b\"\nsize = [1, 1, 2]\nscale = 0.5\n", i);
    b.add_mod("ka", many);          // takes all 100
    b.add_mod("kz", kGatedKind);    // sorts after it: nothing left
    b.load();
    std::string why;
    REQUIRE_MESSAGE(b.body("ka", dragon_rig(), "ka:piece", &why) == KY_OK, why);
    REQUIRE(b.body("kz", dragon_rig(), "kz:piece", &why) == KY_OK);
    CHECK(b.freeze_and_resolve());
    Mod* late = ModManager::get().find("kz");
    CHECK(late->state == ModState::Failed);
    CHECK_MESSAGE(has(late->reason, "no free creature type number"), late->reason);
    CHECK(ModManager::get().find("ka")->state == ModState::Loaded);
    CHECK_FALSE(game::creature_kind_find("kz:thing", nullptr));
}

TEST_CASE("creature kinds: a server's numbers go to a player first, and the client takes them") {
    Boot b;
    b.add_mod("ka", kGatedKind);
    b.add_mod("kb", kGatedKind);
    b.load();
    std::string why;
    REQUIRE(b.body("ka", dragon_rig(), "ka:piece", &why) == KY_OK);
    REQUIRE(b.body("kb", dragon_rig(), "kb:piece", &why) == KY_OK);
    REQUIRE_FALSE(b.freeze_and_resolve());
    // this server's world numbered them the other way round
    Registries::get().apply_idmap(R"({"registries":{"kyubu:creature_kinds":{"kb:thing":156,"ka:thing":157}}})", nullptr);
    game::creature_kinds_renumbered();

    NetTransport& net = NetTransport::get();
    net.reset();
    net.set_installed(true);
    net.force_gate_for_tests(0x4B4C0001);
    std::vector<std::vector<uint8_t>> sent;
    const auto write = [&](const uint8_t* p, size_t n) {
        sent.emplace_back(p, p + n);
        return true;
    };
    net.pass(2, 77, write);
    net.pass(2, 77, write);   // once a connection
    REQUIRE(sent.size() == 1);
    const std::vector<uint8_t> table = game::creature_kinds_table();
    CHECK(std::string(table.begin(), table.end()) == "ka:thing=157\nkb:thing=156\n");
    CHECK(sent[0] == encode_frame(game::kKindChannel, table.data(), (uint32_t)table.size()));

    // the client's side: its own numbering until the table is pumped
    b.l.host.host = KY_HOST_CLIENT;
    game::creature_kinds_reset_numbers();
    game::CreatureKind k;
    REQUIRE(game::creature_kind_find("ka:thing", &k));
    CHECK(k.number == 156);
    Channels::get().deliver(KY_SIDE_CLIENT, game::kKindChannel, KY_CONN_SERVER, table);
    Channels::get().pump(KY_SIDE_CLIENT);
    REQUIRE(game::creature_kind_find("ka:thing", &k));
    CHECK(k.number == 157);
    REQUIRE(game::creature_kind_by_number(156, &k));
    CHECK(k.id == "kb:thing");
    // a table that does not name a kind leaves it without a number; nonsense is ignored
    const std::string partial = "kb:thing=200\nka:thing=abc\n=5\nzz";
    game::creature_kinds_apply_table(std::vector<uint8_t>(partial.begin(), partial.end()));
    REQUIRE(game::creature_kind_find("ka:thing", &k));
    CHECK(k.number == 0);
    CHECK(game::creature_kind_by_number(200, &k));

    net.reset();
    net.set_installed(false);
    net.force_gate_for_tests(-1);
}

namespace {

// The game's boss test (is_giant_creature reads the type alone): the types it answers yes to.
bool CW_FASTCALL game_giant(cube_Creature* c) {
    for (uint32_t t : {101u, 107u, 108u, 109u, 114u, 115u, 116u, 117u, 118u, 119u})
        if (c->data.entity_type == t) return true;
    return false;
}

bool CW_CDECL game_pet_race(int32_t race) { return race == 101; }   // in short: one ridable type

int32_t g_seat_race = -1;
cube_FloatVector3* CW_CDECL game_seat(cube_FloatVector3* out, int32_t race) {
    g_seat_race = race;
    return out;
}

std::vector<uint32_t> g_allocs;
void* CW_CDECL game_new(uint32_t size) {
    g_allocs.push_back(size);
    return std::calloc(1, size);
}

game::CreatureKind kind(const char* id, uint32_t number, int32_t like, const char* name) {
    game::CreatureKind k;
    k.id = id;
    k.mod = "t";
    k.name = name;
    k.like = like;
    k.number = number;
    k.size[0] = 10, k.size[1] = 11, k.size[2] = 9;
    return k;
}

}  // namespace

namespace {
std::vector<uint32_t> g_look_types;
// The game's appearance switch for a Dragon, in short: a part model, and the flags quadruped, flying, bite and unarmored.
void __cdecl game_look(uint32_t* type, cube_AppearanceData* look, const void*) {
    g_look_types.push_back(*type);
    look->head_model = 7;
    look->flags |= 0x01 | 0x02 | 0x10 | 0x20;
}
}  // namespace

TEST_CASE("creature kinds: traits of a vanilla race are taken by name") {
    game::creature_kinds_clear();
    game::creature_kind_add_for_test(kind("t:boss", 156, 101, "Dragon"));
    game::creature_kind_add_for_test(kind("t:plain", 157, -1, "Great Serpent"));
    std::vector<uint8_t> room(sizeof(cube_Creature), 0);
    cube_Creature* c = reinterpret_cast<cube_Creature*>(room.data());
    auto giant = [&](uint32_t type) {
        c->data.entity_type = type;
        const bool r = game::creature_kind_is_giant(game_giant, c);
        CHECK(c->data.entity_type == type);   // the creature is not touched
        return r;
    };
    CHECK(giant(156));          // like a Dragon: x20 kill XP and the rest of the boss rule
    CHECK_FALSE(giant(157));    // no `like`: the default
    CHECK(giant(101));          // the game's own types answer as before
    CHECK_FALSE(giant(37));
    CHECK_FALSE(giant(200));    // no kind's number
    CHECK(game::creature_kind_like(156) == 101);
    CHECK(game::creature_kind_like(157) == -1);
    CHECK(game::creature_kind_like(101) == -1);

    // ridable as the type it is like; without `like` only a mod's ride rule says so (none here)
    CHECK(game::ride_test(game_pet_race, 156));
    CHECK_FALSE(game::ride_test(game_pet_race, 157));
    CHECK(game::ride_test(game_pet_race, 101));
    CHECK_FALSE(game::ride_test(game_pet_race, 37));

    cube_FloatVector3 seat = {};
    game::creature_kind_rider_offset(game_seat, &seat, 156);
    CHECK(g_seat_race == 101);
    game::creature_kind_rider_offset(game_seat, &seat, 157);
    CHECK(g_seat_race == 157);

    // the name key: inside the string up to 7 characters, a block of the game's allocator beyond
    std_wstring s = {};
    g_allocs.clear();
    REQUIRE(game::creature_kind_key(game_new, &s, 156) == &s);
    CHECK(std::wstring(s.bx.buf, s.size) == L"Dragon");
    CHECK(s.capacity == 7);
    CHECK(g_allocs.empty());
    std_wstring l = {};
    REQUIRE(game::creature_kind_key(game_new, &l, 157) == &l);
    CHECK(std::wstring(l.bx.ptr, l.size) == L"Great Serpent");
    CHECK(l.capacity == 13);
    CHECK(g_allocs == std::vector<uint32_t>{28});
    std::free(l.bx.ptr);
    CHECK(game::creature_kind_key(game_new, &s, 101) == nullptr);   // the game builds its own
    CHECK(std::wstring(s.bx.buf, s.size) == L"Dragon");

    // a companion the game rebuilt: the kind's box; no name of its own, so its plate is a type's, as any pet's
    std::memset(room.data(), 0, room.size());
    c->data.entity_type = 156;
    g_look_types.clear();
    game::creature_kind_fit(game_look, c);
    CHECK(c->data.appearance.scale.y == 11.0f);
    CHECK(c->data.name[0] == 0);
    // with `like`, the combat flags of that type and nothing else of its look
    CHECK(g_look_types == std::vector<uint32_t>{101});
    CHECK(c->data.appearance.flags == 0x30);
    CHECK(c->data.appearance.head_model == 0);
    CHECK(c->data.entity_type == 156);
    std::strcpy(c->data.name, "Rex");
    game::creature_kind_fit(game_look, c);
    CHECK(std::string(c->data.name) == "Rex");
    CHECK(c->data.appearance.flags == 0x30);
    std::memset(room.data(), 0, room.size());
    c->data.entity_type = 157;   // no `like`: no flags
    g_look_types.clear();
    game::creature_kind_fit(game_look, c);
    CHECK(c->data.appearance.flags == 0);
    CHECK(g_look_types.empty());
    std::memset(room.data(), 0, room.size());
    c->data.entity_type = 101;
    game::creature_kind_fit(game_look, c);
    CHECK(c->data.appearance.scale.x == 0.0f);   // the game's own types are left alone
    CHECK(g_look_types.empty());
    game::creature_kinds_clear();
}
