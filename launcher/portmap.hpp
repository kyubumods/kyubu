// The server's port on the host's router: TCP, to this PC, leased for an hour and renewed. A
// mapping that is not ours is neither replaced nor removed. No network of its own (upnp.hpp is the router): unit tested
// by the serverx mod's tests. Shared by the mod and KyubuServer.exe.
#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <string>

namespace serverx {

// The router port of this server.
enum class MapState {
    Off,        // not asked for
    NoRouter,   // no router with UPnP answered
    Held,       // the port already goes to another device, and is left alone
    Refused,    // the router did not open it
    Mapped,
};

inline constexpr char kMapName[] = "Kyubu server";   // the description that marks a mapping as ours
inline constexpr int kLeaseS = 3600;
inline constexpr uint64_t kRenewMs = 30 * 60'000ull, kRetryMs = 10 * 60'000ull;
inline constexpr int kUpnpConflict = 718, kUpnpOtherMechanism = 729;

struct PortEntry {
    enum State { None, There, Unknown } state = Unknown;
    std::string client, name;   // of one that is there
};

class Gateway {
public:
    virtual bool find(std::string* lan_ip) = 0;   // false: no router with UPnP answers. lan_ip: this PC's, towards it
    virtual std::string outside() = 0;            // the router's outside address, "" when it does not say
    virtual PortEntry entry(int port) = 0;
    virtual int add(int port, const std::string& lan_ip, const char* name, int lease_s) = 0;   // 0, or the router's error
    virtual bool remove(int port) = 0;
    virtual ~Gateway() = default;
};

// One thread calls keep, close and clean; state() and outside() may be read from another.
class PortMap {
public:
    // `note`: a file that holds the LAN address of a mapping while we have one, so that a later run knows its own after
    // the PC's address changed, or removes a permanent one that was left. Empty: none.
    PortMap(Gateway& gateway, int port, std::filesystem::path note)
        : gateway_(gateway), port_(port), note_(std::move(note)) {}

    // Makes the mapping, or renews it, when that is due. True when it was tried.
    bool keep(uint64_t now) {
        if (tried_ && now < next_) return false;
        tried_ = true;
        std::string lan;
        MapState state = MapState::NoRouter;
        std::string outside;
        if (gateway_.find(&lan)) {
            outside = gateway_.outside();
            state = make(lan);
        }
        next_ = now + (state == MapState::Mapped ? kRenewMs : kRetryMs);
        std::lock_guard<std::mutex> g(mu_);
        state_ = state;
        outside_ = outside;
        return true;
    }

    // Takes back a mapping we made. The next keep makes one again.
    void close() {
        if (!tried_) return;
        tried_ = false;
        if (state() == MapState::Mapped) drop();
        std::lock_guard<std::mutex> g(mu_);
        state_ = MapState::Off;
        outside_.clear();
    }

    // Removes a mapping an earlier run left, when its note says there may be one.
    void clean() {
        std::string lan;
        if (noted().empty() || !gateway_.find(&lan)) return;
        lan_ = lan;
        drop();
    }

    MapState state() const {
        std::lock_guard<std::mutex> g(mu_);
        return state_;
    }
    std::string outside() const {
        std::lock_guard<std::mutex> g(mu_);
        return outside_;
    }

private:
    bool ours(const PortEntry& e) const { return e.name == kMapName && (e.client == lan_ || e.client == noted()); }

    MapState make(const std::string& lan) {
        lan_ = lan;
        const PortEntry there = gateway_.entry(port_);
        if (there.state == PortEntry::Unknown) return MapState::Refused;   // cannot tell whose it is: leave it
        if (there.state == PortEntry::There) {
            if (!ours(there)) return MapState::Held;
            if (there.client != lan) gateway_.remove(port_);   // our own, to the address this PC had before
        }
        int e = gateway_.add(port_, lan, kMapName, kLeaseS);
        // a router that takes no lease gets a permanent mapping
        if (e && e != kUpnpConflict && e != kUpnpOtherMechanism) e = gateway_.add(port_, lan, kMapName, 0);
        if (e == kUpnpConflict) return MapState::Held;
        if (e) return MapState::Refused;
        write_note(lan);
        return MapState::Mapped;
    }

    void drop() {
        const PortEntry there = gateway_.entry(port_);
        if (there.state == PortEntry::Unknown) return;   // the lease ends by itself; a permanent one waits for a later run
        if (there.state == PortEntry::There && ours(there) && !gateway_.remove(port_)) return;
        write_note("");
    }

    std::string noted() const {
        char buf[64] = {};
        if (note_.empty()) return "";
        if (FILE* f = _wfopen(note_.c_str(), L"rb")) {
            const size_t n = std::fread(buf, 1, sizeof buf - 1, f);
            std::fclose(f);
            return std::string(buf, n);
        }
        return "";
    }
    void write_note(const std::string& text) const {
        std::error_code ec;
        if (note_.empty()) return;
        if (text.empty()) {
            std::filesystem::remove(note_, ec);
            return;
        }
        if (FILE* f = _wfopen(note_.c_str(), L"wb")) {
            std::fwrite(text.data(), 1, text.size(), f);
            std::fclose(f);
        }
    }

    Gateway& gateway_;
    const int port_;
    const std::filesystem::path note_;
    std::string lan_;
    uint64_t next_ = 0;
    bool tried_ = false;
    mutable std::mutex mu_;
    MapState state_ = MapState::Off;
    std::string outside_;
};

// What the server's window says of its router port.
inline std::string map_text(MapState state, int port) {
    const std::string p = std::to_string(port);
    switch (state) {
    case MapState::Mapped: return "the router now sends TCP port " + p + " to this PC";
    case MapState::NoRouter: return "no router with UPnP answered: forward TCP port " + p + " by hand";
    case MapState::Held: return "the router already sends port " + p + " to another device: it is left as it is";
    case MapState::Refused: return "the router refused to open TCP port " + p + ": forward it by hand";
    default: return "";
    }
}

}  // namespace serverx
