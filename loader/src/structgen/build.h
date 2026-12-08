// Structure generation, the builder of custom generators.
//
// A custom generator is a function a mod registers for a structure id instead of the grower. It receives a Builder for one attempt
// (the structure, the attempt's generator, the anchor) and lays the layout itself with three calls: place a piece, add a prop, fill
// a box. Helpers put a piece or the kind's cap against a placed connector, as the grower does.
//
// - The builder refuses nothing that validity decides: an overlap, an open connector or a missing required piece is found when
//   the attempt is validated (validate_layout in grow.h, the same rules as the grower's layouts). It refuses only what cannot be
//   placed at all: an unknown piece or connector, connectors that cannot meet. Those calls return -1 and write a log line.
// - The grower's limits (budget, depth, reach, height) do not hold here; `fits` and `in_limits` let a generator ask.
// - finish(): the placed pieces' props by the grower's rule (marker params, a drawn choice, the table's), drawn from a fork of the
//   attempt's generator, then the props added by add_prop in their order; then the bounds. A generator that calls fail() gets a
//   layout marked failed.
// - build() runs the generator as grow() runs the grower: attempts 0, 1, ... seeded by instance_seed(world_seed, id, anchor.x,
//   anchor.y, attempt), up to `growth.layout_tries`, the first valid layout, else the last marked failed.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "structgen/grow.h"
#include "structgen/layout.h"
#include "structgen/rng.h"
#include "structgen/structure.h"

namespace kyubu::structgen {

class Builder {
public:
    Builder(const Structure& s, uint64_t seed, Vec3i anchor, GrowLog* log = nullptr);

    const Structure& structure() const { return s_; }
    // The ground the layout is laid on (terrain.h's GroundFn): the z of a column's highest solid block. False when the builder has
    // none. A generator that reads it keeps to columns whose region is held, or the layout is dropped.
    bool ground(int32_t x, int32_t y, int32_t* z) const;
    void set_ground(const std::function<int32_t(int32_t, int32_t)>* ground) { ground_ = ground; }
    Vec3i anchor() const { return anchor_; }
    Rng& rng() { return rng_; }
    const Layout& layout() const { return layout_; }

    // Indices into structure().pieces and into a piece's connectors, -1 when absent.
    int piece(std::string_view name) const { return s_.find_piece(name); }
    int connector(uint32_t piece, std::string_view name) const;

    // Puts piece `piece`, turned by `rot` quarter turns, with the lowest corner of the turned piece at `pos`. Returns its index in
    // the layout; -1 for an unknown piece.
    int place(uint32_t piece, Vec3i pos, int rot);
    // Puts piece `piece` so that its connector `conn` meets connector `at_conn` of placed piece `at` face to face (placement_to_meet;
    // `rot` is used by a vertical pair only). -1 when an index is wrong or the connectors cannot meet.
    int attach(uint32_t at, uint32_t at_conn, uint32_t piece, uint32_t conn, int rot = 0);
    // Closes connector `at_conn` of placed piece `at` with its kind's cap. -1 as for attach.
    int cap(uint32_t at, uint32_t at_conn);

    void add_prop(Prop p);
    // A box of one block; an air block (type 0) carves. An empty box is ignored.
    void fill(const Box& box, Block block);
    // Marks the layout failed; `reason` goes to the log.
    void fail(std::string reason);

    // Whether `p` overlaps no placed piece; whether it lies in the grower's limits around the anchor (growth.reach, growth.height).
    bool fits(const PlacedPiece& p) const;
    bool in_limits(const PlacedPiece& p) const;
    // The connectors of placed pieces that meet no connector of another placed piece, as (layout index, connector) pairs.
    std::vector<std::pair<uint32_t, uint32_t>> open_connectors() const;

    // The layout, once: props and bounds added as above. The builder is empty afterwards.
    Layout finish();

private:
    void note(std::string line);

    const Structure& s_;
    Rng rng_;
    Rng props_rng_;
    Vec3i anchor_;
    GrowLog* log_;
    const std::function<int32_t(int32_t, int32_t)>* ground_ = nullptr;
    Layout layout_;
    std::vector<Prop> added_;
};

// A custom generator: lays one attempt through the builder.
using Generator = std::function<void(Builder&)>;

// One attempt from one seed, not validated (as grow_once).
Layout build_once(const Structure& s, const Generator& gen, uint64_t seed, Vec3i anchor, GrowLog* log = nullptr,
                  const std::function<int32_t(int32_t, int32_t)>* ground = nullptr);

// The layout of one instance laid by `gen`, with the retries of grow(). `attempts_used` gets the number of attempts made.
Layout build(const Structure& s, const Generator& gen, uint64_t world_seed, Vec3i anchor, GrowLog* log = nullptr,
             uint32_t* attempts_used = nullptr, const std::function<int32_t(int32_t, int32_t)>* ground = nullptr);

}  // namespace kyubu::structgen
