// The server guard's checks (loader/src/sides/server_guard_core.h): a normal session passes in any chunking, each kind of
// harmful packet is refused, the address book and the budget count as documented, and the parser survives random input.
#include "doctest.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <random>

#include "cubeworld/types.h"
#include "miniz.h"
#include "net_transport.h"
#include "server_guard_core.h"

using namespace kyubu;
using namespace kyubu::guard;

namespace {

using Bytes = std::vector<uint8_t>;

const uint16_t kSizes[48] = {24, 12, 12, 12, 12, 4, 4, 1, 4, 1, 4, 4, 4, 172, 2, 4, 4, 4, 4, 4, 4, 1, 1, 4,
                             12, 12, 12, 4, 4, 4, 20, 1, 1, 4, 4, 8, 8, 1, 4, 12, 24, 12, 1, 280, 3640, 16, 44, 4};

template <typename T>
void put(Bytes& b, T v) {
    const uint8_t* p = (const uint8_t*)&v;
    b.insert(b.end(), p, p + sizeof v);
}

Bytes zlib(const Bytes& raw) {
    mz_ulong n = mz_compressBound((mz_ulong)raw.size());
    Bytes out(n);
    REQUIRE(mz_compress(out.data(), &n, raw.data(), (mz_ulong)raw.size()) == MZ_OK);
    out.resize(n);
    return out;
}

// A player's update as a client sends one: the given fields over the defaults of a player standing in the world.
struct Entity {
    std::map<unsigned, Bytes> fields;
    Entity() {
        Bytes pos;
        put<int64_t>(pos, int64_t(1) << 39);
        put<int64_t>(pos, int64_t(1) << 39);
        put<int64_t>(pos, int64_t(80) << 16);
        fields[0] = pos;
        Bytes vel;
        put(vel, 1.5f), put(vel, -2.f), put(vel, 15.f);
        fields[2] = vel;
        fields[7] = Bytes{0};
        Bytes app(172, 0);
        const float scale[3] = {0.9f, 0.9f, 2.f};
        memcpy(app.data() + offsetof(cube_AppearanceData, scale), scale, sizeof scale);
        for (size_t at = offsetof(cube_AppearanceData, head_scale); at < 172; at += 4) {
            const float one = 1.f;
            memcpy(app.data() + at, &one, 4);
        }
        fields[13] = app;
        Bytes hp;
        put(hp, 120.f);
        fields[27] = hp;
        fields[44] = Bytes(3640, 0);   // equipment: the largest field
    }
    Bytes raw() const {
        Bytes b;
        put<int64_t>(b, 3);
        uint64_t mask = 0;
        for (auto& [bit, v] : fields) mask |= uint64_t(1) << bit;
        put(b, mask);
        for (auto& [bit, v] : fields) {
            REQUIRE(v.size() == kSizes[bit]);
            b.insert(b.end(), v.begin(), v.end());
        }
        return b;
    }
};

Bytes packet_entity(const Bytes& raw) {
    Bytes z = zlib(raw), b;
    put<uint32_t>(b, kEntityData);
    put<uint32_t>(b, (uint32_t)z.size());
    b.insert(b.end(), z.begin(), z.end());
    return b;
}

Bytes hello() {
    Bytes b;
    put<uint32_t>(b, kHello);
    put<uint32_t>(b, 3);
    return b;
}

Bytes packet_fixed(uint32_t id, const Bytes& body) {
    Bytes b;
    put(b, id);
    b.insert(b.end(), body.begin(), body.end());
    return b;
}

Bytes hit_body() {
    cube_Hit h{};
    h.damage = 42.f;
    h.pos = {int64_t(1) << 39, int64_t(1) << 39, 100 << 16};
    h.hit_dir = {0.f, 1.f, 0.f};
    Bytes b(sizeof h);
    memcpy(b.data(), &h, sizeof h);
    return b;
}

Bytes shot_body() {
    cube_Projectile p{};
    p.pos = {int64_t(1) << 39, int64_t(1) << 39, 100 << 16};
    p.velocity = {20.f, 0.f, 1.f};
    p.damage = 30.f;
    p.scale = 1.f;
    p.mana = 0.f;
    Bytes b(sizeof p);
    memcpy(b.data(), &p, sizeof p);
    return b;
}

Bytes zone(uint32_t id, int32_t x, int32_t y) {
    Bytes b;
    put(b, id);
    put(b, x);
    put(b, y);
    return b;
}

Bytes chat(const std::u16string& text) {
    Bytes b;
    put<uint32_t>(b, kChat);
    put<int32_t>(b, (int32_t)text.size());
    for (char16_t c : text) put<uint16_t>(b, (uint16_t)c);
    return b;
}

Bytes cat(std::initializer_list<Bytes> parts) {
    Bytes b;
    for (auto& p : parts) b.insert(b.end(), p.begin(), p.end());
    return b;
}

Bytes session() {
    return cat({hello(), packet_entity(Entity().raw()), packet_fixed(kInteraction, Bytes(300, 7)), packet_fixed(kHit, hit_body()),
                packet_fixed(kBuff, Bytes(0x28, 1)), packet_fixed(kShot, shot_body()), chat(u"hello there"), chat(u""),
                zone(kZone, 32768, 32768), zone(kRegion, 512, 511), packet_entity(Entity().raw())});
}

// The verdict for `bytes` after a valid hello, and the reason.
std::string refusal(const Bytes& bytes, bool kyubu = false) {
    Stream s(kyubu);
    Bytes all = cat({hello(), bytes});
    if (s.feed(all.data(), all.size())) return "";
    return s.reason().empty() ? "?" : s.reason();
}

Bytes with_field(unsigned bit, Bytes v) {
    Entity e;
    e.fields[bit] = std::move(v);
    return packet_entity(e.raw());
}

Bytes floats(std::initializer_list<float> fs) {
    Bytes b;
    for (float f : fs) put(b, f);
    return b;
}

}  // namespace

TEST_CASE("server guard: a normal session passes, whole and byte by byte") {
    const Bytes all = session();
    Stream whole(false);
    CHECK(whole.feed(all.data(), all.size()));
    CHECK(whole.hello_done());
    CHECK(whole.packets() == 10);
    CHECK(whole.chats() == 1);   // an empty line is read but not sent on

    Stream bytes(false);
    for (uint8_t b : all) REQUIRE(bytes.feed(&b, 1));
    CHECK(bytes.packets() == 10);

    Stream hello_only(false);
    Bytes h = hello();
    CHECK(hello_only.feed(h.data(), 7));
    CHECK_FALSE(hello_only.hello_done());
    CHECK(hello_only.feed(h.data() + 7, 1));
    CHECK(hello_only.hello_done());
}

TEST_CASE("server guard: a full update with every field passes") {
    Entity e;
    for (unsigned bit = 0; bit < 48; ++bit)
        if (!e.fields.count(bit)) e.fields[bit] = Bytes(kSizes[bit], 0);
    const Bytes raw = e.raw();
    CHECK(raw.size() == 16 + 4434);
    CHECK(refusal(packet_entity(raw)) == "");
}

TEST_CASE("server guard: the hello") {
    Stream s(false);
    Bytes b;
    put<uint32_t>(b, 0);
    CHECK_FALSE(s.feed(b.data(), b.size()));
    CHECK(s.reason().find("not the hello") != std::string::npos);
    CHECK_FALSE(s.hello_done());
    CHECK_FALSE(s.feed(b.data(), 1));   // refused stays refused
}

TEST_CASE("server guard: sizes") {
    Bytes b;
    put<uint32_t>(b, kEntityData);
    put<uint32_t>(b, 0);
    CHECK(refusal(b).find("empty") != std::string::npos);
    b.clear();
    put<uint32_t>(b, kEntityData);
    put<uint32_t>(b, kMaxEntityPacked + 1);
    CHECK(refusal(b).find("limit") != std::string::npos);
    b.clear();
    put<uint32_t>(b, kEntityData);
    put<uint32_t>(b, 0x7FFFFFF0u);
    CHECK(refusal(b) != "");

    // a small packet that decompresses past the raw limit
    Bytes big = Entity().raw();
    big.resize(kMaxEntityRaw + 1, 0);
    CHECK(refusal(packet_entity(big)).find("more than") != std::string::npos);
    // not compressed data
    Bytes junk;
    put<uint32_t>(junk, kEntityData);
    put<uint32_t>(junk, 8);
    for (int i = 0; i < 8; ++i) junk.push_back((uint8_t)(0xA5 + i));
    CHECK(refusal(junk).find("not valid") != std::string::npos);
    // shorter than the id and mask
    CHECK(refusal(packet_entity(Bytes(10, 0))).find("shorter") != std::string::npos);

    CHECK(refusal(chat(std::u16string(kMaxChatChars, u'a'))) == "");
    CHECK(refusal(chat(std::u16string(kMaxChatChars + 1, u'a'))).find("limit") != std::string::npos);
    Bytes neg;
    put<uint32_t>(neg, kChat);
    put<int32_t>(neg, -5);
    CHECK(refusal(neg).find("negative") != std::string::npos);
}

TEST_CASE("server guard: packet ids") {
    Bytes b;
    put<uint32_t>(b, 13);
    CHECK(refusal(b).find("unknown packet id 13") != std::string::npos);
    b.clear();
    put<uint32_t>(b, 1);
    CHECK(refusal(b) != "");
    b.clear();
    put<uint32_t>(b, kKyubuPacketId);
    CHECK(refusal(b, false) != "");   // no channel transport on this server
    CHECK(refusal(b, true) == "");    // the transport reads the rest, the guard sees the next id
    CHECK(refusal(cat({b, b, zone(kZone, 1, 1)}), true) == "");
}

TEST_CASE("server guard: values in an entity update") {
    CHECK(refusal(with_field(7, Bytes{3})).find("hostility type 3") != std::string::npos);
    CHECK(refusal(with_field(7, Bytes{5})) != "");
    CHECK(refusal(with_field(7, Bytes{0})) == "");

    Bytes pos;
    put<int64_t>(pos, -1);
    put<int64_t>(pos, 0);
    put<int64_t>(pos, 0);
    CHECK(refusal(with_field(0, pos)).find("position") != std::string::npos);
    pos.clear();
    put<int64_t>(pos, kWorldSize);
    put<int64_t>(pos, 0);
    put<int64_t>(pos, -kWorldSize);
    CHECK(refusal(with_field(0, pos)) == "");
    pos.clear();
    put<int64_t>(pos, 5);
    put<int64_t>(pos, 5);
    put<int64_t>(pos, std::numeric_limits<int64_t>::max());
    CHECK(refusal(with_field(0, pos)) != "");
    CHECK(refusal(with_field(40, pos)) == "");   // the origin of a player's creature is never set: the client sends garbage

    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    CHECK(refusal(with_field(2, floats({0.f, nan, 0.f}))).find("velocity is not a number") != std::string::npos);
    CHECK(refusal(with_field(4, floats({0.f, 0.f, 1e20f}))).find("retreat is out of range") != std::string::npos);
    CHECK(refusal(with_field(1, floats({inf, 0.f, 0.f}))) != "");
    CHECK(refusal(with_field(5, floats({-kMaxMotion}))) == "");
    CHECK(refusal(with_field(27, floats({nan}))).find("hp") != std::string::npos);
    CHECK(refusal(with_field(27, floats({-50.f}))) == "");   // a dead player is a player
    CHECK(refusal(with_field(30, floats({1.f, 1.f, inf, 1.f, 1.f}))) != "");

    Entity e;
    Bytes app = e.fields[13];
    const float huge = 1000.f;
    memcpy(app.data() + offsetof(cube_AppearanceData, scale) + 4, &huge, 4);
    CHECK(refusal(with_field(13, app)).find("appearance") != std::string::npos);
    app = e.fields[13];
    memcpy(app.data() + offsetof(cube_AppearanceData, wing_offset) + 8, &nan, 4);
    CHECK(refusal(with_field(13, app)) != "");
    app = e.fields[13];
    const int16_t model = 300;   // the model numbers are not floats
    memcpy(app.data() + offsetof(cube_AppearanceData, head_model), &model, 2);
    CHECK(refusal(with_field(13, app)) == "");
}

TEST_CASE("server guard: a field cut short is not checked, as the game does not copy it") {
    Entity e;
    e.fields.erase(44);
    Bytes raw = e.raw();
    // hostility 3 as the last field, then cut it off: the mask still names it
    Entity cut;
    cut.fields = {{0, e.fields[0]}, {7, Bytes{3}}};
    raw = cut.raw();
    raw.pop_back();
    CHECK(refusal(packet_entity(raw)) == "");
    raw.push_back(3);
    CHECK(refusal(packet_entity(raw)) != "");
}

TEST_CASE("server guard: other packets") {
    CHECK(refusal(zone(kZone, 0, kZonesPerSide - 1)) == "");
    CHECK(refusal(zone(kZone, -1, 0)).find("zone") != std::string::npos);
    CHECK(refusal(zone(kZone, 0, kZonesPerSide)) != "");
    CHECK(refusal(zone(kRegion, kRegionsPerSide, 0)).find("region") != std::string::npos);

    Bytes h = hit_body();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    memcpy(h.data() + offsetof(cube_Hit, damage), &nan, 4);
    CHECK(refusal(packet_fixed(kHit, h)).find("hit: damage") != std::string::npos);
    h = hit_body();
    const int64_t outside = kWorldSize + 1;
    memcpy(h.data() + offsetof(cube_Hit, pos), &outside, 8);
    CHECK(refusal(packet_fixed(kHit, h)) != "");

    Bytes p = shot_body();
    const float big = 1e9f;
    memcpy(p.data() + offsetof(cube_Projectile, velocity), &big, 4);
    CHECK(refusal(packet_fixed(kShot, p)).find("projectile: velocity") != std::string::npos);
    p = shot_body();
    memcpy(p.data() + offsetof(cube_Projectile, scale), &big, 4);
    CHECK(refusal(packet_fixed(kShot, p)) != "");
}

TEST_CASE("server guard: inflate_bounded stops at the cap") {
    Bytes raw(1000, 7), out;
    std::string why;
    const Bytes z = zlib(raw);
    CHECK(inflate_bounded(z.data(), z.size(), 1000, &out, &why));
    CHECK(out == raw);
    CHECK_FALSE(inflate_bounded(z.data(), z.size(), 999, &out, &why));
    CHECK(out.empty());
    CHECK_FALSE(inflate_bounded(z.data(), z.size() - 3, 1000, &out, &why));   // the stream does not end
}

TEST_CASE("server guard: budget") {
    Budget b;
    std::string why;
    for (uint32_t i = 0; i < kMaxChatsPerWindow; ++i) REQUIRE(b.spend(1000, 1, 20, 1, &why));
    CHECK_FALSE(b.spend(1000 + kBudgetWindowMs - 1, 1, 20, 1, &why));
    CHECK(why.find("chat") != std::string::npos);
    Budget c;
    CHECK(c.spend(0, 1, 20, 1, &why));
    CHECK(c.spend(kBudgetWindowMs, kMaxPacketsPerWindow, 20, 0, &why));   // a new window
    CHECK_FALSE(c.spend(kBudgetWindowMs + 1, 1, 0, 0, &why));
    CHECK(why.find("packets") != std::string::npos);
    Budget d;
    CHECK_FALSE(d.spend(5, 1, kMaxBytesPerWindow + 1, 0, &why));
    CHECK(why.find("bytes") != std::string::npos);
}

TEST_CASE("server guard: addresses") {
    Addresses a;
    std::string why;
    const uint32_t one = 0x0100007F, two = 0x0200000A;
    for (uint32_t i = 0; i < kMaxOpenPerAddress; ++i) REQUIRE(a.admit(one, 1000, &why));
    CHECK_FALSE(a.admit(one, 1000, &why));
    CHECK(why.find("too many connections") != std::string::npos);
    CHECK(a.admit(two, 1000, &why));   // another address is not affected
    a.closed(one);
    CHECK(a.open(one) == kMaxOpenPerAddress - 1);
    CHECK(a.admit(one, 1000, &why));

    Addresses m;   // new connections a minute
    for (uint32_t i = 0; i < kMaxNewPerMinute; ++i) {
        REQUIRE(m.admit(one, 2000 + i, &why));
        m.closed(one);
    }
    CHECK_FALSE(m.admit(one, 2000 + kMaxNewPerMinute, &why));
    CHECK(why.find("in a minute") != std::string::npos);
    CHECK(m.admit(one, 2000 + 60000, &why));

    Addresses s;   // strikes
    for (uint32_t i = 0; i < kStrikeLimit; ++i) s.strike(one, 10000 + i);
    CHECK_FALSE(s.admit(one, 20000, &why));
    CHECK(why.find("repeated") != std::string::npos);
    CHECK_FALSE(s.admit(one, 10000 + kStrikeWindowMs - 1, &why));
    CHECK(s.admit(one, 10000 + kStrikeWindowMs + kStrikeLimit, &why));   // they aged out
    CHECK(address_text(one) == "127.0.0.1");
}

TEST_CASE("server guard: fuzz of its own parsing") {
    // Random streams and mutated sessions, in random chunks: no crash, a refusal stays, and the chunking never changes the
    // verdict or the reason.
    std::mt19937 rng(20261212);
    const Bytes base = session();
    int refused = 0;
    for (int round = 0; round < 3000; ++round) {
        Bytes b;
        if (round % 3 == 0) {
            b = hello();
            const size_t n = rng() % 600;
            for (size_t i = 0; i < n; ++i) b.push_back((uint8_t)(rng() % 4 ? rng() % 16 : rng()));
        } else {
            b = base;
            const int flips = 1 + (int)(rng() % 6);
            for (int i = 0; i < flips; ++i) {
                const size_t at = rng() % b.size();
                switch (rng() % 3) {
                case 0: b[at] ^= (uint8_t)(1u << (rng() % 8)); break;
                case 1: b[at] = (uint8_t)rng(); break;
                default: b.erase(b.begin() + (long)at, b.begin() + (long)std::min(b.size(), at + 1 + rng() % 8)); break;
                }
            }
        }
        Stream whole(round % 2 == 0);
        const bool ok = whole.feed(b.data(), b.size());
        Stream parts(round % 2 == 0);
        bool ok2 = true;
        for (size_t at = 0; at < b.size() && ok2;) {
            const size_t k = std::min(b.size() - at, (size_t)(1 + rng() % 300));
            ok2 = parts.feed(b.data() + at, k);
            at += k;
        }
        REQUIRE(ok == ok2);
        REQUIRE(whole.reason() == parts.reason());
        if (!ok) {
            ++refused;
            const uint8_t x = 0;
            REQUIRE_FALSE(whole.feed(&x, 1));
        }
    }
    CHECK(refused > 1000);
}
