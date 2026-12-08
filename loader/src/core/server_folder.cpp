#include "server_folder.h"

#include "loader.h"
#include "log.h"

namespace kyubu {

SharedServer shared_server_decision(const SharedServerInputs& in) {
    if (!in.server_host || in.has_marker) return SharedServer::None;
    if (in.flag || in.env || in.allow_config || in.developer || !in.interactive) return SharedServer::WarnOnly;
    return SharedServer::Ask;
}

std::string shared_server_text() {
    return "This server would use the same mods, settings and worlds as your game.\n\n"
           "To host a server of its own, close this and run Server_setup.cmd (in the Cube World folder). It makes a separate "
           "server folder; start the server from there.\n\n"
           "Start the server here anyway?";
}

namespace {

// A visible window station: not a service, not a scheduled task with no desktop.
bool has_desktop() {
    HWINSTA ws = GetProcessWindowStation();
    if (!ws) return false;
    USEROBJECTFLAGS f{};
    DWORD need = 0;
    if (!GetUserObjectInformationW(ws, UOI_FLAGS, &f, sizeof f, &need)) return true;   // cannot tell: ask
    return (f.dwFlags & WSF_VISIBLE) != 0;
}

}  // namespace

bool shared_server_check() {
    Loader& l = L();
    SharedServerInputs in;
    in.server_host = l.host.host == KY_HOST_SERVER;
    in.has_marker = file_exists(join_path(l.kyubu_dir, kServerMarkerFile));
    in.flag = l.has_arg(kSharedServerArg);
    char env[8] = {};
    in.env = GetEnvironmentVariableA(kSharedServerEnv, env, sizeof env) > 0 && env[0] == '1';
    in.allow_config = l.config.allow_shared_server;
    in.developer = l.dev_mode || l.test_mode;
    in.interactive = has_desktop();
    switch (shared_server_decision(in)) {
        case SharedServer::None: return true;
        case SharedServer::WarnOnly:
            KWARN("this Server.exe runs from a folder that is not a server folder: it shares mods, settings and worlds with the game "
                  "(run Server_setup.cmd to make a separate one; no question asked: %s)",
                  in.flag ? "--kyubu-shared-server" : in.env ? "KYUBU_SHARED_SERVER" : in.allow_config ? "allow_shared" : in.developer ? "dev or test mode" : "no desktop");
            return true;
        case SharedServer::Ask: break;
    }
    KWARN("Server.exe started from a folder that is not a server folder; asking whether to go on");
    const std::wstring text = widen(shared_server_text());
    const int answer = MessageBoxW(nullptr, text.c_str(), L"Kyubu - separate server?", MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING | MB_SETFOREGROUND);
    if (answer == IDYES) {
        SetEnvironmentVariableA(kSharedServerEnv, "1");   // a restart of this server inherits it
        KINFO("the player chose to start the shared server");
        return true;
    }
    KINFO("the player chose not to start the shared server; ending the process");
    return false;
}

}  // namespace kyubu
