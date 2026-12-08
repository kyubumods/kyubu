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

// A column as it stands: `size` cells from z `base` up.
template <class B>
struct ColumnView {
    B* cells;
    int32_t base, size;
};

// Writes `b` to cells z0 to z1 - 1 of one column: in place where the rule above applies, else through `set(z)`, the game's setBlock for
// one cell. `view()` gives the column as it is now: `set` may move it. The game makes a new array every time a column grows, so a run
// that ends above the column writes its highest cell first and the column grows once, not once a block.
template <class B, class View, class Set>
void write_column_run(View&& view, int32_t z0, int32_t z1, const B& b, Set&& set) {
    if (z1 - z0 > 1 && b.type != 0) {
        const ColumnView<B> v = view();
        if (z1 - 1 >= v.base + v.size) set(z1 - 1);
    }
    for (int32_t z = z0; z < z1;) {
        const ColumnView<B> v = view();
        z = run_in_column(v.cells, v.base, v.size, z, z1, b);
        if (z >= z1) break;
        if (b.type == 0 && z >= v.base + v.size) break;   // the game stores no air above a column
        set(z);
        ++z;
    }
}

}  // namespace kyubu::structgen
