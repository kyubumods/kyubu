#include <winsock2.h>

#include "join_gate.h"

#include "hooks.h"
#include "loader.h"
#include "log.h"
#include "server_guard.h"
#include "server_guard_core.h"
#include "sha256.h"
#include "symbols.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>

namespace kyubu::game {

namespace {

constexpr const char* kClientSite = "Net::connectVersionSite";
constexpr const char* kServerSite = "Net::acceptVersionSite";

std::mutex g_mu;
uint32_t g_value = 0;                 // the mods' value in force
KyubuId g_patch = 0, g_hook = 0;
std::vector<GateMod> g_mods;          // the last set, for a password set later
std::string g_password;               // client
uintptr_t g_password_socket = 0;      // client: the connection made with it
std::atomic<bool> g_counted{false};   // server: a password is in force, so refusals are counted
std::atomic<bool> g_closed{false};    // server: a password that cannot be enforced
std::mutex g_refused_mu;
guard::Addresses g_refused;           // used for its strikes alone; apart from the guard's, which may be off
std::atomic<uint32_t> g_gate{0};   // read by the server hook
std::atomic<int32_t> g_disp{0};    // the stack slot the server hook rewrites
std::atomic<int> g_logged{0};

// The socket's IPv4 address, 0 when it has none.
uint32_t peer_of(uintptr_t s) {
    sockaddr_in peer{};
    int len = sizeof peer;
    return ::getpeername((SOCKET)s, (sockaddr*)&peer, &len) == 0 && peer.sin_family == AF_INET ? peer.sin_addr.s_addr : 0;
}

void on_accept(KyubuCpuContext* ctx) {
    const uint32_t gate = g_gate.load();
    if (!gate) return;
    uint32_t* slot = reinterpret_cast<uint32_t*>(ctx->ebp + g_disp.load());
    const uint32_t received = *slot;
    const uint32_t stored = gate_accept_slot(received, gate);
    *slot = stored;
    const bool accepted = stored == kVanillaGateVersion;
    if (g_counted.load()) {   // the values are not logged: with a password, the value a client sends is what lets it in
        const uint32_t addr = peer_of(ctx->ebx);   // the accept loop holds the accepted socket in ebx here
        if (!accepted) join_gate_refused(addr, GetTickCount64());
        if (g_logged.fetch_add(1) < 20)
            KINFO("join gate: client %s: %s", guard::address_text(addr).c_str(), accepted ? "accepted" : "refused (password or gate mods)");
        return;
    }
    if (g_logged.fetch_add(1) < 20)
        KINFO("join gate: client version 0x%08X: %s", (unsigned)received, accepted ? "accepted" : "refused");
}

void undo_locked() {
    if (g_patch) Hooks::get().remove("kyubu", g_patch);
    if (g_hook) Hooks::get().remove("kyubu", g_hook);
    g_patch = g_hook = 0;
    g_gate = 0;
    g_value = 0;
    g_counted = false;
    g_closed = false;
}

}  // namespace

uint32_t gate_value(std::vector<GateMod> mods) {
    if (mods.empty()) return 0;
    std::sort(mods.begin(), mods.end(), [](const GateMod& a, const GateMod& b) {
        return a.id != b.id ? a.id < b.id : a.version < b.version;
    });
    uint32_t h = 2166136261u;   // FNV-1a over "id@version;" in sorted order
    auto feed = [&](const std::string& s) {
        for (unsigned char c : s) { h ^= c; h *= 16777619u; }
    };
    for (const GateMod& m : mods) { feed(m.id); feed("@"); feed(m.version); feed(";"); }
    // 0 means "no gate", 3 is the vanilla version and 17 the refusal reply: move off them
    while (h == 0 || h == kVanillaGateVersion || h == 17) h += 0x9E3779B1u;
    return h;
}

std::array<uint8_t, 4> gate_bytes(uint32_t v) {
    return {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
}

bool gate_client_bytes_ok(const uint8_t* s, size_t len, size_t* imm_offset) {
    if (len < 10 || s[0] != 0xC7 || s[1] != 0x85) return false;
    static const uint8_t three[4] = {3, 0, 0, 0};
    if (memcmp(s + 6, three, 4) != 0) return false;
    if (imm_offset) *imm_offset = 6;
    return true;
}

bool gate_server_bytes_ok(const uint8_t* s, size_t len, int32_t* disp) {
    if (len < 7 || s[0] != 0x83 || s[1] != 0xBD || s[6] != 0x03) return false;
    int32_t d;
    memcpy(&d, s + 2, 4);
    if (d >= 0) return false;   // a local of the accept loop
    if (disp) *disp = d;
    return true;
}

uint32_t join_wire_value(uint32_t mods_value, const std::string& password) {
    if (password.empty()) return mods_value;
    const uint8_t tag[] = "kyubu-join";   // with its end byte
    const auto mods = gate_bytes(mods_value);
    Sha256 sha;
    sha.update(tag, sizeof tag);
    sha.update(mods.data(), mods.size());
    sha.update(password.data(), password.size());
    uint8_t d[32];
    sha.final(d);
    uint32_t h = d[0] | (d[1] << 8) | (d[2] << 16) | ((uint32_t)d[3] << 24);
    while (h == 0 || h == kVanillaGateVersion || h == 17 || h == mods_value) h += 0x9E3779B1u;
    return h;
}

uint32_t gate_accept_slot(uint32_t received, uint32_t gate) {
    if (received == gate) return kVanillaGateVersion;
    if (received == kVanillaGateVersion) return 0;
    return received;
}

namespace {

// Puts the gate for g_mods and the password in force. True when nothing is needed or the value is in place.
bool install_locked() {
    undo_locked();
    const bool server = L().host.host == KY_HOST_SERVER;
    const std::string password = server ? L().config.server_password : g_password;
    const std::string problem = server ? L().config.server_password_problem : std::string();
    if (!problem.empty()) {
        g_closed = true;
        server_say(KY_LOG_ERROR, "server password: " + problem + ". NOBODY CAN JOIN until kyubu/config.toml is put right.");
    }
    const uint32_t mods_value = gate_value(g_mods);
    const uint32_t wire = join_wire_value(mods_value, password);
    if (!wire) return true;
    const char* name = server ? kServerSite : kClientSite;
    auto failed = [&](const std::string& why) {
        KERROR("join gate: %s: the gate is NOT in force (%s)", why.c_str(),
               server ? "this server takes vanilla clients" : "this client can join vanilla servers");
        undo_locked();
        if (server && (!password.empty() || !problem.empty())) {
            g_closed = true;
            server_say(KY_LOG_ERROR, "server password: it cannot be enforced (" + why + "). NOBODY CAN JOIN.");
        }
        return false;
    };
    // addr() resolves the symbol against its full signature; the bytes are checked again below
    const uintptr_t site = SymbolTable::get().addr(name);
    if (!site) return failed(std::string(name) + " is unavailable on this build");
    const uint8_t* p = reinterpret_cast<const uint8_t*>(site);
    std::string err;
    if (server) {
        int32_t disp = 0;
        if (!gate_server_bytes_ok(p, 7, &disp)) return failed(std::string("the bytes at ") + name + " are not the version compare");
        g_disp = disp;
        g_gate = wire;
        g_counted = !password.empty();
        if (Hooks::get().hook_mid("kyubu", site, KY_SIDE_SERVER, on_accept, &g_hook, &err) != KY_OK)
            return failed(std::string("cannot hook ") + name + ": " + err);
    } else {
        size_t off = 0;
        if (!gate_client_bytes_ok(p, 10, &off)) return failed(std::string("the bytes at ") + name + " are not the version store");
        const auto b = gate_bytes(wire);
        if (Hooks::get().patch("kyubu", site + off, b.data(), 4, &g_patch, &err) != KY_OK)
            return failed(std::string("cannot patch ") + name + ": " + err);
    }
    g_value = mods_value;
    std::string ids;
    for (const GateMod& m : g_mods) ids += (ids.empty() ? "" : ", ") + m.id + " " + m.version;
    if (!password.empty()) {
        if (server) server_say(KY_LOG_INFO, "server password: set (a client without it is refused)");
        KINFO("join gate: a password is in force%s%s", ids.empty() ? "" : " with the gate mods ", ids.c_str());
    } else {
        KINFO("join gate: version 0x%08X in force for %s (%s)", (unsigned)mods_value, ids.c_str(),
              server ? "clients with other gate mods are refused" : "vanilla servers refuse this client");
    }
    return true;
}

}  // namespace

uint32_t join_gate_set(const std::vector<GateMod>& mods) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_mods = mods;
    install_locked();
    return g_value;
}

uint32_t join_gate_value() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_value;
}

std::vector<GateMod> join_gate_mods() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_mods;
}

bool join_gate_password_set(const std::string& password) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_password_socket = 0;
    g_password = password;
    if (install_locked() || password.empty()) return true;
    g_password.clear();
    install_locked();   // the gate mods' value on its own, as it was
    return false;
}

void join_gate_connected(uintptr_t socket) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_password.empty()) g_password_socket = socket;
}

void join_gate_disconnected(uintptr_t socket) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_password_socket || socket != g_password_socket) return;
    g_password_socket = 0;
    g_password.clear();
    install_locked();
}

bool join_gate_admit(uintptr_t socket) { return join_gate_admit_address(peer_of(socket), GetTickCount64()); }

bool join_gate_admit_address(uint32_t addr, uint64_t now_ms) {
    if (g_closed.load()) return false;
    if (!g_counted.load()) return true;
    std::lock_guard<std::mutex> lk(g_refused_mu);
    return !g_refused.shut_out(addr, now_ms);
}

void join_gate_refused(uint32_t addr, uint64_t now_ms) {
    std::lock_guard<std::mutex> lk(g_refused_mu);
    const bool was = g_refused.shut_out(addr, now_ms);
    g_refused.strike(addr, now_ms);
    if (!was && g_refused.shut_out(addr, now_ms))
        server_say(KY_LOG_WARN, "server password: " + guard::address_text(addr) + " was refused " + std::to_string(guard::kStrikeLimit) +
                                    " times: its connections are closed for up to " +
                                    std::to_string(guard::kStrikeWindowMs / 60000) + " minutes");
}

}  // namespace kyubu::game
