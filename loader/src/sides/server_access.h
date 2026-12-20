// Kick and ban (Server.exe): the console commands players, kick, ban, bans and unban, and the bans of kyubu/bans.toml.
//
// A ban is by IPv4 address and is refused when the connection is accepted. A changed address or a VPN gets around it; a server
// password is the answer to that. Only the server's console takes the commands, and none of this needs the server guard.
#pragma once
#include "common.h"

#include <functional>
#include <mutex>

namespace kyubu::access {

inline constexpr const char* kBansFile = "bans.toml";   // in <folder>/kyubu/

struct Ban {
    uint32_t addr = 0;   // IPv4 in network order, as a socket gives it
    std::string name;    // the player's name when banned: printable ASCII
};

// The text as dotted numbers ("203.0.113.5"); false for anything else.
bool parse_address(const std::string& text, uint32_t* addr);
// A name a client chose, as it is printed and stored: printable ASCII, anything else is '?'.
std::string printable_name(const std::string& name);

class BanList {
public:
    // Replaces the list with the file's text (empty: no bans). False, and why, when it is not a ban list: the list is unchanged.
    bool parse(const std::string& text, std::string* why);
    std::string text() const;
    bool banned(uint32_t addr) const;
    bool add(uint32_t addr, const std::string& name);   // false when the address is already there
    bool remove(size_t index);
    const std::vector<Ban>& all() const { return bans_; }

private:
    std::vector<Ban> bans_;
};

// The server's bans: read at boot, written by ban and unban. A file that is there and cannot be read lets nobody in and is
// never written over. `say` gets what the host must know.
class Bans {
public:
    using Say = std::function<void(bool error, const std::string& text)>;
    void load(const std::string& path, const Say& say);
    bool usable() const;                                 // false: the file cannot be read
    bool admit(uint32_t addr) const;
    std::vector<Ban> all() const;
    // Both save the file; *saved is false when that failed (the change holds until the server stops).
    bool add(uint32_t addr, const std::string& name, bool* saved);
    bool remove(size_t index, Ban* removed, bool* saved);

private:
    bool save_locked() const;
    mutable std::mutex mu_;
    std::string path_;
    BanList list_;
    bool broken_ = false;
};
Bans& server_bans();

struct Player {
    uint32_t number = 0;   // the creature id, 1 to 10
    std::string name;
    uintptr_t socket = 0;
};
// What the commands need of the running server.
struct Host {
    // The joined players. False, and why, when they cannot be listed.
    std::function<bool(std::vector<Player>* out, std::string* why)> players;
    std::function<std::vector<uintptr_t>()> connections;   // every open connection, joined or not
    std::function<uint32_t(uintptr_t)> address;            // 0 when the socket has none
    std::function<void(uintptr_t)> drop;
};
// Runs `command` (players, kick, ban, bans, unban) with the rest of its line.
void run_command(const std::string& command, const std::string& args, Bans& bans, const Host& host,
                 const std::function<void(const std::string&)>& print);

// Ends a connection from any thread: it is shut down and a read of it that is waiting returns. The socket is not closed.
void drop_socket(uintptr_t socket);
// The socket's IPv4 address, 0 when it has none.
uint32_t peer_address(uintptr_t socket);

// From the accept hook: false when this connection's address is banned (logged, once per address in 10 s).
bool bans_admit(uintptr_t socket);

}  // namespace kyubu::access
