// The join gate: one protocol value for all gameplay mods.
// A mod with `gate = true` in mod.toml is a gate mod. The loader derives one 32-bit value from the sorted ids and versions of the
// gate mods that loaded, patches the client's version store to send it, and makes the server compare it (a mid hook that rewrites
// the received version into the 3 the game's own compare wants). A client with another set of gate mods, another version of one,
// or none is refused by the game's own check. Every patch is made at checked bytes and undone by join_gate_set({}).
//
// A password ([server] password on the server, join_gate_password_set on the client) is mixed into that value, so a server with a
// password has a gate even with no gate mods. An address such a server has refused guard::kStrikeLimit times in
// guard::kStrikeWindowMs is shut out for the rest of that time, whether or not the server guard is on. It keeps strangers out and
// no more: the value is 32 bits over unencrypted TCP, so whoever can watch the traffic can send it again.
#pragma once
#include "common.h"

#include <array>

namespace kyubu::game {

struct GateMod {
    std::string id;
    std::string version;   // the semantic version as text
};

inline constexpr uint32_t kVanillaGateVersion = 3;   // what a vanilla client sends and a vanilla server accepts

// The value for a set of gate mods; the same for every load order. 0 for an empty set (no gate). Never 0, 3 or 17.
uint32_t gate_value(std::vector<GateMod> mods);

// What is sent and compared: `mods_value` (gate_value, 0 for none) without a password, else a hash of both that is never 0, 3,
// 17 or `mods_value`. Mods and listings see `mods_value` alone.
uint32_t join_wire_value(uint32_t mods_value, const std::string& password);

// The little-endian bytes the game stores and sends.
std::array<uint8_t, 4> gate_bytes(uint32_t value);

// Client: the store `mov dword [ebp+disp], 3` (C7 85 disp32 03 00 00 00) of Net::connectVersionSite. True when the 10 bytes at
// `site` are that store with the vanilla 3; `imm_offset` is the offset of the immediate (6).
bool gate_client_bytes_ok(const uint8_t* site, size_t len, size_t* imm_offset);

// Server: the compare `cmp dword [ebp+disp], 3` (83 BD disp32 03) of Net::acceptVersionSite. True when the 7 bytes at `site` are
// that compare; `disp` is the stack slot of the version the client sent.
bool gate_server_bytes_ok(const uint8_t* site, size_t len, int32_t* disp);

// What the server writes into the received-version slot before the compare: the gate value becomes the 3 the compare wants,
// the vanilla 3 becomes 0 (so it is refused), any other value stays (and is refused).
uint32_t gate_accept_slot(uint32_t received, uint32_t gate);

// Installs the gate for these mods on the running host (client patch, server hook), after undoing the earlier one. An empty set
// with no password removes it. Returns the mods' value now in force (0: none). Does nothing when the host's sites are unavailable
// (logged); a server whose password cannot be enforced then lets nobody in (join_gate_admit).
uint32_t join_gate_set(const std::vector<GateMod>& mods);
uint32_t join_gate_value();
std::vector<GateMod> join_gate_mods();   // the set last given to join_gate_set

// Client: the password of the server the game connects to next ("" for none). It is held until a connection made with it ends,
// or it is set again. False, with nothing held, when the version the game sends could not be patched.
bool join_gate_password_set(const std::string& password);
// Client, from the import hooks: a connection was made, and one was closed.
void join_gate_connected(uintptr_t socket);
void join_gate_disconnected(uintptr_t socket);

// Server, from the accept hook: false when this connection must be closed at once: its address is shut out, or the server has a
// password it cannot enforce. `addr` is IPv4 in network order, as the socket gives it.
bool join_gate_admit(uintptr_t socket);
bool join_gate_admit_address(uint32_t addr, uint64_t now_ms);
// Server with a password: this address was refused at the version compare.
void join_gate_refused(uint32_t addr, uint64_t now_ms);

}  // namespace kyubu::game
