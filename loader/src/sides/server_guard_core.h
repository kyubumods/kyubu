// The server guard's checks, with no Windows calls, so the unit tests and the fuzz of its own parsing can run them.
//
// A Stream sees every byte the game reads from one client, in the order the game reads it (the hello on the accept thread,
// then each packet on the connection's thread), and parses the protocol beside the game: packet ids, sizes and lengths, and the
// values that matter. It answers before the read that completes a field returns to the game, so a refusal comes before the game
// allocates a size or acts on a packet. Kyubu's own packet (kKyubuPacketId) is read by the channel transport with its own recv,
// which the Stream does not see: to the Stream it is an id with nothing after it.
//
// An Addresses book counts connections per address: open ones, new ones a minute, and strikes (a refused connection or a hello
// that did not arrive in time). A Budget counts what one connection sends in a window.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <vector>

namespace kyubu::guard {

// Sizes. The largest EntityData a client can mean is 16 bytes of id and mask and 4434 bytes of fields (all 48 bits set).
inline constexpr uint32_t kMaxEntityPacked = 32u * 1024;   // the compressed size the packet declares
inline constexpr uint32_t kMaxEntityRaw = 16u * 1024;      // after decompression
inline constexpr int32_t kMaxChatChars = 4096;              // UTF-16 units of one chat line

// Values. Coordinates are fixed point, 0x10000 a block; the world is 2^40 a side (1024 regions of 64 zones of 256 blocks).
inline constexpr int64_t kWorldSize = int64_t(1) << 40;
inline constexpr float kMaxMotion = 1e5f;    // rotation, velocity, acceleration, retreat; the game's jumps set 5 to 30 blocks/s
inline constexpr float kMaxBodyValue = 64.f; // appearance scales, pitches and offsets; players use 0.8 to 2.4 and offsets of a few blocks
inline constexpr float kMaxShotScale = 1e3f;
inline constexpr int32_t kZonesPerSide = 65536;
inline constexpr int32_t kRegionsPerSide = 1024;

// Time and rate limits.
inline constexpr uint32_t kHelloTimeoutMs = 5000;
inline constexpr uint32_t kMaxOpenPerAddress = 3;
inline constexpr uint32_t kMaxNewPerMinute = 30;
inline constexpr uint32_t kStrikeLimit = 5;               // strikes in kStrikeWindowMs shut an address out until they age
inline constexpr uint64_t kStrikeWindowMs = 10 * 60 * 1000;
inline constexpr uint64_t kBudgetWindowMs = 5000;
inline constexpr uint32_t kMaxPacketsPerWindow = 5000;
inline constexpr uint64_t kMaxBytesPerWindow = 10u * 1024 * 1024;
inline constexpr uint32_t kMaxChatsPerWindow = 10;

// Client packet ids.
inline constexpr uint32_t kHello = 17;
enum : uint32_t { kEntityData = 0, kInteraction = 6, kHit = 7, kBuff = 8, kShot = 9, kChat = 10, kZone = 11, kRegion = 12 };

// Decompresses zlib data into *out, up to cap bytes. False (and why) for an error, a stream that does not end, or more than cap.
bool inflate_bounded(const uint8_t* p, size_t n, size_t cap, std::vector<uint8_t>* out, std::string* why);

// The checks on one packet's content, after its size passed. False and why when it must be refused.
bool check_entity_data(const uint8_t* raw, size_t n, std::string* why);   // decompressed: id, mask, fields
bool check_hit(const uint8_t* p, std::string* why);                        // 0x48 bytes
bool check_shot(const uint8_t* p, std::string* why);                       // 0x70 bytes
bool check_zone(const uint8_t* p, bool region, std::string* why);          // 8 bytes: x, y

class Stream {
public:
    // kyubu_packets: the channel transport reads Kyubu's packet on this server, so its id is known.
    explicit Stream(bool kyubu_packets) : kyubu_packets_(kyubu_packets) {}

    // The bytes the game just received, in order. False when the connection must be dropped; reason() says why. Once false,
    // always false.
    bool feed(const uint8_t* p, size_t n);

    bool refused() const { return state_ == State::refused; }
    const std::string& reason() const { return reason_; }
    bool hello_done() const { return hello_seen_; }
    // Packets completed since the hello, and chat lines among them.
    uint64_t packets() const { return packets_; }
    uint64_t chats() const { return chats_; }

private:
    enum class State { hello_id, hello_version, id, entity_size, entity_body, fixed, chat_length, chat_body, refused };
    bool refuse(std::string why);
    bool word_done();     // a 4-byte word arrived in word_
    bool body_done();     // the body of the current packet arrived
    void next_packet() { state_ = State::id; ++packets_; }

    bool kyubu_packets_;
    bool hello_seen_ = false;
    State state_ = State::hello_id;
    uint32_t packet_ = 0;
    uint8_t word_[4] = {};
    uint32_t word_have_ = 0;
    uint64_t need_ = 0;              // bytes left of the current body
    bool keep_ = false;              // whether the body is kept for a check
    std::vector<uint8_t> body_;
    std::string reason_;
    uint64_t packets_ = 0;
    uint64_t chats_ = 0;
};

// What one connection sent in the current window.
class Budget {
public:
    // False when this window's packets, bytes or chat lines are over the limit (why says which).
    bool spend(uint64_t now_ms, uint64_t packets, uint64_t bytes, uint64_t chats, std::string* why);

private:
    uint64_t start_ = 0;
    bool started_ = false;
    uint64_t packets_ = 0, bytes_ = 0, chats_ = 0;
};

// Connections per address (IPv4, in network order as the socket gives it).
class Addresses {
public:
    // A new connection from addr. False (and why) when it must be closed at once; then it is not counted as open.
    bool admit(uint32_t addr, uint64_t now_ms, std::string* why);
    void closed(uint32_t addr);                    // an admitted connection ended
    void strike(uint32_t addr, uint64_t now_ms);   // refused by the guard, or no hello in time
    bool shut_out(uint32_t addr, uint64_t now_ms); // kStrikeLimit strikes within kStrikeWindowMs
    uint32_t open(uint32_t addr) const;
    void clear() { book_.clear(); }

private:
    struct Entry {
        uint32_t open = 0;
        std::deque<uint64_t> recent;    // admit times within the last minute
        std::deque<uint64_t> strikes;   // strike times within kStrikeWindowMs
    };
    static void age(Entry& e, uint64_t now_ms);
    std::map<uint32_t, Entry> book_;
};

std::string address_text(uint32_t addr);

}  // namespace kyubu::guard
