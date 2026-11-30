// Structure generation, the built-in grower and layout validation.
//
// The grower turns a loaded structure, a seed and an anchor into a layout:
//
// - The start piece goes first, turned by a drawn quarter turn, its footprint centred on the anchor column, its floor at the
//   anchor's z. Its depth is 0.
// - Open connectors are taken first in, first out. When a piece is placed, the first of its other connectors (in sidecar order)
//   is opened; each later one is opened with the chance `growth.branch`, else it is capped at once.
// - At an open connector: when another open connector meets it face to face (same kind, same cells), the two are joined and
//   nothing is placed. Otherwise, unless the parent is at `growth.depth` or the budget has no room, a piece is drawn by weight
//   among those that may follow the parent (`growth.follow`), are under their `max`, and have a connector of the kind; then one of
//   its connectors of the kind, uniformly. It is turned so that the connectors meet face to face (a vertical pair takes a drawn
//   quarter turn) and refused when the two connectors' cells differ in size, it overlaps a placed piece, it leaves the
//   structure's limits (`growth.reach`, `growth.height` around the anchor), or the pieces plus the open connectors would exceed
//   the budget (every open connector may need a cap). `growth.tries` draws, then the connector is capped.
// - A cap is the kind's cap piece, at depth parent + 1 (it may be one beyond `growth.depth`), drawn nothing. A cap that overlaps
//   or leaves the limits leaves the connector open, and the layout is invalid.
// - The finished layout is validated. An invalid one is grown again from the next attempt's seed (instance_seed's `attempt`),
//   `growth.layout_tries` times in all; the last is returned marked failed.
// - Props: each placed piece's props in order, turned with the piece. A prop takes its marker's params, then those of a choice
//   drawn by weight from its prop table, then the table's own; a key already present is not replaced. The choice draws come from
//   a fork of the attempt's generator, so a prop table's choices do not change the pieces.
//
// A valid layout: the first piece is the start; no two pieces overlap; every connector of every piece meets exactly one connector
// of another piece face to face, of its kind (so every connector is closed and caps open nothing); every piece is reached from the
// first through such matches; no piece is placed more than its `max`; every requirement holds, a piece's depth being its number
// of matches from the first. Budget, depth and limits are rules of the grower, not of validity: a custom generator may
// differ.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "structgen/layout.h"
#include "structgen/rng.h"
#include "structgen/structure.h"

namespace kyubu::structgen {

// What the grower did, line by line, for the tool (why a connector was capped, why an attempt was retried).
struct GrowLog {
    std::vector<std::string> lines;
};

// One attempt from one seed, without retry; `failed` is set when the attempt left a connector open. Not validated.
Layout grow_once(const Structure& s, uint64_t seed, Vec3i anchor, GrowLog* log = nullptr);

// The layout of one instance: attempts 0, 1, ... seeded by instance_seed(world_seed, s.def.id, anchor.x, anchor.y, attempt),
// the first valid one, else the last marked failed. `attempts_used` gets the number of attempts made.
Layout grow(const Structure& s, uint64_t world_seed, Vec3i anchor, GrowLog* log = nullptr, uint32_t* attempts_used = nullptr);

// The problems of a layout against the rules above, one line each; empty when it is valid. `depth_out`, when given, gets each
// piece's depth (-1 for a piece not reached).
std::vector<std::string> validate_layout(const Structure& s, const Layout& l, std::vector<int>* depth_out = nullptr);

// The world cells and facing of connector `c` of a placed piece.
Box placed_connector_cells(const Structure& s, const PlacedPiece& p, size_t c);
Dir placed_connector_facing(const Structure& s, const PlacedPiece& p, size_t c);

// Whether connector `a` of `pa` meets connector `b` of `pb` face to face, of one kind (the match of validity).
bool connectors_meet(const Structure& s, const PlacedPiece& pa, size_t a, const PlacedPiece& pb, size_t b);

// Where piece `piece` goes so that its connector `conn` meets connector `at_conn` of `at` face to face. A horizontal pair has one
// turn; a vertical pair meets at any turn and takes `vertical_rot`. False when the kinds differ, the facings cannot be turned to
// meet, or the two connectors' cells differ in size.
bool placement_to_meet(const Structure& s, const PlacedPiece& at, size_t at_conn, uint32_t piece, size_t conn, int vertical_rot,
                       PlacedPiece* out);

// Appends the props of every placed piece, in piece order, by the rule above (marker params, a drawn choice, the table's). The
// grower and the builder draw the choices from `rng.fork(hash_name("props"))` of the attempt's generator.
void add_piece_props(const Structure& s, Layout& l, Rng& rng);

}  // namespace kyubu::structgen
