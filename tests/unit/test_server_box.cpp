#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <string>

#include "doctest.h"

#include "box_core.h"
#include "server_box.h"

using namespace kyubu;
using namespace kyubox;

namespace {

std::wstring fresh_folder(const wchar_t* name) {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring dir = std::wstring(tmp) + L"kyubu_box_" + name + L"_" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}
void make_file(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    REQUIRE(h != INVALID_HANDLE_VALUE);
    CloseHandle(h);
}
void junction(const std::wstring& at, const std::wstring& to) {
    std::wstring cmd = L"cmd.exe /c mklink /J \"" + at + L"\" \"" + to + L"\" >nul";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    REQUIRE(CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi));
    WaitForSingleObject(pi.hProcess, 20000);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
}

// 0 when accept came back empty-handed.
DWORD WINAPI accept_until_closed(void* listener) {
    return server_box_accept((SOCKET)listener, nullptr, nullptr) == INVALID_SOCKET ? 0 : 1;
}

}  // namespace

TEST_CASE("server launcher: options") {
    CHECK(parse_options({}).port == 12345);
    const Options o = parse_options({L"--port", L"23456", L"--router"});
    CHECK(o.error.empty());
    CHECK(o.port == 23456);
    CHECK(o.router);
    CHECK(parse_options({L"--state", L"C:\\game\\reach"}).state == L"C:\\game\\reach");
    CHECK_FALSE(parse_options({L"--state"}).error.empty());
    for (const auto& bad : {std::vector<std::wstring>{L"--port", L"0"}, {L"--port", L"70000"}, {L"--port", L"12x"}, {L"--port"},
                            {L"--local", L"--router"}, {L"--net"}})
        CHECK_FALSE(parse_options(bad).error.empty());
}

TEST_CASE("server launcher: one sandbox per server folder") {
    CHECK(profile_name(L"D:\\Games\\Server") == profile_name(L"d:\\games\\server\\"));
    CHECK(profile_name(L"D:\\Games\\Server") != profile_name(L"D:\\Games\\Server 2"));
    CHECK(profile_name(L"D:\\Games\\Server").size() <= 64);
}

TEST_CASE("server launcher: a folder with a way out of it is not opened up") {
    const std::wstring dir = fresh_folder(L"tree"), elsewhere = fresh_folder(L"elsewhere");
    CreateDirectoryW((dir + L"\\Save").c_str(), nullptr);
    CreateDirectoryW((dir + L"\\mods").c_str(), nullptr);
    make_file(dir + L"\\Server.exe");
    make_file(dir + L"\\Save\\world.db");
    CHECK(tree_problem(dir) == "");

    junction(dir + L"\\Save\\out", elsewhere);
    CHECK(tree_problem(dir).find("Save\\out") != std::string::npos);
    RemoveDirectoryW((dir + L"\\Save\\out").c_str());

    // a second name for a program file inside a writable folder would make the program writable
    REQUIRE(CreateHardLinkW((dir + L"\\Save\\again.exe").c_str(), (dir + L"\\Server.exe").c_str(), nullptr));
    CHECK(tree_problem(dir).find("again.exe") != std::string::npos);
    DeleteFileW((dir + L"\\Save\\again.exe").c_str());
    CHECK(tree_problem(dir) == "");

    // so would a second name for the one writable file outside them
    CreateDirectoryW((dir + L"\\kyubu").c_str(), nullptr);
    REQUIRE(CreateHardLinkW((dir + L"\\kyubu\\bans.toml").c_str(), (dir + L"\\Server.exe").c_str(), nullptr));
    CHECK(tree_problem(dir).find("bans.toml") != std::string::npos);
    DeleteFileW((dir + L"\\kyubu\\bans.toml").c_str());
    make_file(dir + L"\\kyubu\\bans.toml");
    CHECK(tree_problem(dir) == "");
    DeleteFileW((dir + L"\\kyubu\\bans.toml").c_str());
    RemoveDirectoryW((dir + L"\\kyubu").c_str());

    DeleteFileW((dir + L"\\Save\\world.db").c_str());
    DeleteFileW((dir + L"\\Server.exe").c_str());
    RemoveDirectoryW((dir + L"\\Save").c_str());
    RemoveDirectoryW((dir + L"\\mods").c_str());
    RemoveDirectoryW(dir.c_str());
    RemoveDirectoryW(elsewhere.c_str());
}

TEST_CASE("server launcher: which names do more than open") {
    for (const wchar_t* n : {L"a.exe", L"a.BAT", L"a.txt.cmd", L"a.lnk", L"a.url", L"a.js", L"a.ps1", L"desktop.ini",
                             L"Desktop.INI", L"a.exe. ", L"a.{645FF040-5081-101B-9F08-00AA002F954E}"})
        CHECK(runs_when_opened(n));
    for (const wchar_t* n : {L"world.db", L"server.log", L"a.toml", L"a.json", L"a.cub", L"a.dll", L"a.bat.blocked", L"key",
                             L"bat", L"a.{}x", L""})
        CHECK_FALSE(runs_when_opened(n));
}

TEST_CASE("server launcher: what the server left is made harmless") {
    const std::wstring dir = fresh_folder(L"left"), elsewhere = fresh_folder(L"left_elsewhere");
    const std::wstring at = L"\\\\?\\" + dir + L"\\";
    for (const wchar_t* d : {L"Save", L"mods", L"kyubu", L"kyubu\\data", L"kyubu\\data\\deep", L"kyubu\\logs"})
        REQUIRE(CreateDirectoryW((at + d).c_str(), nullptr));
    const std::wstring longest = std::wstring(250, L'n') + L".bat";
    for (const std::wstring& f : {std::wstring(L"Start Server.cmd"), std::wstring(L"KyubuServer.exe"), std::wstring(L"mods\\a.bat"),
                                  std::wstring(L"Save\\world.db"), std::wstring(L"Save\\dot.exe."), std::wstring(L"Save\\twice.cmd"),
                                  std::wstring(L"Save\\twice.cmd.blocked"), std::wstring(L"Save\\") + longest,
                                  std::wstring(L"kyubu\\data\\deep\\Shortcut.LNK"), std::wstring(L"kyubu\\data\\desktop.ini"),
                                  std::wstring(L"kyubu\\logs\\old.vbs"), std::wstring(L"kyubu\\bans.toml")})
        make_file(at + f);
    REQUIRE(SetFileAttributesW((at + L"kyubu\\logs\\old.vbs").c_str(), FILE_ATTRIBUTE_READONLY));
    make_file(elsewhere + L"\\run.bat");
    junction(dir + L"\\kyubu\\data\\out", elsewhere);

    auto text_of = [](const std::wstring& path) {
        std::string out;
        HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) return out;
        char buf[256];
        DWORD n = 0;
        if (ReadFile(h, buf, sizeof buf, &n, nullptr)) out.assign(buf, n);
        CloseHandle(h);
        return out;
    };
    auto written = [](const std::wstring& path) {
        WIN32_FILE_ATTRIBUTE_DATA d{};
        REQUIRE(GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &d));
        return (uint64_t(d.ftLastWriteTime.dwHighDateTime) << 32) | d.ftLastWriteTime.dwLowDateTime;
    };
    // a mark the server made to call its file a local one
    {
        HANDLE h = CreateFileW((at + L"Save\\world.db:Zone.Identifier").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        REQUIRE(h != INVALID_HANDLE_VALUE);
        const char mine[] = "[ZoneTransfer]\r\nZoneId=0\r\nHostUrl=about:internet\r\n";
        DWORD n = 0;
        WriteFile(h, mine, sizeof mine - 1, &n, nullptr);
        CloseHandle(h);
    }
    const uint64_t before = written(at + L"Save\\world.db");
    const std::string zone = "[ZoneTransfer]\r\nZoneId=3\r\n";

    const Disarmed left = disarm(dir);
    CHECK(left.failed.empty());
    CHECK(left.renamed.size() == 6);
    for (const wchar_t* gone : {L"Save\\dot.exe.", L"Save\\twice.cmd", L"kyubu\\data\\deep\\Shortcut.LNK", L"kyubu\\data\\desktop.ini",
                                L"kyubu\\logs\\old.vbs"})
        CHECK(GetFileAttributesW((at + gone).c_str()) == INVALID_FILE_ATTRIBUTES);
    for (const wchar_t* there : {L"Save\\dot.exe..blocked", L"Save\\twice.cmd.1.blocked", L"kyubu\\data\\deep\\Shortcut.LNK.blocked",
                                 L"kyubu\\data\\desktop.ini.blocked", L"kyubu\\logs\\old.vbs.blocked"})
        CHECK(text_of(at + there + L":Zone.Identifier") == zone);
    CHECK(GetFileAttributesW((at + L"Save\\" + longest).c_str()) == INVALID_FILE_ATTRIBUTES);
    CHECK((GetFileAttributesW((at + L"kyubu\\logs\\old.vbs.blocked").c_str()) & FILE_ATTRIBUTE_READONLY) != 0);
    CHECK(text_of(at + L"Save\\world.db:Zone.Identifier") == zone);
    CHECK(written(at + L"Save\\world.db") == before);
    CHECK(text_of(at + L"kyubu\\bans.toml:Zone.Identifier") == zone);

    // what the server cannot write is left alone, and so is what a link leads to
    for (const wchar_t* kept : {L"Start Server.cmd", L"KyubuServer.exe", L"mods\\a.bat"}) {
        CHECK(GetFileAttributesW((at + kept).c_str()) != INVALID_FILE_ATTRIBUTES);
        CHECK(text_of(at + kept + L":Zone.Identifier").empty());
    }
    CHECK(GetFileAttributesW((elsewhere + L"\\run.bat").c_str()) != INVALID_FILE_ATTRIBUTES);
    CHECK(text_of(elsewhere + L"\\run.bat:Zone.Identifier").empty());

    CHECK(disarm(dir).renamed.empty());

    RemoveDirectoryW((dir + L"\\kyubu\\data\\out").c_str());
    SetFileAttributesW((at + L"kyubu\\logs\\old.vbs.blocked").c_str(), FILE_ATTRIBUTE_NORMAL);
    std::error_code ec;
    std::filesystem::remove_all(std::filesystem::path(at.substr(0, at.size() - 1)), ec);
    std::filesystem::remove_all(std::filesystem::path(elsewhere), ec);
}

TEST_CASE("server launcher: the server's output cannot drive the player's terminal") {
    const std::string in = "a\x1b[2Jb\x07\r\n\tc\x7f";
    CHECK(printable(in.data(), in.size()) == "a?[2Jb?\r\n\tc?");
}

TEST_CASE("server launcher: messages from the server") {
    Messages m;
    CHECK(m.feed("liste", 5).empty());
    CHECK(m.feed("ning\ntaken\n", 11) == std::vector<std::string>{"listening", "taken"});
    const std::string lots(10000, 'x');
    CHECK(m.feed(lots.data(), lots.size()).empty());
    CHECK(m.feed("\nrestart\n", 9) == std::vector<std::string>{"restart"});
}

TEST_CASE("server launcher: the typed lines it applies itself") {
    Typed t = typed_line("kyubu guard false");
    CHECK(t.ours);
    CHECK(t.section == "server");
    CHECK(t.key == "guard");
    CHECK(t.literal == "false");
    t = typed_line("mods disable ascent");
    CHECK(t.section == "mods.ascent");
    CHECK(t.literal == "false");
    for (const char* refused : {"kyubu nonsense 1", "kyubu guard maybe", "kyubu console_key f1", "mods enable a]b", "mods enable a.b"}) {
        t = typed_line(refused);
        CHECK(t.ours);
        CHECK(t.literal.empty());
        CHECK_FALSE(t.reply.empty());
    }
    for (const char* passed : {"kyubu", "kyubu guard", "mods", "config ascent difficulty hard", "restart", "q", ""})
        CHECK_FALSE(typed_line(passed).ours);
}

TEST_CASE("server box: the handles from the launcher") {
    uintptr_t a = 0, b = 0;
    CHECK(parse_box_env("12,34", &a, &b));
    CHECK(a == 12);
    CHECK(b == 34);
    for (const char* bad : {"", "12", "0,4", "4,0", "a,b", "1,2,3", "1,2 "}) CHECK_FALSE(parse_box_env(bad, &a, &b));
}

TEST_CASE("server box: a socket the launcher accepted is what accept returns") {
    WSADATA wsa;
    REQUIRE(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in at{};
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int len = sizeof at;
    REQUIRE(bind(listener, (sockaddr*)&at, sizeof at) == 0);
    REQUIRE(listen(listener, 1) == 0);
    REQUIRE(getsockname(listener, (sockaddr*)&at, &len) == 0);
    SOCKET client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    REQUIRE(connect(client, (sockaddr*)&at, sizeof at) == 0);
    SOCKET held = accept(listener, nullptr, nullptr);   // the launcher's side
    REQUIRE(held != INVALID_SOCKET);

    HANDLE conn_r, conn_w, msg_r, msg_w;
    REQUIRE(CreatePipe(&conn_r, &conn_w, nullptr, 0));
    REQUIRE(CreatePipe(&msg_r, &msg_w, nullptr, 0));
    const std::string env = std::to_string((unsigned long)(uintptr_t)conn_r) + "," + std::to_string((unsigned long)(uintptr_t)msg_w);
    SetEnvironmentVariableA(kBoxEnv, env.c_str());
    REQUIRE(server_box_start());
    CHECK(server_boxed());

    WSAPROTOCOL_INFOW info{};
    DWORD n = 0;
    REQUIRE(WSADuplicateSocketW(held, GetCurrentProcessId(), &info) == 0);
    REQUIRE(WriteFile(conn_w, &info, sizeof info, &n, nullptr));
    sockaddr_in peer{};
    int peer_len = sizeof peer;
    SOCKET taken = server_box_accept(listener, (sockaddr*)&peer, &peer_len);
    REQUIRE(taken != INVALID_SOCKET);
    CHECK(peer.sin_addr.s_addr == htonl(INADDR_LOOPBACK));
    char line[32] = {};
    REQUIRE(ReadFile(msg_r, line, sizeof line - 1, &n, nullptr));
    CHECK(std::string(line, n) == "taken\n");

    closesocket(held);   // the launcher lets go: the connection stays
    REQUIRE(send(client, "ping", 4, 0) == 4);
    char got[8] = {};
    CHECK(recv(taken, got, 4, MSG_WAITALL) == 4);
    CHECK(std::string(got) == "ping");
    closesocket(taken);
    CHECK(recv(client, got, sizeof got, 0) == 0);   // and ends when the server closes it

    // the server ends by closing its listener and waiting for the thread in accept
    HANDLE waiting = CreateThread(nullptr, 0, accept_until_closed, (void*)listener, 0, nullptr);
    REQUIRE(waiting);
    closesocket(listener);
    CHECK(WaitForSingleObject(waiting, 10000) == WAIT_OBJECT_0);
    DWORD code = 1;
    GetExitCodeThread(waiting, &code);
    CHECK(code == 0);
    CloseHandle(waiting);

    server_box_reset_for_test();
    closesocket(client);
    for (HANDLE h : {conn_r, conn_w, msg_r, msg_w}) CloseHandle(h);
    WSACleanup();
}
