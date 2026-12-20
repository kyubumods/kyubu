// Server.exe tells a game that asks on its port what it is: the text a mod handed over (server_info_set; ServerX's
// name, description, players and mods). Asked: uint32 kInfoQuery, uint32 format; answered: uint32 kInfoQuery, uint32 n,
// n bytes, then the connection is closed. A join's first number is the game's hello, never kInfoQuery, so a question
// is told apart from a join without reading a byte the game needs; the game, the bans' and the guard's counts never see one.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace kyubu {

inline constexpr uint32_t kInfoQuery = 0x4E49594Bu;   // the bytes "KYIN"
inline constexpr size_t kInfoBytes = 4096;
inline constexpr uint32_t kInfoWaitMs = 2000;          // for a connection's first bytes; a game sends its hello at once
inline constexpr uint64_t kInfoGapMs = 1000;           // between two answers to one address (not this PC's)

void server_info_set(std::string_view info);
std::string server_info_get();

// What is sent back: the header, then the text.
std::string server_info_reply(std::string_view info);

// One answer an address a kInfoGapMs at most; remembers no more than kAddresses of them.
class InfoGaps {
public:
    static constexpr size_t kAddresses = 1024;
    bool allow(uint32_t addr, uint64_t now_ms);
private:
    struct Entry {
        uint32_t addr;
        uint64_t at;
    };
    Entry seen_[kAddresses] = {};
    size_t used_ = 0;
};

// Called where the game accepts a connection: true when it is not the game's (a question, now answered, or a connection
// closed before it sent a byte), and is to be closed. Waits up to kInfoWaitMs for the first bytes.
bool server_info_took(uintptr_t s);

void server_info_reset_for_test();

}  // namespace kyubu
