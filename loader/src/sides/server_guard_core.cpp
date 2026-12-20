#include "server_guard_core.h"

#include <cmath>
#include <cstring>

#include "cubeworld/types.h"
#include "miniz.h"
#include "net_transport.h"

namespace kyubu::guard {

namespace {

// EntityData: after the 8-byte creature id and the 8-byte mask, the field of each set bit, in bit order, with these sizes. The
// game copies a field only when all of it is there, so a cut-off field is not checked either.
constexpr uint16_t kFieldSize[] = {
    24, 12, 12, 12, 12, 4, 4, 1, 4, 1,       // 0 position, rotation, velocity, acceleration, retreat, head rotation, flags,
                                             //   hostility type, race, current ability
    4, 4, 4, 172, 2, 4, 4, 4, 4, 4,          // 10 ability time, hit combo, hit time, appearance, toggles, roll, stun, lock,
                                             //   slowed, sprint
    4, 1, 1, 4, 12, 12, 12, 4, 4, 4,         // 20 revival time, class, specialization, charge, three hand/attack vectors,
                                             //   hp, mp, block power
    20, 1, 1, 4, 4, 8, 8, 1, 4, 12,          // 30 multipliers, interaction, building model, level, xp, owner, focus, rarity,
                                             //   unused, spawn slot
    24, 12, 1, 280, 3640, 16, 44, 4,         // 40 origin, quest zone, speech, action item, equipment, name, skills, mana cubes
};
constexpr size_t kFields = sizeof kFieldSize / sizeof kFieldSize[0];
static_assert(kFields == 48, "EntityData has 48 fields");
constexpr uint32_t fields_total() {
    uint32_t t = 0;
    for (uint16_t s : kFieldSize) t += s;
    return t;
}
static_assert(16 + fields_total() <= kMaxEntityRaw, "the raw cap must pass a full update");
static_assert(sizeof(cube_AppearanceData) == 172 && sizeof(cube_Hit) == 0x48 && sizeof(cube_Projectile) == 0x70, "packet layouts");

template <typename T>
T get(const uint8_t* p) {
    T v;
    memcpy(&v, p, sizeof v);
    return v;
}

// By the bits: a NaN or an infinity has all exponent bits set. Comparisons on x87 or SSE then agree on what is left.
bool finite(float f) { return (get<uint32_t>((const uint8_t*)&f) & 0x7F800000u) != 0x7F800000u; }

bool floats_ok(const uint8_t* p, size_t count, float bound, const char* what, std::string* why) {
    for (size_t i = 0; i < count; ++i) {
        const float f = get<float>(p + 4 * i);
        if (!finite(f) || (bound > 0 && std::fabs(f) > bound)) {
            if (why) *why = std::string(what) + (finite(f) ? " is out of range" : " is not a number");
            return false;
        }
    }
    return true;
}

bool coords_ok(const uint8_t* p, const char* what, std::string* why) {
    const int64_t x = get<int64_t>(p), y = get<int64_t>(p + 8), z = get<int64_t>(p + 16);
    if (x < 0 || x > kWorldSize || y < 0 || y > kWorldSize || z < -kWorldSize || z > kWorldSize) {
        if (why) {
            *why = std::string(what) + " is outside the world (" + std::to_string(x) + ", " + std::to_string(y) + ", " +
                   std::to_string(z) + ")";
        }
        return false;
    }
    return true;
}

bool check_field(unsigned bit, const uint8_t* f, std::string* why) {
    switch (bit) {
    case 0: return coords_ok(f, "position", why);
    case 1: return floats_ok(f, 3, kMaxMotion, "rotation", why);
    case 2: return floats_ok(f, 3, kMaxMotion, "velocity", why);
    case 3: return floats_ok(f, 3, kMaxMotion, "acceleration", why);
    case 4: return floats_ok(f, 3, kMaxMotion, "retreat", why);
    case 5: return floats_ok(f, 1, kMaxMotion, "head rotation", why);
    case 7:
        // A player's own creature is always hostility type 0; another makes the game remove it while its connection still reads it.
        if (f[0] != 0) {
            if (why) *why = "hostility type " + std::to_string(f[0]) + " (a player's is 0)";
            return false;
        }
        return true;
    case 13:
        return floats_ok(f + offsetof(cube_AppearanceData, scale), 3, kMaxBodyValue, "appearance", why) &&
               floats_ok(f + offsetof(cube_AppearanceData, head_scale),
                         (sizeof(cube_AppearanceData) - offsetof(cube_AppearanceData, head_scale)) / 4, kMaxBodyValue, "appearance", why);
    case 20: return floats_ok(f, 1, 0, "revival time", why);
    case 23: return floats_ok(f, 1, 0, "charge", why);
    case 24: case 25: case 26: return floats_ok(f, 3, 0, "hand rotation", why);
    case 27: return floats_ok(f, 1, 0, "hp", why);
    case 28: return floats_ok(f, 1, 0, "mp", why);
    case 29: return floats_ok(f, 1, 0, "block power", why);
    case 30: return floats_ok(f, 5, 0, "multipliers", why);
    // 40, the origin, is not checked: the game never sets it on a player's own creature, so a client sends whatever its
    // memory held there.
    default: return true;
    }
}

}  // namespace

bool inflate_bounded(const uint8_t* p, size_t n, size_t cap, std::vector<uint8_t>* out, std::string* why) {
    out->assign(cap + 1, 0);
    mz_stream s{};
    if (mz_inflateInit(&s) != MZ_OK) {
        if (why) *why = "cannot start decompression";
        return false;
    }
    s.next_in = p;
    s.avail_in = (unsigned)n;
    s.next_out = out->data();
    s.avail_out = (unsigned)(cap + 1);
    const int r = mz_inflate(&s, MZ_FINISH);
    const size_t got = s.total_out;
    mz_inflateEnd(&s);
    if (r == MZ_STREAM_END && got <= cap) {
        out->resize(got);
        return true;
    }
    if (why) *why = got > cap ? "decompresses to more than " + std::to_string(cap) + " bytes" : "is not valid compressed data";
    out->clear();
    return false;
}

bool check_entity_data(const uint8_t* raw, size_t n, std::string* why) {
    if (n < 16) {
        if (why) *why = "entity update shorter than its id and mask";
        return false;
    }
    const uint64_t mask = get<uint64_t>(raw + 8);
    size_t at = 16;
    for (unsigned bit = 0; bit < kFields; ++bit) {
        if (!(mask >> bit & 1)) continue;
        const size_t size = kFieldSize[bit];
        if (n - at < size) break;   // the game stops copying here as well
        std::string w;
        if (!check_field(bit, raw + at, &w)) {
            if (why) *why = "entity update: " + w;
            return false;
        }
        at += size;
    }
    return true;
}

bool check_hit(const uint8_t* p, std::string* why) {
    std::string w;
    const bool ok = floats_ok(p + offsetof(cube_Hit, damage), 1, 0, "damage", &w) && coords_ok(p + offsetof(cube_Hit, pos), "position", &w) &&
                    floats_ok(p + offsetof(cube_Hit, hit_dir), 3, kMaxMotion, "direction", &w);
    if (!ok && why) *why = "hit: " + w;
    return ok;
}

bool check_shot(const uint8_t* p, std::string* why) {
    std::string w;
    const bool ok = coords_ok(p + offsetof(cube_Projectile, pos), "position", &w) &&
                    floats_ok(p + offsetof(cube_Projectile, velocity), 3, kMaxMotion, "velocity", &w) &&
                    floats_ok(p + offsetof(cube_Projectile, damage), 1, 0, "damage", &w) &&
                    floats_ok(p + offsetof(cube_Projectile, scale), 1, kMaxShotScale, "scale", &w) &&
                    floats_ok(p + offsetof(cube_Projectile, mana), 1, 0, "mana", &w);
    if (!ok && why) *why = "projectile: " + w;
    return ok;
}

bool check_zone(const uint8_t* p, bool region, std::string* why) {
    const int32_t x = get<int32_t>(p), y = get<int32_t>(p + 4), side = region ? kRegionsPerSide : kZonesPerSide;
    if (x < 0 || x >= side || y < 0 || y >= side) {
        if (why) *why = std::string(region ? "region" : "zone") + " request outside the world";
        return false;
    }
    return true;
}

// ------------------------------------------------------------------ Stream
bool Stream::refuse(std::string why) {
    state_ = State::refused;
    reason_ = std::move(why);
    body_.clear();
    body_.shrink_to_fit();
    return false;
}

bool Stream::feed(const uint8_t* p, size_t n) {
    while (n) {
        switch (state_) {
        case State::refused: return false;
        case State::hello_id: case State::hello_version: case State::id: case State::entity_size: case State::chat_length: {
            const size_t k = n < 4 - word_have_ ? n : 4 - word_have_;
            memcpy(word_ + word_have_, p, k);
            word_have_ += (uint32_t)k;
            p += k;
            n -= k;
            if (word_have_ == 4) {
                word_have_ = 0;
                if (!word_done()) return false;
            }
            break;
        }
        case State::entity_body: case State::fixed: case State::chat_body: {
            const size_t k = n < need_ ? n : (size_t)need_;
            if (keep_) body_.insert(body_.end(), p, p + k);
            need_ -= k;
            p += k;
            n -= k;
            if (need_ == 0 && !body_done()) return false;
            break;
        }
        }
    }
    return !refused();
}

bool Stream::word_done() {
    const uint32_t v = get<uint32_t>(word_);
    auto body = [this](State s, uint64_t need, bool keep) {
        state_ = s;
        need_ = need;
        keep_ = keep;
        body_.clear();
        if (keep) body_.reserve((size_t)need);
        return true;
    };
    switch (state_) {
    case State::hello_id:
        if (v != kHello) return refuse("the first packet is " + std::to_string(v) + ", not the hello");
        state_ = State::hello_version;
        return true;
    case State::hello_version:
        hello_seen_ = true;
        state_ = State::id;
        return true;
    case State::id:
        packet_ = v;
        switch (v) {
        case kEntityData: state_ = State::entity_size; return true;
        case kInteraction: return body(State::fixed, 300, false);
        case kHit: return body(State::fixed, sizeof(cube_Hit), true);
        case kBuff: return body(State::fixed, 0x28, false);
        case kShot: return body(State::fixed, sizeof(cube_Projectile), true);
        case kChat: state_ = State::chat_length; return true;
        case kZone: case kRegion: return body(State::fixed, 8, true);
        default:
            if (v == kKyubuPacketId && kyubu_packets_) {   // the channel transport reads the rest
                next_packet();
                return true;
            }
            return refuse("unknown packet id " + std::to_string(v));
        }
    case State::entity_size:
        if (v == 0) return refuse("an empty entity update");
        if (v > kMaxEntityPacked) return refuse("entity update of " + std::to_string(v) + " bytes (the limit is " + std::to_string(kMaxEntityPacked) + ")");
        return body(State::entity_body, v, true);
    case State::chat_length: {
        const int32_t len = (int32_t)v;
        if (len < 0) return refuse("a chat line of negative length");
        if (len > kMaxChatChars) return refuse("a chat line of " + std::to_string(len) + " characters (the limit is " + std::to_string(kMaxChatChars) + ")");
        if (len == 0) {   // the game reads nothing more and sends nothing
            next_packet();
            return true;
        }
        return body(State::chat_body, uint64_t(len) * 2, false);
    }
    default: return true;
    }
}

bool Stream::body_done() {
    std::string why;
    bool ok = true;
    switch (state_) {
    case State::entity_body: {
        std::vector<uint8_t> raw;
        ok = inflate_bounded(body_.data(), body_.size(), kMaxEntityRaw, &raw, &why) && check_entity_data(raw.data(), raw.size(), &why);
        if (!ok && why.rfind("entity", 0) != 0) why = "entity update " + why;
        break;
    }
    case State::chat_body: ++chats_; break;
    case State::fixed:
        if (packet_ == kHit) ok = check_hit(body_.data(), &why);
        else if (packet_ == kShot) ok = check_shot(body_.data(), &why);
        else if (packet_ == kZone || packet_ == kRegion) ok = check_zone(body_.data(), packet_ == kRegion, &why);
        break;
    default: break;
    }
    if (!ok) return refuse(why);
    body_.clear();
    next_packet();
    return true;
}

// ------------------------------------------------------------------ Budget
bool Budget::spend(uint64_t now_ms, uint64_t packets, uint64_t bytes, uint64_t chats, std::string* why) {
    if (!started_ || now_ms - start_ >= kBudgetWindowMs) {
        started_ = true;
        start_ = now_ms;
        packets_ = bytes_ = chats_ = 0;
    }
    packets_ += packets;
    bytes_ += bytes;
    chats_ += chats;
    const char* over = packets_ > kMaxPacketsPerWindow ? "packets"
                       : bytes_ > kMaxBytesPerWindow   ? "bytes"
                       : chats_ > kMaxChatsPerWindow   ? "chat lines"
                                                       : nullptr;
    if (over && why) *why = std::string("too many ") + over + " in " + std::to_string(kBudgetWindowMs / 1000) + " s";
    return !over;
}

// ------------------------------------------------------------------ Addresses
void Addresses::age(Entry& e, uint64_t now_ms) {
    while (!e.recent.empty() && now_ms - e.recent.front() >= 60000) e.recent.pop_front();
    while (!e.strikes.empty() && now_ms - e.strikes.front() >= kStrikeWindowMs) e.strikes.pop_front();
}

bool Addresses::admit(uint32_t addr, uint64_t now_ms, std::string* why) {
    Entry& e = book_[addr];
    age(e, now_ms);
    const char* no = e.strikes.size() >= kStrikeLimit         ? "shut out for a while after repeated refusals"
                     : e.open >= kMaxOpenPerAddress           ? "too many connections from this address"
                     : e.recent.size() >= kMaxNewPerMinute    ? "too many new connections from this address in a minute"
                                                              : nullptr;
    if (no) {
        if (why) *why = no;
        return false;
    }
    ++e.open;
    e.recent.push_back(now_ms);
    return true;
}

void Addresses::closed(uint32_t addr) {
    auto it = book_.find(addr);
    if (it == book_.end()) return;
    if (it->second.open) --it->second.open;
    if (!it->second.open && it->second.recent.empty() && it->second.strikes.empty()) book_.erase(it);
}

void Addresses::strike(uint32_t addr, uint64_t now_ms) {
    Entry& e = book_[addr];
    age(e, now_ms);
    e.strikes.push_back(now_ms);
}

bool Addresses::shut_out(uint32_t addr, uint64_t now_ms) {
    auto it = book_.find(addr);
    if (it == book_.end()) return false;
    age(it->second, now_ms);
    return it->second.strikes.size() >= kStrikeLimit;
}

uint32_t Addresses::open(uint32_t addr) const {
    auto it = book_.find(addr);
    return it == book_.end() ? 0 : it->second.open;
}

std::string address_text(uint32_t addr) {
    const uint8_t* b = (const uint8_t*)&addr;
    return std::to_string(b[0]) + "." + std::to_string(b[1]) + "." + std::to_string(b[2]) + "." + std::to_string(b[3]);
}

}  // namespace kyubu::guard
