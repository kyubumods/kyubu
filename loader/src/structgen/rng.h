// Structure generation, the random generator.
//
// structgen never calls rand(): the game seeds the C generator per zone and draws its plants and creatures from it, so a draw of ours
// would change vanilla zones. This is SplitMix64 (Steele, Lea, Flood 2014): the state is one 64-bit counter that steps by the golden
// gamma 0x9E3779B97F4A7C15, and an output is mix64 of the state. Integers only, no global state, the same sequence on every build.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace kyubu::structgen {

// The SplitMix64 finalizer: a bijection of 64 bits. mix64(0) is 0.
uint64_t mix64(uint64_t x);

// FNV-1a, 64 bits, over the bytes of the text.
uint64_t hash_name(std::string_view text);

// The seed of one structure instance: the world seed, the structure id, the anchor column (world block coordinates) and the attempt
// (0 first; the grower raises it when a layout has to be retried).
uint64_t instance_seed(uint64_t world_seed, std::string_view structure_id, int32_t anchor_x, int32_t anchor_y, uint32_t attempt);

class Rng {
public:
    explicit Rng(uint64_t seed) : state_(seed) {}

    uint64_t next();

    // Uniform in [0, n), without modulo bias (draws again below a threshold). 0 when n is 0, and then nothing is drawn.
    uint64_t below(uint64_t n);

    // Uniform in [lo, hi], both included. lo when hi <= lo, and then nothing is drawn.
    int32_t range(int32_t lo, int32_t hi);

    // True num times out of den. Never when den is 0 (nothing drawn); always when num >= den (one draw all the same, so the
    // sequence after it does not depend on the values).
    bool chance(uint32_t num, uint32_t den);

    // An index in [0, count) with a probability proportional to its weight. -1 when the weights sum to 0, and then nothing is drawn.
    int pick_weighted(const uint32_t* weights, size_t count);

    // An independent generator for a sub-task, named by a tag. This generator does not advance, so adding a fork later leaves the
    // rest of the sequence as it was.
    Rng fork(uint64_t tag) const;

    uint64_t state() const { return state_; }

private:
    uint64_t state_;
};

}  // namespace kyubu::structgen
