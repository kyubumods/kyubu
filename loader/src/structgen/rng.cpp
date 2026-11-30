#include "structgen/rng.h"

namespace kyubu::structgen {

namespace {
constexpr uint64_t kGamma = 0x9E3779B97F4A7C15ull;
}

uint64_t mix64(uint64_t x) {
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

uint64_t hash_name(std::string_view text) {
    uint64_t h = 0xCBF29CE484222325ull;
    for (unsigned char c : text) {
        h ^= c;
        h *= 0x100000001B3ull;
    }
    return h;
}

uint64_t instance_seed(uint64_t world_seed, std::string_view structure_id, int32_t anchor_x, int32_t anchor_y, uint32_t attempt) {
    // The gamma is added at each step so that an all-zero input does not stay at mix64's fixed point 0.
    uint64_t h = mix64(world_seed + kGamma);
    h = mix64((h ^ hash_name(structure_id)) + kGamma);
    const uint64_t anchor = (static_cast<uint64_t>(static_cast<uint32_t>(anchor_x)) << 32) | static_cast<uint32_t>(anchor_y);
    h = mix64((h ^ anchor) + kGamma);
    return mix64((h ^ attempt) + kGamma);
}

uint64_t Rng::next() {
    state_ += kGamma;
    return mix64(state_);
}

uint64_t Rng::below(uint64_t n) {
    if (n == 0) return 0;
    // 2^64 mod n values at the bottom are left out, so that every remainder is equally likely.
    const uint64_t threshold = (0 - n) % n;
    for (;;) {
        const uint64_t r = next();
        if (r >= threshold) return r % n;
    }
}

int32_t Rng::range(int32_t lo, int32_t hi) {
    if (hi <= lo) return lo;
    const uint64_t span = static_cast<uint64_t>(static_cast<int64_t>(hi) - static_cast<int64_t>(lo)) + 1;
    return static_cast<int32_t>(static_cast<int64_t>(lo) + static_cast<int64_t>(below(span)));
}

bool Rng::chance(uint32_t num, uint32_t den) {
    if (den == 0) return false;
    return below(den) < num;
}

int Rng::pick_weighted(const uint32_t* weights, size_t count) {
    uint64_t total = 0;
    for (size_t i = 0; i < count; ++i) total += weights[i];
    if (total == 0) return -1;
    uint64_t r = below(total);
    for (size_t i = 0; i < count; ++i) {
        if (r < weights[i]) return static_cast<int>(i);
        r -= weights[i];
    }
    return -1;   // not reached: r < total
}

Rng Rng::fork(uint64_t tag) const {
    return Rng(mix64((state_ ^ mix64(tag + kGamma)) + kGamma));
}

}  // namespace kyubu::structgen
