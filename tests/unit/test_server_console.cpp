// Typed commands in Server.exe, and the message when it starts outside a server folder.
#include "doctest.h"

#include "config_edit.h"
#include "console.h"
#include "server_console.h"
#include "server_folder.h"

using namespace kyubu;

TEST_CASE("server console: the splitter yields whole lines") {
    LineSplitter s;
    auto feed = [&](const std::string& t) { return s.feed(t.data(), t.size()); };
    CHECK(feed("help\r\nconf") == std::vector<std::string>{"help"});
    CHECK(s.pending());
    CHECK(feed("ig a b\n\nq\n") == std::vector<std::string>{"config a b", "", "q"});
    CHECK_FALSE(s.pending());
    CHECK(feed("no end").empty());
    CHECK(s.pending());
}

TEST_CASE("server console: a line goes to the game or to the console") {
    auto is_cmd = [](const std::string& w) { return w == "config" || w == "stop" || w == "quit_demo"; };
    CHECK(route_line("", is_cmd) == LineRoute::Game);
    CHECK(route_line("   ", is_cmd) == LineRoute::Game);
    CHECK(route_line("Q", is_cmd) == LineRoute::Game);       // the game's own quit key
    CHECK(route_line("q", is_cmd) == LineRoute::Game);
    CHECK(route_line("quit", is_cmd) == LineRoute::Command);   // answered; in the real console quit is a command
    CHECK(route_line("Q now", is_cmd) == LineRoute::Command);
    CHECK(route_line("config ascent difficulty hard", is_cmd) == LineRoute::Command);
    CHECK(route_line("stop", is_cmd) == LineRoute::Command);
    CHECK(route_line("quit_demo now", is_cmd) == LineRoute::Command);   // a command beats the quit key
    CHECK(route_line("confg x", is_cmd) == LineRoute::Command);          // a typo is answered, not swallowed
}

TEST_CASE("server console: queued lines run through the console, in order, a few at a time") {
    server_console_reset_for_test();
    std::vector<std::string> seen;
    Console::get().reg_builtin("srvtest", "test command", false, [&](const std::string& args, auto& print) {
        seen.push_back(args);
        print("ran " + args);
    });
    for (int i = 0; i < 10; ++i) server_console_push_for_test("srvtest " + std::to_string(i));
    std::vector<std::string> out;
    server_console_drain_with(8, [&](const std::string&, const std::string& o) { out.push_back(o); });
    CHECK(seen.size() == 8);
    CHECK(seen.front() == "0");
    CHECK(seen.back() == "7");
    CHECK(out.front() == "ran 0");
    CHECK(server_console_pending_for_test() == 2);
    server_console_drain_with(8, [&](const std::string&, const std::string&) {});
    CHECK(server_console_pending_for_test() == 0);
    CHECK(seen.size() == 10);
    Console::get().remove("srvtest");
}

TEST_CASE("server console: an unknown command is answered") {
    server_console_reset_for_test();
    server_console_push_for_test("nosuchcmd 1");
    std::vector<std::string> out;
    server_console_drain_with(8, [&](const std::string&, const std::string& o) { out.push_back(o); });
    REQUIRE(out.size() == 1);
    CHECK(out[0].find("unknown command 'nosuchcmd'") != std::string::npos);
}

TEST_CASE("shared server: when the message is shown") {
    SharedServerInputs in;
    in.server_host = true;
    CHECK(shared_server_decision(in) == SharedServer::Ask);                       // the game's own folder, a player at a desktop
    SharedServerInputs c = in;
    c.server_host = false;
    CHECK(shared_server_decision(c) == SharedServer::None);                       // Cube.exe never asks
    c = in; c.has_marker = true;
    CHECK(shared_server_decision(c) == SharedServer::None);                       // a server folder made by Server_setup
    for (int k = 0; k < 5; ++k) {
        c = in;
        (k == 0 ? c.flag : k == 1 ? c.env : k == 2 ? c.allow_config : k == 3 ? c.developer : c.interactive) = (k == 4 ? false : true);
        CHECK(shared_server_decision(c) == SharedServer::WarnOnly);                // --flag, env, config, dev/test, no desktop
    }
    CHECK(shared_server_text().find("Server_setup.cmd") != std::string::npos);
}

TEST_CASE("kyubu command: one key of config.toml changes and the rest stays") {
    const std::string cfg =
        "# Kyubu configuration.\n[loader]\n# Developer mode.\ndev_mode = false   # keep off\nlog_level = \"info\"\n\n"
        "[crash]\non_mod_crash = \"ask\"\n\n[mods.ascent]\nenabled = true\n";
    std::string t = toml_set_in_section(cfg, "loader", "log_level", "\"debug\"");
    CHECK(t == "# Kyubu configuration.\n[loader]\n# Developer mode.\ndev_mode = false   # keep off\nlog_level = \"debug\"\n\n"
               "[crash]\non_mod_crash = \"ask\"\n\n[mods.ascent]\nenabled = true\n");
    t = toml_set_in_section(cfg, "loader", "dev_mode", "true");
    CHECK(t.find("dev_mode = true   # keep off\n") != std::string::npos);        // the comment and its gap stay
    t = toml_set_in_section(cfg, "mods.ascent", "enabled", "false");
    CHECK(t.find("[mods.ascent]\nenabled = false\n") != std::string::npos);
    CHECK(t.find("on_mod_crash = \"ask\"") != std::string::npos);
    // a missing key joins its section after the last key; a missing section goes at the end
    t = toml_set_in_section(cfg, "crash", "extra", "1");
    CHECK(t.find("on_mod_crash = \"ask\"\nextra = 1\n\n[mods.ascent]") != std::string::npos);
    t = toml_set_in_section(cfg, "server", "allow_shared", "true");
    CHECK(t == cfg + "\n[server]\nallow_shared = true\n");
    // CRLF files stay CRLF; an empty file gets the section
    t = toml_set_in_section("[loader]\r\nlog_level = \"info\"\r\n", "loader", "log_level", "\"warn\"");
    CHECK(t == "[loader]\r\nlog_level = \"warn\"\r\n");
    CHECK(toml_set_in_section("", "mods.x", "enabled", "false") == "[mods.x]\nenabled = false\n");
    // a commented-out header is not a header
    t = toml_set_in_section("# [mods.x]\n", "mods.x", "enabled", "true");
    CHECK(t == "# [mods.x]\n\n[mods.x]\nenabled = true\n");
    // a '#' inside a string is not a comment
    t = toml_set_in_section("[loader]\nconsole_key = \"a#b\" # c\n", "loader", "console_key", "\"f1\"");
    CHECK(t == "[loader]\nconsole_key = \"f1\" # c\n");
}

TEST_CASE("kyubu command: keys and their values are checked") {
    const LoaderKey* k = find_loader_key("log_level");
    REQUIRE(k);
    CHECK(find_loader_key("loader.log_level") == k);
    CHECK(find_loader_key("nope") == nullptr);
    std::string err;
    CHECK(loader_key_literal(*k, "debug", &err) == "\"debug\"");
    CHECK(loader_key_literal(*k, "loud", &err).empty());
    CHECK(err.find("one of: debug, info, warn, error") != std::string::npos);
    const LoaderKey* d = find_loader_key("dev_mode");
    REQUIRE(d);
    CHECK(loader_key_literal(*d, "true", &err) == "true");
    CHECK(loader_key_literal(*d, "yes", &err).empty());
    CHECK(find_loader_key("console_key")->client_only);
    CHECK(find_loader_key("log_level")->applies_now);
}
