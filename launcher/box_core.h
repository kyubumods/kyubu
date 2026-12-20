// The server launcher's rules that need no sandbox to test: its options, which typed lines it applies itself, what it
// prints of the server's output, and what it refuses to open up. Everything that comes from the server is untrusted.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace kyubox {

inline constexpr uint16_t kDefaultPort = 12345;   // the port the game joins

struct Options {
    uint16_t port = kDefaultPort;
    bool local = false;    // listen on this PC only
    bool router = false;   // ask the router to open the port
    bool remove = false;   // undo what the launcher set up, and end
    std::wstring state;    // a file the sandbox cannot write: what was asked of the router, to take back after a crash
    std::string error;
};
Options parse_options(const std::vector<std::wstring>& args);

// The folders of the server folder the sandbox may change, and the files it may change in a folder it may only read (made
// empty if missing); all else in it it may only read.
extern const std::vector<std::wstring> kWritable;
extern const std::vector<std::wstring> kWritableFiles;

// The sandbox's name for a server folder: one per folder, so one server cannot reach another's.
std::wstring profile_name(const std::wstring& folder);

// Why the launcher must not open this folder up to a sandbox ("" when it may). A link (junction or symbolic link), or a
// writable file, or a file in a writable folder, that has a second name elsewhere would carry the permission somewhere else.
std::string tree_problem(const std::wstring& folder);

// What the server could have left for a person to open, made harmless. Only while nothing of the sandbox runs: it could
// otherwise swap a folder for a link while this renames in it.
struct Disarmed {
    std::vector<std::wstring> renamed;   // relative to the server folder, as they were named
    std::vector<std::wstring> failed;    // not renamed or not marked: not to be opened
};
// Whether opening a file of this name (or showing its folder) may do more than show it.
bool runs_when_opened(const std::wstring& name);
// In the writable folders and files: renames each such file or folder to end in ".blocked", and marks every file as one from
// the internet (Mark-of-the-Web), so that Windows may still warn of what the names miss. Links are not followed.
Disarmed disarm(const std::wstring& folder);

// The server's bytes as the launcher prints them: control characters but tab and line ends become '?'.
std::string printable(const char* data, size_t n);

// The lines of the server's messages ("listening", "taken", "restart"). A longer line than that allows is dropped.
class Messages {
public:
    static constexpr size_t kLimit = 16;
    std::vector<std::string> feed(const char* data, size_t n);
private:
    std::string partial_;
    bool too_long_ = false;
};

// A typed line that changes what the sandbox can only read (kyubu/config.toml): the launcher applies it, as it comes from
// the person at the keyboard. Every other line goes to the server.
struct Typed {
    bool ours = false;
    std::string section, key, literal;   // what to write; empty when `reply` says why nothing is written
    std::string reply;
};
Typed typed_line(const std::string& line);

}  // namespace kyubox
