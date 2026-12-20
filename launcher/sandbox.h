// The Windows side of the server's sandbox: the AppContainer profile, the folder permissions, and starting Server.exe in
// it. No administrator, account or password; no permission changes outside the server folder.
#pragma once
#include <windows.h>

#include <string>

namespace kyubox {

// The sandbox's own SID, making the per-user profile when there is none yet. Free with FreeSid. Null with *error set.
PSID sandbox_sid(const std::wstring& name, std::string* error);
void sandbox_forget(const std::wstring& name);

// The sandbox may read all of the folder, and change only kWritable and kWritableFiles (box_core.h), made when missing.
bool sandbox_allow(const std::wstring& folder, PSID sid, std::string* error);
// Takes the sandbox's permissions off the folder again.
bool sandbox_revoke(const std::wstring& folder, PSID sid, std::string* error);

// A running Server.exe and the launcher's ends of its pipes. Closing the job ends it.
struct Child {
    HANDLE process = nullptr, job = nullptr;
    DWORD pid = 0;
    HANDLE input = nullptr;         // its standard input
    HANDLE output = nullptr;        // its standard output and error
    HANDLE connections = nullptr;   // to it: accepted sockets
    HANDLE messages = nullptr;      // from it: "listening", "taken", "restart"
    HWINSTA station = nullptr;      // its window station and desktop: they last only while someone holds them
    HDESK desktop = nullptr;
};
bool sandbox_start(const std::wstring& folder, PSID sid, Child* child, std::string* error);
void sandbox_close(Child* child);

}  // namespace kyubox
