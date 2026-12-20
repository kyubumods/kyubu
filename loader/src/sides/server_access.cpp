#include <winsock2.h>

#include "server_access.h"

#include <algorithm>
#include <map>

#include "log.h"
#include "server_guard.h"
#include "server_guard_core.h"
#include "toml_config.h"

namespace kyubu::access {

bool parse_address(const std::string& text, uint32_t* addr) {
    uint32_t out = 0;
    size_t i = 0;
    for (int part = 0; part < 4; ++part) {
        if (part && (i >= text.size() || text[i++] != '.')) return false;
        uint32_t v = 0;
        size_t digits = 0;
        for (; i < text.size() && text[i] >= '0' && text[i] <= '9' && digits < 4; ++i, ++digits) v = v * 10 + (uint32_t)(text[i] - '0');
        if (!digits || digits > 3 || v > 255) return false;
        out |= v << (8 * part);   // network order: the first number is the first byte
    }
    if (i != text.size()) return false;
    *addr = out;
    return true;
}

std::string printable_name(const std::string& name) {
    std::string out = name.substr(0, 32);
    for (char& c : out)
        if ((unsigned char)c < 0x20 || (unsigned char)c > 0x7E) c = '?';
    return out;
}

namespace {

std::string quoted(const std::string& s) {   // a TOML basic string of printable ASCII
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') out.push_back('\\');
        out.push_back(c);
    }
    return out + "\"";
}

}  // namespace

bool BanList::parse(const std::string& text, std::string* why) {
    auto res = toml::parse(text);
    if (!res) {
        *why = fmt_toml_error(res.error());
        return false;
    }
    std::vector<Ban> out;
    for (auto&& [key, value] : res.table()) {
        const toml::array* entries = value.as_array();
        if (key.str() != "ban" || !entries) {
            *why = "it may hold [[ban]] entries only";
            return false;
        }
        for (const toml::node& n : *entries) {
            const toml::table* t = n.as_table();
            const auto address = t ? (*t)["address"].value<std::string>() : std::nullopt;
            Ban b;
            if (!address || !parse_address(*address, &b.addr)) {
                *why = "a [[ban]] entry has no address like \"203.0.113.5\"";
                return false;
            }
            b.name = printable_name((*t)["name"].value_or(std::string()));
            out.push_back(b);
        }
    }
    bans_ = std::move(out);
    return true;
}

std::string BanList::text() const {
    std::string out = "# Addresses this server refuses (console: bans, unban <number>). The server writes this file.\n";
    for (const Ban& b : bans_) out += "\n[[ban]]\naddress = " + quoted(guard::address_text(b.addr)) + "\nname = " + quoted(b.name) + "\n";
    return out;
}

bool BanList::banned(uint32_t addr) const {
    return std::any_of(bans_.begin(), bans_.end(), [addr](const Ban& b) { return b.addr == addr; });
}

bool BanList::add(uint32_t addr, const std::string& name) {
    if (banned(addr)) return false;
    bans_.push_back({addr, printable_name(name)});
    return true;
}

bool BanList::remove(size_t index) {
    if (index >= bans_.size()) return false;
    bans_.erase(bans_.begin() + (std::ptrdiff_t)index);
    return true;
}

void Bans::load(const std::string& path, const Say& say) {
    std::lock_guard<std::mutex> g(mu_);
    path_ = path;
    list_ = BanList();
    broken_ = false;
    std::string why;
    const DWORD attributes = GetFileAttributesW(widen(path).c_str());
    const DWORD missing = attributes == INVALID_FILE_ATTRIBUTES ? GetLastError() : 0;
    if (missing == ERROR_FILE_NOT_FOUND || missing == ERROR_PATH_NOT_FOUND) return;
    const auto data = read_file(path);
    if (!data) why = "the file cannot be opened";
    else list_.parse(std::string(data->begin(), data->end()), &why);
    if (!why.empty()) {
        broken_ = true;
        say(true, "bans: kyubu/bans.toml cannot be read (" + why + "). NOBODY CAN JOIN until it is put right or removed and the server restarted.");
    } else if (!list_.all().empty()) {
        say(false, "bans: " + std::to_string(list_.all().size()) + " banned address(es) (type bans)");
    }
}

bool Bans::usable() const {
    std::lock_guard<std::mutex> g(mu_);
    return !broken_;
}

bool Bans::admit(uint32_t addr) const {
    std::lock_guard<std::mutex> g(mu_);
    return !broken_ && !list_.banned(addr);
}

std::vector<Ban> Bans::all() const {
    std::lock_guard<std::mutex> g(mu_);
    return list_.all();
}

// Written in place: under the server launcher the sandbox may change this file and not its folder.
bool Bans::save_locked() const { return !path_.empty() && write_text(path_, list_.text()); }

bool Bans::add(uint32_t addr, const std::string& name, bool* saved) {
    std::lock_guard<std::mutex> g(mu_);
    if (broken_ || !list_.add(addr, name)) return false;
    *saved = save_locked();
    return true;
}

bool Bans::remove(size_t index, Ban* removed, bool* saved) {
    std::lock_guard<std::mutex> g(mu_);
    if (broken_ || index >= list_.all().size()) return false;
    *removed = list_.all()[index];
    list_.remove(index);
    *saved = save_locked();
    return true;
}

Bans& server_bans() {
    static Bans* b = new Bans();
    return *b;
}

namespace {

// A number as typed: digits only.
bool parse_number(const std::string& s, uint32_t* out) {
    if (s.empty() || s.size() > 6 || s.find_first_not_of("0123456789") != std::string::npos) return false;
    *out = (uint32_t)std::stoul(s);
    return true;
}

std::string shown(const std::string& name) { return name.empty() ? "(no name yet)" : printable_name(name); }

}  // namespace

void run_command(const std::string& command, const std::string& args, Bans& bans, const Host& host,
                 const std::function<void(const std::string&)>& print) {
    const std::string arg = trim(args);
    const bool numbered = command == "kick" || command == "ban" || command == "unban";
    uint32_t number = 0;
    if (numbered ? !parse_number(arg, &number) : !arg.empty()) {
        print("usage: " + command + (numbered ? std::string(" <number>") : std::string()) +
              (command == "unban" ? "  (the number that bans shows)" : numbered ? "  (the number that players shows)" : ""));
        return;
    }
    if (!bans.usable() && (command == "ban" || command == "bans" || command == "unban")) {
        print("kyubu/bans.toml cannot be read: put it right or remove it, then type restart");
        return;
    }
    if (command == "bans") {
        const auto all = bans.all();
        if (all.empty()) print("nobody is banned");
        for (size_t i = 0; i < all.size(); ++i)
            print("  " + std::to_string(i + 1) + "  " + guard::address_text(all[i].addr) + "  " + shown(all[i].name));
        return;
    }
    if (command == "unban") {
        Ban gone;
        bool saved = false;
        if (!number || !bans.remove(number - 1, &gone, &saved)) {
            print("no ban " + arg + " (type bans)");
            return;
        }
        print("unbanned " + guard::address_text(gone.addr) + " (" + shown(gone.name) + ")" +
              (saved ? "" : "; kyubu/bans.toml cannot be written: it is banned again at the next start"));
        return;
    }

    std::vector<Player> players;
    std::string why;
    if (!host.players(&players, &why)) {
        print("the players cannot be listed: " + why);
        return;
    }
    std::sort(players.begin(), players.end(), [](const Player& a, const Player& b) { return a.number < b.number; });
    if (command == "players") {
        if (players.empty()) print("no players");
        for (const Player& p : players) print("  " + std::to_string(p.number) + "  " + shown(p.name));
        return;
    }
    const auto it = std::find_if(players.begin(), players.end(), [number](const Player& p) { return p.number == number; });
    if (it == players.end()) {
        print("no player " + arg + " (type players)");
        return;
    }
    if (command == "kick") {
        host.drop(it->socket);
        print("kicked " + shown(it->name));
        return;
    }
    const uint32_t addr = host.address(it->socket);
    if (!addr) {
        print("cannot ban " + shown(it->name) + ": the connection has no address (it may have just left)");
        return;
    }
    bool saved = false;
    if (!bans.add(addr, it->name, &saved)) saved = true;   // already banned: only its connections are left to end
    size_t dropped = 0;
    for (uintptr_t s : host.connections())
        if (host.address(s) == addr) {
            host.drop(s);
            ++dropped;
        }
    print("banned " + guard::address_text(addr) + " (" + shown(it->name) + "), " + std::to_string(dropped) + " connection(s) ended" +
          (saved ? "" : "; kyubu/bans.toml cannot be written: the ban lasts until the server stops"));
}

void drop_socket(uintptr_t socket) {
    ::shutdown((SOCKET)socket, SD_BOTH);
    // Windows leaves a recv that is already waiting until the other end answers, which it may never do.
    CancelIoEx((HANDLE)socket, nullptr);
}

uint32_t peer_address(uintptr_t socket) {
    sockaddr_in peer{};
    int len = sizeof peer;
    return ::getpeername((SOCKET)socket, (sockaddr*)&peer, &len) == 0 && peer.sin_family == AF_INET ? peer.sin_addr.s_addr : 0;
}

bool bans_admit(uintptr_t socket) {
    const uint32_t addr = peer_address(socket);
    if (server_bans().admit(addr)) return true;
    static std::mutex mu;
    static std::map<uint32_t, uint64_t> quiet_until;
    const uint64_t now = GetTickCount64();
    std::lock_guard<std::mutex> g(mu);
    if (quiet_until.size() > 1000) quiet_until.clear();
    uint64_t& quiet = quiet_until[addr];
    if (now >= quiet) {
        server_say(KY_LOG_WARN, "bans: refused a connection from " + guard::address_text(addr) +
                                    (server_bans().usable() ? "" : " (kyubu/bans.toml cannot be read)"));
        quiet = now + 10000;
    }
    return false;
}

}  // namespace kyubu::access
