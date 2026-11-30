// World options : scope = "world", the files beside a world's save, the value in
// use, the console, joined games and the calls for screen mods.
#include "doctest.h"

#include <float.h>
#include <filesystem>

#include "api.h"
#include "channels.h"
#include "console.h"
#include "events.h"
#include "loader.h"
#include "log.h"
#include "manage.h"
#include "modconfig.h"
#include "modmanager.h"
#include "net_transport.h"
#include "worldopts.h"

using namespace kyubu;
namespace fs = std::filesystem;

namespace {

std::string text_of(const std::string& path) {
    auto d = read_file(path);
    return d ? std::string(d->begin(), d->end()) : std::string();
}

fs::path P(const std::string& utf8) { return fs::path(widen(utf8)); }

std::string log_since(uint64_t seq) {
    std::string all;
    for (auto& l : Log::get().since(seq)) all += l.text + "\n";
    return all;
}

const char* kDemoDecl = R"([options.debug]
type = "bool"
default = false
description = "A player's option."

[options.altered]
type = "bool"
default = false
scope = "world"
label = "Altered"
description = "A world option."

[options.mode]
type = "string"
default = "fire"
choices = ["fire", "ice"]
scope = "world"
)";

const char* kOnlyDecl = R"([options.hard]
type = "bool"
default = false
scope = "world"
)";

// A game folder with two mods, loaded as at start: wo_demo (a player option and two world options) and wo_only (one
// world option). Puts the loader back afterwards.
struct Game {
    Loader& l = L();
    std::string saved_game, saved_kyubu, saved_mods, dir;
    KyubuHost saved_host = l.host.host;
    KyubuHostMode saved_mode = l.mode;
    KyubuPhase saved_phase = l.phase.load();
    std::vector<std::string> changed;   // "<mod>.<key>=<value>" as config.changed's handler reads it
    KyubuId sub = 0;

    Game() {
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        fs::path p = fs::path(tmp) / (std::string("kyubu-worldopts-") + std::to_string(GetCurrentProcessId()));
        std::error_code ec;
        fs::remove_all(p, ec);
        fs::create_directories(p);
        dir = narrow(p.wstring());
        saved_game = l.game_dir;
        saved_kyubu = l.kyubu_dir;
        saved_mods = l.mods_dir;
        l.game_dir = dir;
        l.kyubu_dir = dir + "/kyubu";
        l.mods_dir = dir + "/mods";
        l.host.host = KY_HOST_CLIENT;
        l.mode = KY_MODE_MENU_OR_SINGLEPLAYER;
        l.phase = KY_PHASE_PREINIT;
        fs::create_directories(P(dir + "/Save"));
        add_mod("wo_demo", kDemoDecl);
        add_mod("wo_only", kOnlyDecl);
        world_options_reset_for_tests();
        load();
        l.phase = KY_PHASE_GAMEREADY;
        sub = Events::get().subscribe_internal("config.changed", KY_SIDE_CLIENT, 0, [this](KyubuEvent* ev) {
            auto d = (KyubuConfigChangedData*)ev->data;
            OptValue v;
            config_get(mod(d->mod), d->key, std::nullopt, &v, nullptr);
            changed.push_back(std::string(d->mod) + "." + d->key + "=" + format_value(v));
        });
    }
    ~Game() {
        Events::get().unsubscribe(nullptr, sub);
        config_pump();
        world_options_reset_for_tests();
        NetTransport::get().reset();
        NetTransport::get().set_installed(false);
        NetTransport::get().force_gate_for_tests(-1);
        l.mods_dir = dir + "/none";
        ModManager::get().discover_and_resolve();   // leave no mods behind for other tests
        l.game_dir = saved_game;
        l.kyubu_dir = saved_kyubu;
        l.mods_dir = saved_mods;
        l.host.host = saved_host;
        l.mode = saved_mode;
        l.phase = saved_phase;
    }
    void add_mod(const std::string& id, const char* decl) {
        const std::string at = dir + "/mods/" + id;
        fs::create_directories(P(at));
        write_text(at + "/mod.toml", "id = \"" + id + "\"\nname = \"" + id + "\"\nversion = \"1.0.0\"\nkyubu = \"^1.6\"\n"
                                     "sides = [\"client\", \"server\"]\ndescription = \"Fixture.\"\n");
        write_text(at + "/config.toml", decl);
    }
    void load() {
        ModManager::get().discover_and_resolve();
        ModManager::get().load_native();
    }
    Mod* mod(const std::string& id) { return ModManager::get().find(id); }
    std::string value(const std::string& id, const std::string& key) {
        OptValue v;
        REQUIRE(config_get(mod(id), key, std::nullopt, &v, nullptr) == KY_OK);
        return format_value(v);
    }
    std::string file(const std::string& world, const std::string& id) const {
        return dir + "/Save/world_" + world + ".kyubu-options/" + id + ".toml";
    }
    void put_file(const std::string& world, const std::string& id, const std::string& text) {
        fs::create_directories(P(dir + "/Save/world_" + world + ".kyubu-options"));
        write_text(file(world, id), text);
    }
    std::vector<std::string> pump() {
        changed.clear();
        config_pump();
        std::sort(changed.begin(), changed.end());
        return changed;
    }
    std::string console(const std::string& line) {
        register_builtin_commands();
        std::string out;
        Console::get().execute(line, [&](const std::string& s) { out += s + "\n"; });
        return out;
    }
};

using Lines = std::vector<std::string>;

}  // namespace

TEST_CASE("world-options: scope is parsed and checked") {
    std::vector<std::string> errors;
    auto decls = parse_config_decl(kDemoDecl, "config.toml", errors);
    REQUIRE(decls);
    CHECK_FALSE((*decls)[0].world);
    CHECK((*decls)[1].world);
    CHECK((*decls)[2].world);
    for (const char* bad : {"[options.a]\ntype = \"bool\"\ndefault = false\nscope = \"server\"\n",
                            "[options.a]\ntype = \"bool\"\ndefault = false\nscope = true\n"}) {
        errors.clear();
        CHECK_FALSE(parse_config_decl(bad, "config.toml", errors));
        REQUIRE(errors.size() == 1);
        CHECK(errors[0].find("options.a.scope': expected \"world\"") != std::string::npos);
    }
}

TEST_CASE("world-options: a world option is not a player setting") {
    Game g;
    const std::string player = g.l.kyubu_dir + "/config/wo_demo.toml";
    CHECK(text_of(player).find("debug = false") != std::string::npos);
    CHECK(text_of(player).find("altered") == std::string::npos);
    CHECK(text_of(player).find("mode") == std::string::npos);
    CHECK_FALSE(file_exists(g.l.kyubu_dir + "/config/wo_only.toml"));   // world options only: no player's file

    CHECK(manage_option_count("wo_demo") == 1);
    CHECK(manage_option_count("wo_only") == 0);
    KyubuOptionInfo info{};
    REQUIRE(manage_option_get("wo_demo", 0, &info) == KY_OK);
    CHECK(std::string(info.key) == "debug");
    CHECK(manage_option_get("wo_demo", 1, &info) == KY_E_NOT_FOUND);
    CHECK(manage_option_set("wo_demo", "altered", "true") == KY_E_NOT_FOUND);
    CHECK(manage_option_check("wo_demo", "altered", "true") == KY_E_NOT_FOUND);

    write_text(player, "debug = false\naltered = true\n");
    const uint64_t seq = Log::get().sequence();
    g.load();
    CHECK(log_since(seq).find("kyubu/config/wo_demo.toml: altered is a world option of wo_demo: the value here is ignored") !=
          std::string::npos);
    CHECK(g.value("wo_demo", "altered") == "false");
}

TEST_CASE("world-options: stored with the world and read while it is loaded") {
    Game g;
    CHECK(g.value("wo_demo", "altered") == "false");
    world_options_enter("alpha", true);
    CHECK(text_of(g.file("alpha", "wo_demo")).find("\naltered = false\n") != std::string::npos);
    CHECK(text_of(g.file("alpha", "wo_demo")).find("\nmode = \"fire\"\n") != std::string::npos);
    CHECK(text_of(g.file("alpha", "wo_demo")).find("debug") == std::string::npos);
    CHECK(text_of(g.file("alpha", "wo_only")).find("\nhard = false\n") != std::string::npos);
    CHECK(g.pump().empty());   // the defaults are what the mods already read
    world_options_exit();

    g.put_file("beta", "wo_demo", "altered = true\n");
    world_options_enter("beta", false);
    CHECK(g.value("wo_demo", "altered") == "true");   // before any event is delivered: lifecycle.world_enter reads it
    CHECK(text_of(g.file("beta", "wo_demo")).find("mode = \"fire\"") != std::string::npos);   // the missing option is added
    CHECK(g.pump() == Lines{"wo_demo.altered=true"});
    // re-reading the player's file leaves the world's value
    config_reload(g.mod("wo_demo"));
    CHECK(g.value("wo_demo", "altered") == "true");
    // so does reading the mod's declaration again (reload)
    std::string why;
    REQUIRE(config_attach(g.mod("wo_demo"), g.l.kyubu_dir + "/config", &why));
    CHECK(g.value("wo_demo", "altered") == "true");
    g.pump();
    world_options_exit();
    CHECK(g.value("wo_demo", "altered") == "false");
    CHECK(g.pump() == Lines{"wo_demo.altered=false"});
}

TEST_CASE("world-options: a broken file or a bad value gives the default") {
    Game g;
    g.put_file("alpha", "wo_demo", "altered = tru\n");
    g.put_file("alpha", "wo_only", "hard = 3\n");
    const uint64_t seq = Log::get().sequence();
    world_options_enter("alpha", false);
    const std::string log = log_since(seq);
    CHECK(g.value("wo_demo", "altered") == "false");
    CHECK(g.value("wo_only", "hard") == "false");
    CHECK(text_of(g.file("alpha", "wo_demo")) == "altered = tru\n");
    CHECK(log.find("every option of wo_demo uses its default") != std::string::npos);
    CHECK(log.find("hard = 3 is not allowed (true or false)") != std::string::npos);
}

TEST_CASE("world-options: the console changes the loaded world, for its next load") {
    Game g;
    std::string err;
    CHECK(config_set_text(g.mod("wo_demo"), "altered", "true", &err) == KY_E_REFUSED);
    CHECK(err.find("load one first") != std::string::npos);
    CHECK(g.console("config wo_demo altered true").find("load one first") != std::string::npos);
    CHECK(g.console("config wo_demo").find("  altered = false  (world option, default false; no world is loaded)") != std::string::npos);
    CHECK(g.console("config").find("(in each world's folder)") != std::string::npos);

    world_options_enter("alpha", true);
    CHECK(g.console("config wo_demo altered true") ==
          "wo_demo: altered = true stored for this world; it applies at the next load (now false)\n");
    CHECK(g.value("wo_demo", "altered") == "false");
    CHECK(g.pump().empty());
    CHECK(text_of(g.file("alpha", "wo_demo")).find("\naltered = true\n") != std::string::npos);
    CHECK(g.console("config wo_demo").find("  altered = false  (world option, default false; stored for this world: true)") !=
          std::string::npos);
    CHECK(g.console("config wo_demo mode water").find("not allowed") != std::string::npos);
    world_options_exit();
    world_options_enter("alpha", false);
    CHECK(g.value("wo_demo", "altered") == "true");

    world_options_exit();
    world_options_join();
    CHECK(config_set_text(g.mod("wo_demo"), "altered", "true", &err) == KY_E_REFUSED);
    CHECK(err.find("the server decides") != std::string::npos);
}

TEST_CASE("world-options: a new world starts fresh, with what a screen stored for it") {
    Game g;
    const std::string db = g.dir + "/Save/world_alpha.db";
    g.put_file("alpha", "wo_demo", "altered = true\nmode = \"ice\"\n");   // left by a deleted world of that name
    world_options_enter("alpha", true);
    CHECK(g.value("wo_demo", "altered") == "false");
    CHECK(g.value("wo_demo", "mode") == "\"fire\"");
    CHECK(file_exists(g.file("alpha", "wo_demo") + ".old"));
    world_options_exit();

    std::string value, err;
    g.put_file("beta", "wo_demo", "altered = true\nmode = \"ice\"\n");
    REQUIRE(world_option_read("beta", "wo_demo", "mode", &value, &err) == KY_OK);
    CHECK(value == "fire");   // no beta.db: the file is an earlier world's
    REQUIRE(world_option_store("beta", "wo_demo", "altered", "true", &err) == KY_OK);
    REQUIRE(world_option_store("beta", "wo_only", "hard", "true", &err) == KY_OK);   // the second store keeps the first
    REQUIRE(world_option_read("beta", "wo_demo", "altered", &value, &err) == KY_OK);
    CHECK(value == "true");
    world_options_enter("beta", true);   // the game creates it and loads it
    CHECK(g.value("wo_demo", "altered") == "true");
    CHECK(g.value("wo_demo", "mode") == "\"fire\"");   // not the earlier world's "ice"
    CHECK(g.value("wo_only", "hard") == "true");
    world_options_exit();

    write_text(db, "x");   // an existing world: stored into its files, nothing set aside
    g.put_file("alpha", "wo_demo", "altered = false\nmode = \"ice\"\n");
    REQUIRE(world_option_store("alpha", "wo_demo", "altered", "true", &err) == KY_OK);
    REQUIRE(world_option_read("alpha", "wo_demo", "mode", &value, &err) == KY_OK);
    CHECK(value == "ice");

    CHECK(world_option_store("alpha", "wo_demo", "debug", "true", &err) == KY_E_NOT_FOUND);   // a player's option
    CHECK(world_option_store("alpha", "nobody", "altered", "true", &err) == KY_E_NOT_FOUND);
    CHECK(world_option_store("alpha", "wo_demo", "altered", "maybe", &err) == KY_E_INVALID_ARG);
    CHECK(world_option_store("..\\alpha", "wo_demo", "altered", "true", &err) == KY_E_INVALID_ARG);
    CHECK(world_option_read("", "wo_demo", "altered", &value, &err) == KY_E_INVALID_ARG);
}

TEST_CASE("world-options: the calls for a screen mod") {
    Game g;
    const KyubuApi* api = api_table();
    Mod* caller = g.mod("wo_only");
    KyubuModHandle h = (KyubuModHandle)&caller->ctx[KY_SIDE_CLIENT];
    REQUIRE(api->world_option_count(h) == 3);
    std::vector<std::string> listed;
    KyubuWorldOptionInfo info{};
    for (uint32_t i = 0; api->world_option_get(h, i, &info) == KY_OK; ++i)
        listed.push_back(std::string(info.mod) + "." + info.option.key + " " + info.option.label + "=" + info.option.value);
    CHECK(listed == Lines{"wo_demo.altered Altered=false", "wo_demo.mode =\"fire\"", "wo_only.hard =false"});
    CHECK(api->world_option_get(h, 3, &info) == KY_E_NOT_FOUND);
    CHECK(api->world_option_store(h, "gamma", "wo_demo", "mode", "ice") == KY_OK);
    char buf[16];
    CHECK(api->world_option_read(h, "gamma", "wo_demo", "mode", buf, sizeof buf) == KY_OK);
    CHECK(std::string(buf) == "ice");
    CHECK(api->world_option_read(h, "gamma", "wo_demo", "mode", buf, 2) == KY_E_BUFFER);
    CHECK(api->world_option_read(h, nullptr, "wo_demo", "mode", buf, sizeof buf) == KY_E_INVALID_ARG);
}

namespace {

// What a send pass of the connection writes, decoded.
std::vector<std::pair<std::string, std::string>> frames_to(uint32_t conn) {
    std::vector<std::pair<std::string, std::string>> out;
    NetTransport::get().pass(conn, 1000 + conn, [&](const uint8_t* p, size_t n) {
        size_t at = 4;   // past the packet id
        std::string name;
        std::vector<uint8_t> payload;
        const FrameRead r = read_frame([&](void* b, uint32_t k) {
            if (n - at < k) return false;
            memcpy(b, p + at, k);
            at += k;
            return true;
        }, &name, &payload);
        CHECK(r == FrameRead::ok);
        out.emplace_back(name, std::string(payload.begin(), payload.end()));
        return true;
    });
    return out;
}

}  // namespace

TEST_CASE("world-options: the server's value reaches a joined player") {
    Game g;
    NetTransport::get().reset();
    NetTransport::get().set_installed(true);
    NetTransport::get().force_gate_for_tests(0x4B4C0001);

    // the server's side: no world yet, no answer; then its world's values
    g.l.host.host = KY_HOST_SERVER;
    frames_to(3);   // the player's send thread has run: the connection is known
    world_options_message(KY_SIDE_SERVER, 3, {});
    CHECK(frames_to(3).empty());
    g.put_file("server_1", "wo_demo", "altered = true\nmode = \"ice\"\n");
    world_options_enter("server_1", false);
    Channels::get().deliver(KY_SIDE_SERVER, kWorldOptionsChannel, 3, {});   // as the receive hook queues it
    Channels::get().pump(KY_SIDE_SERVER);
    auto reply = frames_to(3);
    REQUIRE(reply.size() == 1);
    CHECK(reply[0].first == kWorldOptionsChannel);
    CHECK(reply[0].second.find("altered = true") != std::string::npos);
    world_options_exit();
    g.pump();

    // the player's side
    NetTransport::get().reset();
    g.l.host.host = KY_HOST_CLIENT;
    g.l.mode = KY_MODE_REMOTE_CLIENT;
    g.put_file("alpha", "wo_demo", "altered = false\n");   // the player's own worlds have it off
    world_options_join();
    CHECK(g.value("wo_demo", "altered") == "false");
    world_options_poll(5000);
    world_options_poll(5001);   // not before a second has passed
    CHECK(frames_to(KY_CONN_SERVER).size() == 1);
    world_options_poll(6000);
    CHECK(frames_to(KY_CONN_SERVER).size() == 1);

    Channels::get().deliver(KY_SIDE_CLIENT, kWorldOptionsChannel, KY_CONN_SERVER,
                            std::vector<uint8_t>(reply[0].second.begin(), reply[0].second.end()));
    Channels::get().pump(KY_SIDE_CLIENT);
    CHECK(g.value("wo_demo", "altered") == "true");
    CHECK(g.value("wo_demo", "mode") == "\"ice\"");
    CHECK(g.value("wo_only", "hard") == "false");
    CHECK(g.pump() == Lines{"wo_demo.altered=true", "wo_demo.mode=\"ice\""});
    world_options_poll(9000);
    CHECK(frames_to(KY_CONN_SERVER).empty());   // answered: no more questions
    CHECK_FALSE(file_exists(g.dir + "/Save/world_remote.kyubu-options"));
    world_options_exit();
    CHECK(g.value("wo_demo", "altered") == "false");
}

TEST_CASE("world-options: no answer and no join gate keep the defaults and say so") {
    Game g;
    g.l.mode = KY_MODE_REMOTE_CLIENT;
    NetTransport::get().reset();
    NetTransport::get().set_installed(true);
    NetTransport::get().force_gate_for_tests(0x4B4C0001);
    world_options_join();
    uint64_t seq = Log::get().sequence();
    for (int i = 0; i <= kWorldOptionAsks + 5; ++i) world_options_poll(i * kWorldOptionAskEveryMs);
    CHECK(frames_to(KY_CONN_SERVER).size() == kWorldOptionAsks);
    CHECK(log_since(seq).find("the server did not answer") != std::string::npos);
    CHECK(g.value("wo_demo", "altered") == "false");
    world_options_exit();

    NetTransport::get().reset();
    NetTransport::get().force_gate_for_tests(0);
    world_options_join();
    seq = Log::get().sequence();
    world_options_poll(1000);
    world_options_poll(5000);
    CHECK(log_since(seq).find("no join gate is in force") != std::string::npos);
    CHECK(frames_to(KY_CONN_SERVER).empty());
}

TEST_CASE("world-options: a mod cannot send on the loader's channel") {
    Game g;
    const uint8_t b = 1;
    CHECK(Channels::get().send(g.mod("wo_demo"), KY_SIDE_CLIENT, kWorldOptionsChannel, KY_CONN_SERVER, &b, 1) == KY_E_NAMESPACE);
}

#if defined(__i386__) || defined(_M_IX86)
// Direct3D 9 leaves the game's main thread with the x87 unit in single precision. A number must still be read as written, or
// `config` refuses it at its read-back (`config ascent boss_health 0.8`).
TEST_CASE("world-options: a number a float cannot hold exactly is set and read in single precision") {
    std::vector<std::string> errors;
    auto decls = parse_config_decl("[options.share]\ntype = \"float\"\ndefault = 0.5\nmin = 0.1\nmax = 1.0\n", "config.toml", errors);
    REQUIRE(decls);
    ModConfig c;
    c.mod_id = "demo";
    c.path = narrow((fs::temp_directory_path() / "kyubu_single_precision.toml").wstring());
    c.display = "demo.toml";
    c.decls = *decls;
    fs::remove(P(c.path));

    const unsigned old = _controlfp(0, 0);
    _controlfp(_PC_24, _MCW_PC);
    std::string why;
    const KyubuResult set = c.set("share", OptValue(0.8), &why, nullptr);
    std::vector<std::string> warnings;
    c.load(false, warnings);
    _controlfp(old, _MCW_PC);

    CHECK_MESSAGE(set == KY_OK, why);
    CHECK(std::get<double>(c.values["share"]) == 0.8);
    CHECK(text_of(c.path).find("share = 0.8\n") != std::string::npos);
    fs::remove(P(c.path));
}
#endif
