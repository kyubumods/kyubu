// API 1.9: this program's join gate, its password, the world options of any installed package, and what a server browser
// mod writes in a server folder (mods, password, seed, options).
#include <winsock2.h>
#include <ws2tcpip.h>

#include "doctest.h"

#include <cstring>
#include <filesystem>

#include "api.h"
#include "config.h"
#include "join_gate.h"
#include "loader.h"
#include "log.h"
#include "manage.h"
#include "modconfig.h"
#include "modmanager.h"
#include "server_box.h"
#include "server_info.h"
#include "serverdirs.h"
#include "worldopts.h"

using namespace kyubu;
namespace fs = std::filesystem;

namespace {

const char* kRulesDecl = R"([options.note]
type = "string"
default = "hi"
description = "A player's option."

[options.difficulty]
type = "string"
default = "normal"
choices = ["normal", "hard"]
scope = "world"
label = "Difficulty"
description = "A world option."

[options.rate]
type = "int"
default = 3
min = 1
max = 9
scope = "world"
)";

fs::path P(const std::string& utf8) { return fs::path(widen(utf8)); }

std::string text_of(const std::string& path) {
    auto d = read_file(path);
    return d ? std::string(d->begin(), d->end()) : std::string();
}

void put(const std::string& path, const std::string& text) {
    fs::create_directories(P(path).parent_path());
    REQUIRE(write_text(path, text));
}

// A game folder with the packages rules (world options, turned off in the game), extra (none) and serverx, discovered but
// not loaded, and one server folder. Puts the loader back afterwards.
struct Folders {
    Loader& l = L();
    const std::string saved_game = l.game_dir, saved_kyubu = l.kyubu_dir, saved_mods = l.mods_dir;
    const KyubuHost saved_host = l.host.host;
    const KyubuHostMode saved_mode = l.mode;
    const Config saved_config = l.config;
    std::string dir, server;
    Mod caller;        // full trust, manage_mods
    Mod other;         // full trust without it

    Folders() {
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        fs::path p = fs::path(tmp) / (std::string("kyubu-serverfolders-") + std::to_string(GetCurrentProcessId()));
        std::error_code ec;
        fs::remove_all(p, ec);
        fs::create_directories(p);
        dir = narrow(p.wstring());
        l.game_dir = dir;
        l.kyubu_dir = dir + "/kyubu";
        l.mods_dir = dir + "/mods";
        l.host.host = KY_HOST_CLIENT;
        l.mode = KY_MODE_MENU_OR_SINGLEPLAYER;
        l.config = Config();
        l.config.mod_enabled["rules"] = false;
        package(dir + "/mods/rules", "rules", "1.0.0");
        put(dir + "/mods/rules/config.toml", kRulesDecl);
        put(dir + "/mods/rules/scripts/deep/a.lua", "-- a\n");
        package(dir + "/mods/extra", "extra", "2.0.0");
        package(dir + "/mods/serverx", "serverx", "0.1.0");
        server = dir + "/servers/My server";
        put(server + "/kyubu/server-folder.json", "{}");
        put(server + "/kyubu/config.toml", "# kept\n[loader]\nlog_level = \"info\"   # kept too\n\n[mods.rules]\nenabled = false\n");
        put(server + "/Server.exe", "not really");
        fs::create_directories(P(server + "/mods"));
        fs::create_directories(P(server + "/Save"));
        ModManager::get().discover_and_resolve();
        for (Mod* m : {&caller, &other}) {
            m->state = ModState::Loaded;
            m->manifest.sides = KY_SIDE_BOTH;
            m->manifest.trust = "full";
            for (int s = 1; s <= 2; ++s) { m->ctx[s].mod = m; m->ctx[s].side = (KyubuSide)s; }
        }
        caller.id = "serverx";
        caller.manifest.manage_mods = true;
        other.id = "nosy";
    }
    ~Folders() {
        l.mods_dir = dir + "/none";
        ModManager::get().discover_and_resolve();
        l.game_dir = saved_game;
        l.kyubu_dir = saved_kyubu;
        l.mods_dir = saved_mods;
        l.host.host = saved_host;
        l.mode = saved_mode;
        l.config = saved_config;
        std::error_code ec;
        fs::remove_all(P(dir), ec);
    }
    static void package(const std::string& at, const std::string& id, const std::string& version) {
        put(at + "/mod.toml", "id = \"" + id + "\"\nname = \"" + id + "\"\nversion = \"" + version +
                                  "\"\nkyubu = \"^1.6\"\nsides = [\"client\", \"server\"]\ndescription = \"Fixture.\"\n");
    }
    KyubuModHandle handle(Mod& m, KyubuSide s = KY_SIDE_CLIENT) { return (KyubuModHandle)&m.ctx[s]; }
    KyubuModHandle me() { return handle(caller); }
};

const KyubuApi* A() { return api_table(); }

}  // namespace

TEST_CASE("serverx-api: the gate value and the gate mods") {
    Folders f;
    game::join_gate_set({{"ascent", "1.2.0"}, {"draconix", "0.3.1"}});
    uint32_t value = 7;
    CHECK(A()->join_gate_value(f.me(), &value) == KY_OK);
    CHECK(value == game::join_gate_value());   // 0 here: there is no game to patch
    CHECK(A()->join_gate_value(f.me(), nullptr) == KY_E_INVALID_ARG);
    CHECK(A()->join_gate_mod_count(f.handle(f.other)) == 2);   // any mod may ask
    KyubuGateMod m{};
    m.size = sizeof m;
    REQUIRE(A()->join_gate_mod_get(f.me(), 1, &m) == KY_OK);
    CHECK(std::string(m.id) == "draconix");
    CHECK(std::string(m.version) == "0.3.1");
    CHECK(A()->join_gate_mod_get(f.me(), 2, &m) == KY_E_NOT_FOUND);
    m.size = 4;
    CHECK(A()->join_gate_mod_get(f.me(), 0, &m) == KY_E_INVALID_ARG);
    game::join_gate_set({});
    CHECK(A()->join_gate_mod_count(f.me()) == 0);
}

TEST_CASE("serverx-api: the server's own password") {
    Folders f;
    char buf[64] = "x";
    f.l.config.server_password = "ABCDE23456";
    CHECK(A()->server_password_get(f.me(), buf, sizeof buf) == KY_E_SIDE);   // Cube.exe
    f.l.host.host = KY_HOST_SERVER;
    KyubuModHandle me = f.handle(f.caller, KY_SIDE_SERVER);
    CHECK(A()->server_password_get(f.handle(f.other, KY_SIDE_SERVER), buf, sizeof buf) == KY_E_DENIED);
    REQUIRE(A()->server_password_get(me, buf, sizeof buf) == KY_OK);
    CHECK(std::string(buf) == "ABCDE23456");
    CHECK(A()->server_password_get(me, buf, 4) == KY_E_BUFFER);
    f.l.config.server_password.clear();
    REQUIRE(A()->server_password_get(me, buf, sizeof buf) == KY_OK);
    CHECK(std::string(buf).empty());
    f.l.config.server_password_problem = "not text";
    CHECK(A()->server_password_get(me, buf, sizeof buf) == KY_E_UNSAFE);
}

TEST_CASE("serverx-api: the world options of any installed package") {
    Folders f;
    CHECK(A()->mods_world_option_count(f.me(), "rules") == 2);   // turned off, so not loaded
    CHECK(A()->mods_world_option_count(f.me(), "extra") == 0);
    CHECK(A()->mods_world_option_count(f.me(), "nothing") == 0);
    CHECK(A()->mods_world_option_count(f.handle(f.other), "rules") == 0);
    KyubuOptionInfo info{};
    REQUIRE(A()->mods_world_option_get(f.me(), "rules", 0, &info) == KY_OK);
    CHECK(std::string(info.key) == "difficulty");
    CHECK(std::string(info.type) == "string");
    CHECK(std::string(info.label) == "Difficulty");
    CHECK(std::string(info.choices) == "normal, hard");
    CHECK(std::string(info.value) == "\"normal\"");
    REQUIRE(A()->mods_world_option_get(f.me(), "rules", 1, &info) == KY_OK);
    CHECK(std::string(info.key) == "rate");
    CHECK(std::string(info.max) == "9");
    CHECK(A()->mods_world_option_get(f.me(), "rules", 2, &info) == KY_E_NOT_FOUND);
    CHECK(A()->mods_world_option_get(f.me(), "extra", 0, &info) == KY_E_NOT_FOUND);
    CHECK(A()->mods_world_option_get(f.handle(f.other), "rules", 0, &info) == KY_E_DENIED);
}

TEST_CASE("serverx-api: a server folder is named, not pathed") {
    Folders f;
    for (const char* good : {"a", "My server", "Caf\xC3\xA9 2"}) CHECK(valid_server_folder_name(good));
    for (const char* bad : {"", ".", "..", "a/b", "a\\b", "c:", "a.", "a ", " a", "a\n", "x*"}) {
        CHECK_FALSE(valid_server_folder_name(bad));
        CHECK(A()->server_folder_seed_set(f.me(), bad, 1) == KY_E_INVALID_ARG);
    }
    CHECK(A()->server_folder_seed_set(f.me(), "none", 1) == KY_E_NOT_FOUND);
    put(f.dir + "/servers/plain/Server.exe", "x");   // a folder the set-up script did not make
    CHECK(A()->server_folder_password_set(f.me(), "plain", "x") == KY_E_NOT_FOUND);
    CHECK_FALSE(file_exists(f.dir + "/servers/plain/kyubu/config.toml"));
    CHECK(A()->server_folder_seed_set(f.handle(f.other), "My server", 1) == KY_E_DENIED);
}

TEST_CASE("serverx-api: a server folder's mods") {
    Folders f;
    Folders::package(f.server + "/mods/byhand", "byhand", "1.0.0");
    Folders::package(f.server + "/mods/rules", "rules", "0.9.0");   // an older copy
    put(f.server + "/mods/rules/old.txt", "gone after the update");
    put(f.server + "/mods/notes.txt", "not a package");

    const char* unknown[] = {"serverx", "nothing"};
    CHECK(A()->server_folder_mods_set(f.me(), "My server", unknown, 2) == KY_E_NOT_FOUND);
    CHECK(file_exists(f.server + "/mods/byhand/mod.toml"));   // nothing moved
    CHECK_FALSE(dir_exists(f.server + "/mods/serverx"));

    const char* wanted[] = {"rules", "serverx", "rules"};
    {
        // a running server: its file cannot be opened for writing
        HANDLE run = CreateFileW(widen(f.server + "/Server.exe").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                 0, nullptr);
        REQUIRE(run != INVALID_HANDLE_VALUE);
        CHECK(A()->server_folder_mods_set(f.me(), "My server", wanted, 3) == KY_E_CONFLICT);
        CloseHandle(run);
        CHECK(file_exists(f.server + "/mods/byhand/mod.toml"));
    }
    {
        // a file of the old package is held open: the swap is undone
        HANDLE held = CreateFileW(widen(f.server + "/mods/rules/old.txt").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                  OPEN_EXISTING, 0, nullptr);
        REQUIRE(held != INVALID_HANDLE_VALUE);
        CHECK(A()->server_folder_mods_set(f.me(), "My server", wanted, 3) == KY_E_CONFLICT);
        CloseHandle(held);
        CHECK(file_exists(f.server + "/mods/byhand/mod.toml"));
        CHECK(file_exists(f.server + "/mods/rules/old.txt"));
        CHECK_FALSE(dir_exists(f.server + "/mods/serverx"));
    }

    REQUIRE(A()->server_folder_mods_set(f.me(), "My server", wanted, 3) == KY_OK);
    CHECK(file_exists(f.server + "/mods/serverx/mod.toml"));
    CHECK(text_of(f.server + "/mods/rules/mod.toml").find("1.0.0") != std::string::npos);
    CHECK(text_of(f.server + "/mods/rules/scripts/deep/a.lua") == "-- a\n");
    CHECK_FALSE(file_exists(f.server + "/mods/rules/old.txt"));
    CHECK_FALSE(dir_exists(f.server + "/mods/extra"));
    CHECK_FALSE(dir_exists(f.server + "/mods/byhand"));
    CHECK(file_exists(f.server + "/kyubu/backup/server-mods/byhand/mod.toml"));
    CHECK(text_of(f.server + "/mods/notes.txt") == "not a package");
    CHECK_FALSE(dir_exists(f.server + "/kyubu/tmp/mods.new"));
    CHECK_FALSE(dir_exists(f.server + "/kyubu/tmp/mods.old"));
    const Config c = Config::load(f.server + "/kyubu/config.toml");
    CHECK(c.is_enabled("rules"));
    CHECK(text_of(f.server + "/kyubu/config.toml").find("# kept too") != std::string::npos);
    CHECK(dir_exists(f.dir + "/mods/rules"));   // the game's own stay

    REQUIRE(A()->server_folder_mods_set(f.me(), "My server", nullptr, 0) == KY_OK);
    CHECK_FALSE(dir_exists(f.server + "/mods/rules"));
    CHECK(file_exists(f.server + "/kyubu/backup/server-mods/rules/mod.toml"));
}

TEST_CASE("serverx-api: a server folder's password") {
    Folders f;
    const std::string cfg = f.server + "/kyubu/config.toml";
    for (const std::string& pw : {std::string("ABCDE23456"), std::string("a \"quoted\" \\ one # not a comment"), std::string()}) {
        REQUIRE(A()->server_folder_password_set(f.me(), "My server", pw.c_str()) == KY_OK);
        const Config c = Config::load(cfg);
        CHECK(c.errors.empty());
        CHECK(c.server_password == pw);
        CHECK(text_of(cfg).find("# kept too") != std::string::npos);
        CHECK_FALSE(c.is_enabled("rules"));
    }
    CHECK(A()->server_folder_password_set(f.me(), "My server", "a\nb") == KY_E_INVALID_ARG);
    CHECK(A()->server_folder_password_set(f.me(), "My server", std::string(129, 'a').c_str()) == KY_E_INVALID_ARG);
    const std::string broken = "[server\npassword = \"old\"\n";
    put(cfg, broken);
    CHECK(A()->server_folder_password_set(f.me(), "My server", "new") == KY_E_UNSAFE);
    CHECK(text_of(cfg) == broken);
    CHECK_FALSE(file_exists(cfg + ".new"));
}

TEST_CASE("serverx-api: a server folder's world and options") {
    Folders f;
    const std::string options = f.server + "/Save/world_server_-42.kyubu-options";
    int32_t seed = 0;
    uint32_t made = 7;
    char buf[64];
    CHECK(A()->server_folder_seed_get(f.me(), "My server", &seed, &made) == KY_E_NOT_FOUND);
    CHECK(A()->server_folder_option_set(f.me(), "My server", "rules", "difficulty", "hard") == KY_E_PHASE);
    REQUIRE(A()->server_folder_option_get(f.me(), "My server", "rules", "difficulty", buf, sizeof buf) == KY_OK);
    CHECK(std::string(buf) == "normal");

    REQUIRE(A()->server_folder_seed_set(f.me(), "My server", -42) == KY_OK);
    CHECK(text_of(f.server + "/server.cfg") == "-42");
    CHECK(file_exists(options + "/" + kKeepOptionsMark));
    REQUIRE(A()->server_folder_seed_get(f.me(), "My server", &seed, &made) == KY_OK);
    CHECK(seed == -42);
    CHECK(made == 0);

    REQUIRE(A()->server_folder_option_set(f.me(), "My server", "rules", "difficulty", "hard") == KY_OK);
    REQUIRE(A()->server_folder_option_set(f.me(), "My server", "rules", "note", "welcome") == KY_OK);
    CHECK(text_of(options + "/rules.toml").find("difficulty = \"hard\"") != std::string::npos);
    CHECK(text_of(options + "/rules.toml").find("note") == std::string::npos);
    CHECK(text_of(f.server + "/kyubu/config/rules.toml").find("note = \"welcome\"") != std::string::npos);
    CHECK_FALSE(file_exists(f.dir + "/kyubu/config/rules.toml"));   // the game's own settings stay
    REQUIRE(A()->server_folder_option_get(f.me(), "My server", "rules", "difficulty", buf, sizeof buf) == KY_OK);
    CHECK(std::string(buf) == "hard");
    REQUIRE(A()->server_folder_option_get(f.me(), "My server", "rules", "note", buf, sizeof buf) == KY_OK);
    CHECK(std::string(buf) == "welcome");
    REQUIRE(A()->server_folder_option_get(f.me(), "My server", "rules", "rate", buf, sizeof buf) == KY_OK);
    CHECK(std::string(buf) == "3");
    CHECK(A()->server_folder_option_get(f.me(), "My server", "rules", "note", buf, 3) == KY_E_BUFFER);
    CHECK(A()->server_folder_option_set(f.me(), "My server", "rules", "difficulty", "easy") == KY_E_INVALID_ARG);
    CHECK(A()->server_folder_option_set(f.me(), "My server", "rules", "rate", "10") == KY_E_INVALID_ARG);
    CHECK(A()->server_folder_option_set(f.me(), "My server", "rules", "nothing", "1") == KY_E_NOT_FOUND);
    CHECK(A()->server_folder_option_set(f.me(), "My server", "extra", "note", "1") == KY_E_NOT_FOUND);
    CHECK(A()->server_folder_option_set(f.me(), "My server", "nothing", "note", "1") == KY_E_NOT_FOUND);

    put(f.server + "/Save/world_server_-42.db", "made");
    DeleteFileW(widen(options + "/" + kKeepOptionsMark).c_str());
    REQUIRE(A()->server_folder_seed_get(f.me(), "My server", &seed, &made) == KY_OK);
    CHECK(made == 1);
    REQUIRE(A()->server_folder_option_set(f.me(), "My server", "rules", "rate", "5") == KY_OK);
    CHECK_FALSE(file_exists(options + "/" + kKeepOptionsMark));   // a world that exists needs no mark
}

TEST_CASE("serverx-api: options written before a server's world is made are the new world's") {
    Folders f;
    const std::string options = f.server + "/Save/world_server_7.kyubu-options";
    const char* wanted[] = {"rules"};
    REQUIRE(A()->server_folder_mods_set(f.me(), "My server", wanted, 1) == KY_OK);
    REQUIRE(A()->server_folder_seed_set(f.me(), "My server", 7) == KY_OK);
    REQUIRE(A()->server_folder_option_set(f.me(), "My server", "rules", "difficulty", "hard") == KY_OK);

    // Server.exe of that folder, a process of its own: its loader finds no database and enters the world as new
    f.l.game_dir = f.server;
    f.l.kyubu_dir = f.server + "/kyubu";
    f.l.mods_dir = f.server + "/mods";
    f.l.host.host = KY_HOST_SERVER;
    f.l.config = Config::load(f.server + "/kyubu/config.toml");
    world_options_reset_for_tests();
    ModManager::get().discover_and_resolve();
    ModManager::get().load_native();
    Mod* rules = ModManager::get().find("rules");
    REQUIRE(rules);
    REQUIRE(rules->active());
    auto value = [&] {
        OptValue v;
        REQUIRE(config_get(rules, "difficulty", std::nullopt, &v, nullptr) == KY_OK);
        return format_value(v);
    };
    world_options_enter("server_7", true);
    CHECK(value() == "\"hard\"");
    CHECK_FALSE(file_exists(options + "/rules.toml.old"));
    CHECK_FALSE(file_exists(options + "/" + kKeepOptionsMark));
    world_options_exit();

    // without a mark, files beside a world with no database are still an earlier world's
    world_options_enter("server_7", true);
    CHECK(value() == "\"normal\"");
    CHECK(file_exists(options + "/rules.toml.old"));
    world_options_exit();
    world_options_reset_for_tests();
    config_pump();
}

TEST_CASE("serverx-api: the server's info, as a game that asks on the port gets it") {
    Folders f;
    CHECK(A()->server_info_set(f.me(), "{}") == KY_E_SIDE);   // Cube.exe
    f.l.host.host = KY_HOST_SERVER;
    KyubuModHandle me = f.handle(f.caller, KY_SIDE_SERVER);
    CHECK(A()->server_info_set(f.handle(f.other, KY_SIDE_SERVER), "{}") == KY_E_DENIED);
    CHECK(A()->server_info_set(me, std::string(kInfoBytes + 1, 'x').c_str()) == KY_E_TOO_LARGE);
    CHECK(A()->server_info_set(me, "{\"v\":1}") == KY_OK);
    CHECK(server_info_get() == "{\"v\":1}");
    CHECK(A()->server_info_set(me, nullptr) == KY_OK);
    CHECK(server_info_get().empty());

    const std::string r = server_info_reply("ab");
    REQUIRE(r.size() == 10);
    uint32_t head[2];
    std::memcpy(head, r.data(), 8);
    CHECK(head[0] == kInfoQuery);
    CHECK(head[1] == 2);
    CHECK(r.substr(8) == "ab");

    InfoGaps gaps;
    CHECK(gaps.allow(1, 10000));
    CHECK(!gaps.allow(1, 10000 + kInfoGapMs - 1));
    CHECK(gaps.allow(2, 10001));
    CHECK(gaps.allow(1, 10000 + kInfoGapMs));
    server_info_reset_for_test();
}

TEST_CASE("serverx-api: a question on the port is answered; a join's hello is left for the game") {
    WSADATA wsa;
    REQUIRE(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in at{};
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    REQUIRE(bind(listener, (sockaddr*)&at, sizeof at) == 0);
    int len = sizeof at;
    REQUIRE(getsockname(listener, (sockaddr*)&at, &len) == 0);
    REQUIRE(listen(listener, 4) == 0);
    auto dial = [&](const void* bytes, int n) {
        SOCKET c = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        REQUIRE(connect(c, (sockaddr*)&at, sizeof at) == 0);
        if (n) REQUIRE(send(c, (const char*)bytes, n, 0) == n);
        return c;
    };
    server_info_set("{\"name\":\"x\"}");

    // a question: answered, then closed
    const uint32_t ask[2] = {kInfoQuery, 1};
    SOCKET c = dial(ask, sizeof ask);
    SOCKET s = accept(listener, nullptr, nullptr);
    CHECK(server_info_took((uintptr_t)s));
    closesocket(s);
    char got[64] = {};
    int n = 0, r;
    while ((r = recv(c, got + n, (int)sizeof got - n, 0)) > 0) n += r;
    CHECK(n == 8 + 12);
    CHECK(std::string(got + 8, 12) == "{\"name\":\"x\"}");
    closesocket(c);

    // a join: the hello stays where the game reads it
    const uint32_t hello[2] = {17, 3};
    c = dial(hello, sizeof hello);
    s = accept(listener, nullptr, nullptr);
    CHECK(!server_info_took((uintptr_t)s));
    uint32_t first[2] = {};
    CHECK(recv(s, (char*)first, sizeof first, 0) == (int)sizeof first);
    CHECK(first[0] == 17);
    closesocket(s);
    closesocket(c);

    // a check that the port answers: closed before a byte
    c = dial(nullptr, 0);
    closesocket(c);
    s = accept(listener, nullptr, nullptr);
    CHECK(server_info_took((uintptr_t)s));
    closesocket(s);

    closesocket(listener);
    server_info_reset_for_test();
    WSACleanup();
}
