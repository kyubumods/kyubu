#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <map>
#include <string>
#include <vector>

#include "doctest.h"

#include "server_access.h"

using namespace kyubu;
using namespace kyubu::access;

namespace {

uint32_t addr_of(const char* text) {
    uint32_t a = 0;
    REQUIRE(parse_address(text, &a));
    return a;
}

std::string fresh_file(const char* name) {
    char tmp[MAX_PATH];
    GetTempPathA(MAX_PATH, tmp);
    const std::string path = std::string(tmp) + "kyubu_bans_" + name + "_" + std::to_string(GetCurrentProcessId()) + ".toml";
    DeleteFileA(path.c_str());
    return path;
}

std::string content(const std::string& path) {
    const auto d = read_file(path);
    return d ? std::string(d->begin(), d->end()) : std::string();
}

struct Said {
    std::vector<std::string> errors, others;
    Bans::Say fn() {
        return [this](bool error, const std::string& t) { (error ? errors : others).push_back(t); };
    }
};

// Sockets 1 to 5: two players on one address, a third elsewhere, a connection that has not joined on the first address.
struct FakeServer {
    std::vector<Player> players{{2, "Bea", 2}, {1, "Ann", 1}, {3, "Cid", 3}};
    std::map<uintptr_t, std::string> addresses{{1, "203.0.113.5"}, {2, "198.51.100.7"}, {3, "203.0.113.5"}, {4, "203.0.113.5"}};
    std::vector<uintptr_t> dropped;
    std::string cannot_list;

    Host host() {
        Host h;
        h.players = [this](std::vector<Player>* out, std::string* why) {
            if (!cannot_list.empty()) {
                *why = cannot_list;
                return false;
            }
            *out = players;
            return true;
        };
        h.connections = [this] {
            std::vector<uintptr_t> v;
            for (auto& [s, a] : addresses) v.push_back(s);
            return v;
        };
        h.address = [this](uintptr_t s) { return addresses.count(s) ? addr_of(addresses[s].c_str()) : 0u; };
        h.drop = [this](uintptr_t s) { dropped.push_back(s); };
        return h;
    }
    std::string run(const std::string& command, const std::string& args, Bans& bans) {
        std::string out;
        run_command(command, args, bans, host(), [&](const std::string& line) { out += line + "\n"; });
        return out;
    }
};

struct Read {
    SOCKET s = INVALID_SOCKET;
    HANDLE entering = nullptr;
    int result = 12345;
};
DWORD WINAPI read_one_byte(void* p) {
    Read& r = *static_cast<Read*>(p);
    char byte;
    SetEvent(r.entering);
    r.result = recv(r.s, &byte, 1, 0);
    return 0;
}

}  // namespace

TEST_CASE("server access: an address as text") {
    CHECK(addr_of("127.0.0.1") == 0x0100007Fu);   // network order, as a socket gives it
    CHECK(addr_of("255.255.255.255") == 0xFFFFFFFFu);
    uint32_t a = 0;
    for (const char* bad : {"", "1.2.3", "1.2.3.4.5", "1.2.3.256", "1.2.3.-4", "1.2.3.4 ", " 1.2.3.4", "1..2.3", "1.2.3.0004", "a.b.c.d", "1,2,3,4"})
        CHECK_FALSE(parse_address(bad, &a));
}

TEST_CASE("server access: the ban list keeps what a client named itself from changing the file") {
    BanList list;
    const std::string nasty = "a\"\\\n[[ban]]\x1b\x7f\xc3\xa9";
    CHECK(list.add(addr_of("203.0.113.5"), nasty));
    CHECK(list.add(addr_of("198.51.100.7"), ""));
    CHECK_FALSE(list.add(addr_of("203.0.113.5"), "again"));
    CHECK(list.all()[0].name == "a\"\\?[[ban]]????");

    BanList read;
    std::string why;
    REQUIRE(read.parse(list.text(), &why));
    REQUIRE(read.all().size() == 2);
    CHECK(read.all()[0].name == list.all()[0].name);
    CHECK(read.banned(addr_of("203.0.113.5")));
    CHECK(read.banned(addr_of("198.51.100.7")));
    CHECK_FALSE(read.banned(addr_of("203.0.113.6")));
    CHECK_FALSE(read.remove(2));
    CHECK(read.remove(0));
    CHECK_FALSE(read.banned(addr_of("203.0.113.5")));
}

TEST_CASE("server access: what a ban file may hold") {
    BanList list;
    std::string why;
    CHECK(list.parse("", &why));
    CHECK(list.parse("# a comment\n", &why));
    CHECK(list.parse("[[ban]]\naddress = \"203.0.113.5\"\n", &why));   // a line written by hand, no name
    CHECK(list.banned(addr_of("203.0.113.5")));
    for (const char* bad : {"[[ban]]\nname = \"x\"\n", "[[ban]]\naddress = \"everyone\"\n", "[[ban]]\naddress = 5\n",
                            "ban = \"203.0.113.5\"\n", "[ban]\naddress = \"203.0.113.5\"\n", "ban = [\"203.0.113.5\"]\n",
                            "[[bans]]\naddress = \"203.0.113.5\"\n", "not toml"}) {
        CAPTURE(bad);
        why.clear();
        CHECK_FALSE(list.parse(bad, &why));
        CHECK_FALSE(why.empty());
        CHECK(list.banned(addr_of("203.0.113.5")));   // unchanged
    }
}

TEST_CASE("server access: bans last across starts") {
    const std::string path = fresh_file("last");
    Said said;
    {
        Bans bans;
        bans.load(path, said.fn());
        CHECK(bans.usable());
        CHECK(bans.admit(addr_of("203.0.113.5")));
        bool saved = false;
        CHECK(bans.add(addr_of("203.0.113.5"), "Ann", &saved));
        CHECK(saved);
        CHECK_FALSE(bans.admit(addr_of("203.0.113.5")));
        CHECK(bans.admit(addr_of("198.51.100.7")));
    }
    {
        Bans bans;
        bans.load(path, said.fn());
        CHECK_FALSE(bans.admit(addr_of("203.0.113.5")));
        Ban gone;
        bool saved = false;
        CHECK_FALSE(bans.remove(1, &gone, &saved));
        CHECK(bans.remove(0, &gone, &saved));
        CHECK(saved);
        CHECK(gone.name == "Ann");
        CHECK(bans.admit(addr_of("203.0.113.5")));
    }
    Bans bans;
    bans.load(path, said.fn());
    CHECK(bans.all().empty());
    CHECK(said.errors.empty());
    DeleteFileA(path.c_str());
}

TEST_CASE("server access: a ban file that cannot be read lets nobody in and is left as it is") {
    const std::string path = fresh_file("broken"), broken = "[[ban]]\naddress = oops\n";
    REQUIRE(write_text(path, broken));
    Said said;
    Bans bans;
    bans.load(path, said.fn());
    CHECK_FALSE(bans.usable());
    CHECK_FALSE(bans.admit(addr_of("127.0.0.1")));
    REQUIRE(said.errors.size() == 1);
    CHECK(said.errors[0].find("NOBODY CAN JOIN") != std::string::npos);
    bool saved = false;
    CHECK_FALSE(bans.add(addr_of("203.0.113.5"), "Ann", &saved));
    FakeServer server;
    CHECK(server.run("ban", "1", bans).find("cannot be read") != std::string::npos);
    CHECK(server.run("bans", "", bans).find("cannot be read") != std::string::npos);
    CHECK(server.dropped.empty());
    CHECK(server.run("kick", "1", bans) == "kicked Ann\n");   // kick does not need the file
    CHECK(content(path) == broken);
    DeleteFileA(path.c_str());
}

TEST_CASE("server access: a ban that cannot be saved still holds, and says so") {
    char tmp[MAX_PATH];
    GetTempPathA(MAX_PATH, tmp);
    Said said;
    Bans bans;
    bans.load(std::string(tmp) + "kyubu_bans_missing_folder_" + std::to_string(GetCurrentProcessId()) + "\\?\\bans.toml", said.fn());
    FakeServer server;
    CHECK(server.run("ban", "2", bans).find("cannot be written") != std::string::npos);
    CHECK_FALSE(bans.admit(addr_of("198.51.100.7")));
}

TEST_CASE("server access: players, kick, ban, bans and unban") {
    const std::string path = fresh_file("commands");
    Said said;
    Bans bans;
    bans.load(path, said.fn());
    FakeServer server;

    CHECK(server.run("players", "", bans) == "  1  Ann\n  2  Bea\n  3  Cid\n");
    CHECK(server.run("bans", "", bans) == "nobody is banned\n");

    CHECK(server.run("kick", "2", bans) == "kicked Bea\n");
    CHECK(server.dropped == std::vector<uintptr_t>{2});
    CHECK(bans.all().empty());

    for (const char* bad : {"", "two", "2 3", "-1", "99999999999"}) {
        CAPTURE(bad);
        CHECK(server.run("kick", bad, bans).find("usage: kick <number>") == 0);
        CHECK(server.run("ban", bad, bans).find("usage: ban <number>") == 0);
        CHECK(server.run("unban", bad, bans).find("usage: unban <number>") == 0);
    }
    CHECK(server.run("players", "1", bans).find("usage: players") == 0);
    CHECK(server.run("kick", "4", bans) == "no player 4 (type players)\n");
    CHECK(server.run("unban", "1", bans) == "no ban 1 (type bans)\n");
    CHECK(server.run("unban", "0", bans) == "no ban 0 (type bans)\n");

    // every connection from the banned address ends, joined or not; the others stay
    server.dropped.clear();
    CHECK(server.run("ban", "1", bans) == "banned 203.0.113.5 (Ann), 3 connection(s) ended\n");
    CHECK(server.dropped == std::vector<uintptr_t>{1, 3, 4});
    CHECK(server.run("bans", "", bans) == "  1  203.0.113.5  Ann\n");
    CHECK(content(path).find("203.0.113.5") != std::string::npos);
    CHECK(server.run("unban", "1", bans) == "unbanned 203.0.113.5 (Ann)\n");
    CHECK(bans.admit(addr_of("203.0.113.5")));

    server.players = {{1, "", 9}};
    CHECK(server.run("players", "", bans) == "  1  (no name yet)\n");
    CHECK(server.run("ban", "1", bans).find("no address") != std::string::npos);
    server.players.clear();
    CHECK(server.run("players", "", bans) == "no players\n");
    server.cannot_list = "the channel transport is off";
    CHECK(server.run("players", "", bans) == "the players cannot be listed: the channel transport is off\n");
    DeleteFileA(path.c_str());
}

// The case a kick has to get through: the server's thread waits in recv and the other end neither sends nor closes.
TEST_CASE("server access: a dropped connection's waiting recv returns") {
    WSADATA wsa;
    REQUIRE(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in at{};
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    REQUIRE(bind(listener, (sockaddr*)&at, sizeof at) == 0);
    REQUIRE(listen(listener, 1) == 0);
    int len = sizeof at;
    REQUIRE(getsockname(listener, (sockaddr*)&at, &len) == 0);
    SOCKET client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    REQUIRE(connect(client, (sockaddr*)&at, sizeof at) == 0);
    SOCKET server = accept(listener, nullptr, nullptr);
    REQUIRE(server != INVALID_SOCKET);
    CHECK(peer_address((uintptr_t)server) == htonl(INADDR_LOOPBACK));

    Read read{server, CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    HANDLE t = CreateThread(nullptr, 0, read_one_byte, &read, 0, nullptr);
    REQUIRE(t);
    REQUIRE(WaitForSingleObject(read.entering, 5000) == WAIT_OBJECT_0);
    CHECK(WaitForSingleObject(t, 200) == WAIT_TIMEOUT);   // it waits: nothing was sent
    drop_socket((uintptr_t)server);
    CHECK(WaitForSingleObject(t, 5000) == WAIT_OBJECT_0);
    CHECK(read.result <= 0);
    char byte;
    CHECK(recv(client, &byte, 1, 0) == 0);   // and the other end is told

    closesocket(client);
    WaitForSingleObject(t, 5000);
    CloseHandle(t);
    CloseHandle(read.entering);
    closesocket(server);
    closesocket(listener);
    WSACleanup();
}
