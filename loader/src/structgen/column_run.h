// Structure generation: a run of equal blocks written into one column of a zone being made.
//
// cube::World::setBlock finds the column again for every block. Where the column already holds a cell, its effect is one small rule,
// and this applies that rule to a whole run: a cell not flagged under water takes the block; a flagged cell takes only a block with a
// kind, and keeps the flag. Everything else stays with the game's own call: a cell the column does not hold (it grows, and rock fills
// under it) and an empty non-interior block at z 0 or below (it becomes water). Pure, so a unit test can compare it with the rule.
#pragma once
#include <algorithm>
#include <cstdint>

namespace kyubu::structgen {

inline constexpr uint8_t kRunKindMask = 0x1F;
inline constexpr uint8_t kRunInterior = 0x40;
inline constexpr uint8_t kRunUnderwater = 0x80;

// Stores `b` in cells z to z1 - 1 for as long as the column holds them and the rule above applies. Returns the first z not stored: z1
// when all were, else the cell the game's setBlock has to write. `B` has a uint8_t member `type`.
template <class B>
int32_t run_in_column(B* cells, int32_t base, int32_t size, int32_t z, int32_t z1, const B& b) {
    if (!cells || z < base) return z;
    if (z <= 0 && !(b.type & (kRunKindMask | kRunInterior))) return z;
    const int32_t end = std::min(z1, base + size);
    for (; z < end; ++z) {
        B& c = cells[z - base];
        if (!(c.type & kRunUnderwater)) {
            c = b;
        } else if (b.type & kRunKindMask) {
            c = b;
            c.type = uint8_t(c.type | kRunUnderwater);
        }
    }
    return z;
}

}  // namespace kyubu::structgen
