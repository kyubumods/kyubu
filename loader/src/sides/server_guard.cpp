#include <winsock2.h>

#include "server_guard.h"

#include <cstring>
#include <map>
#include <memory>
#include <mutex>

#include "cubeworld/functions.h"
#include "guard.h"
#include "hooks.h"
#include "loader.h"
#include "log.h"
#include "net_transport.h"
#include "server_guard_core.h"
#include "symbols.h"

namespace kyubu {

namespace {

struct Conn {
    explicit Conn(uint32_t a, bool kyubu_packets) : addr(a), stream(kyubu_packets) {}
    uint32_t addr;
    bool local = false;                // 127.x.x.x: the host's own PC, outside the per-address book
    uint64_t hello_by = 0;             // the whole hello must have arrived by then (each read's limit is what is left)
    guard::Stream stream;
    guard::Budget budget;
    uint64_t packets = 0, chats = 0;   // the stream's counts at the last budget check
    bool hello_cleared = false;        // the hello's receive time limit is off
    bool dropped = false;
};

std::mutex g_mu;
std::map<uintptr_t, std::unique_ptr<Conn>> g_conns;
guard::Addresses g_addresses;
std::map<uint32_t, uint64_t> g_quiet_until;   // refusals at accept are logged once per address in 10 s
bool g_on = false;       // checking connections
bool g_active = false;   // checking, and every part is installed
std::string g_why = "not installed";
KyubuId g_patch = 0;

uint64_t now_ms() { return GetTickCount64(); }

void set_timeout(uintptr_t s, DWORD ms) { ::setsockopt((SOCKET)s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&ms, sizeof ms); }

// With g_mu held. Ends the connection: the game's read fails and it closes the socket itself.
int drop(uintptr_t s, Conn& c, const std::string& why) {
    if (!c.dropped) {
        c.dropped = true;
        if (!c.local) g_addresses.strike(c.addr, now_ms());
        server_say(KY_LOG_WARN, "server guard: dropped " + guard::address_text(c.addr) + ": " + why);
        ::shutdown((SOCKET)s, SD_BOTH);
    }
    WSASetLastError(WSAECONNABORTED);
    return SOCKET_ERROR;
}

// The chat relay: the 14 bytes at the site become a call to this code, which does what they did unless the slot holds no
// connection, and then only drops the pushed argument.
bool install_chat_relay(std::string* why) {
    const uintptr_t site = verified_symbol(CW_SYM_Net_chatRelayPushSite, why);
    if (!site) return false;
    static const uint8_t expect[10] = {0x8B, 0x0C, 0xB0, 0x81, 0xC1, 0x90, 0x00, 0x00, 0x00, 0xE8};
    uint8_t have[14];
    if (!safe_read(site, have, sizeof have) || memcmp(have, expect, sizeof expect) != 0) {
        *why = "the chat relay's code is not as mapped";
        return false;
    }
    int32_t rel;
    memcpy(&rel, have + 10, 4);
    const uintptr_t push = site + 14 + rel;
    auto* stub = (uint8_t*)VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!stub) {
        *why = "no memory for the chat relay";
        return false;
    }
    const uint8_t code[] = {
        0x8B, 0x0C, 0xB0,                     // mov ecx, [eax+esi*4]
        0x85, 0xC9,                           // test ecx, ecx
        0x74, 0x0B,                           // jz .none
        0x81, 0xC1, 0x90, 0x00, 0x00, 0x00,   // add ecx, 0x90
        0xE9, 0, 0, 0, 0,                     // jmp push_back (it returns to the site's caller with ret 4)
        0xC2, 0x04, 0x00,                     // .none: ret 4
    };
    memcpy(stub, code, sizeof code);
    const int32_t to_push = (int32_t)(push - ((uintptr_t)stub + 18));
    memcpy(stub + 14, &to_push, 4);
    DWORD old;
    VirtualProtect(stub, 64, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), stub, 64);
    uint8_t call[14];
    memset(call, 0x90, sizeof call);
    call[0] = 0xE8;
    const int32_t to_stub = (int32_t)((uintptr_t)stub - (site + 5));
    memcpy(call + 1, &to_stub, 4);
    std::string err;
    if (Hooks::get().patch("kyubu", site, call, sizeof call, &g_patch, &err) != KY_OK) {
        *why = "the chat relay is not patched: " + err;
        VirtualFree(stub, 0, MEM_RELEASE);
        return false;
    }
    FlushInstructionCache(GetCurrentProcess(), (void*)site, sizeof call);
    return true;
}

}  // namespace

// To the log and to the server's console window.
void server_say(KyubuLogLevel level, const std::string& text) {
    if (level >= KY_LOG_ERROR) KERROR("%s", text.c_str());
    else if (level >= KY_LOG_WARN) KWARN("%s", text.c_str());
    else KINFO("%s", text.c_str());
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!out || out == INVALID_HANDLE_VALUE) return;
    const std::string line = "[Kyubu] " + text + "\r\n";
    DWORD n = 0;
    WriteFile(out, line.data(), (DWORD)line.size(), &n, nullptr);
}

void server_guard_install(bool imports_ok) {
    if (!L().config.server_guard) {
        g_on = g_active = false;
        g_why = "turned off ([server] guard = false)";
        server_say(KY_LOG_WARN, "server guard: OFF ([server] guard = false in kyubu/config.toml). This server does not check what clients send.");
        return;
    }
    std::string why;
    g_on = imports_ok;
    if (!imports_ok) why = "the network imports of Server.exe are not hooked";
    else if (!install_chat_relay(&why)) {}
    g_active = g_on && why.empty();
    g_why = why;
    if (g_active)
        server_say(KY_LOG_INFO, "server guard: active (what clients send is checked; [server] guard in kyubu/config.toml)");
    else
        server_say(KY_LOG_ERROR, "server guard: NOT ACTIVE: " + why + ". This server is not protected against harmful client data" +
                              (g_on ? " (the checks that could be installed run)." : "."));
}

bool server_guard_active() { return g_active; }
std::string server_guard_why_not() { return g_active ? std::string() : g_why; }

bool server_guard_on_accept(uintptr_t s) {
    if (!g_on) return true;
    sockaddr_in peer{};
    int len = sizeof peer;
    const uint32_t addr = ::getpeername((SOCKET)s, (sockaddr*)&peer, &len) == 0 && peer.sin_family == AF_INET ? peer.sin_addr.s_addr : 0;
    const uint64_t now = now_ms();
    // A connection from this PC is not counted per address: whoever runs code here has no need of the network. The hello's
    // time limit, the checks and the budget still apply to it.
    const bool local = (addr & 0xFF) == 127;
    std::lock_guard<std::mutex> g(g_mu);
    std::string why;
    if (!local && !g_addresses.admit(addr, now, &why)) {
        uint64_t& quiet = g_quiet_until[addr];
        if (now >= quiet) {
            server_say(KY_LOG_WARN, "server guard: refused a connection from " + guard::address_text(addr) + ": " + why);
            quiet = now + 10000;
        }
        return false;
    }
    g_quiet_until.erase(addr);
    g_conns[s] = std::make_unique<Conn>(addr, NetTransport::get().installed());
    g_conns[s]->local = local;
    g_conns[s]->hello_by = now + guard::kHelloTimeoutMs;
    set_timeout(s, guard::kHelloTimeoutMs);
    return true;
}

bool server_guard_may_read(uintptr_t s) {
    if (!g_on) return true;
    std::lock_guard<std::mutex> g(g_mu);
    auto it = g_conns.find(s);
    return it == g_conns.end() || !it->second->dropped;
}

int server_guard_on_recv(uintptr_t s, const char* buf, int r) {
    if (!g_on) return r;
    const int err = r == SOCKET_ERROR ? WSAGetLastError() : 0;
    std::lock_guard<std::mutex> g(g_mu);
    auto it = g_conns.find(s);
    if (it == g_conns.end()) return r;
    Conn& c = *it->second;
    if (c.dropped) return drop(s, c, "");
    if (r == SOCKET_ERROR) {
        if (err == WSAETIMEDOUT && !c.stream.hello_done()) {
            if (!c.local) g_addresses.strike(c.addr, now_ms());
            server_say(KY_LOG_WARN, "server guard: closed a connection from " + guard::address_text(c.addr) + ": no hello within " +
                                 std::to_string(guard::kHelloTimeoutMs / 1000) + " s");
            c.dropped = true;
        }
        WSASetLastError(err);
        return r;
    }
    if (r <= 0) return r;
    if (!c.stream.feed((const uint8_t*)buf, (size_t)r)) return drop(s, c, c.stream.reason());
    if (!c.hello_cleared && c.stream.hello_done()) {
        set_timeout(s, 0);
        c.hello_cleared = true;
    } else if (!c.hello_cleared) {   // part of the hello: the next read may wait only for what is left of the time
        const uint64_t now = now_ms();
        if (now >= c.hello_by) return drop(s, c, "no hello within " + std::to_string(guard::kHelloTimeoutMs / 1000) + " s");
        set_timeout(s, (DWORD)(c.hello_by - now));
    }
    std::string why;
    const uint64_t p = c.stream.packets(), ch = c.stream.chats();
    if (!c.budget.spend(now_ms(), p - c.packets, (uint64_t)r, ch - c.chats, &why)) return drop(s, c, why);
    c.packets = p;
    c.chats = ch;
    return r;
}

bool server_guard_on_frame(uintptr_t s, uint32_t bytes) {
    if (!g_on) return true;
    std::lock_guard<std::mutex> g(g_mu);
    auto it = g_conns.find(s);
    if (it == g_conns.end()) return true;
    Conn& c = *it->second;
    std::string why;
    if (c.dropped) return false;
    if (!c.budget.spend(now_ms(), 0, bytes, 0, &why)) {
        drop(s, c, "Kyubu packets: " + why);
        return false;
    }
    return true;
}

void server_guard_on_close(uintptr_t s) {
    std::lock_guard<std::mutex> g(g_mu);
    auto it = g_conns.find(s);
    if (it == g_conns.end()) return;
    if (!it->second->local) g_addresses.closed(it->second->addr);
    g_conns.erase(it);
}

void server_guard_reset_for_test() {
    std::lock_guard<std::mutex> g(g_mu);
    g_conns.clear();
    g_addresses.clear();
    g_quiet_until.clear();
}

}  // namespace kyubu
