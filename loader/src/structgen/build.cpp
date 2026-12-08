#include "structgen/build.h"

#include <algorithm>
#include <utility>

namespace kyubu::structgen {

Builder::Builder(const Structure& s, uint64_t seed, Vec3i anchor, GrowLog* log)
    : s_(s), rng_(seed), props_rng_(rng_.fork(hash_name("props"))), anchor_(anchor), log_(log) {}

void Builder::note(std::string line) {
    if (log_) log_->lines.push_back(std::move(line));
}

bool Builder::ground(int32_t x, int32_t y, int32_t* z) const {
    if (!ground_ || !*ground_) return false;
    *z = (*ground_)(x, y);
    return true;
}

int Builder::connector(uint32_t piece, std::string_view name) const {
    if (piece >= s_.pieces.size()) return -1;
    const std::vector<Connector>& cs = s_.pieces[piece].connectors;
    for (size_t c = 0; c < cs.size(); ++c)
        if (cs[c].name == name) return static_cast<int>(c);
    return -1;
}

int Builder::place(uint32_t piece, Vec3i pos, int rot) {
    if (piece >= s_.pieces.size()) {
        note("place: no piece " + std::to_string(piece) + " in the set");
        return -1;
    }
    PlacedPiece p;
    p.piece = piece;
    p.pos = pos;
    p.rot = static_cast<uint8_t>(rot & 3);
    p.size = s_.pieces[piece].size;
    layout_.pieces.push_back(p);
    note("placed '" + s_.pieces[piece].name + "' turn " + std::to_string(p.rot));
    return static_cast<int>(layout_.pieces.size() - 1);
}

int Builder::attach(uint32_t at, uint32_t at_conn, uint32_t piece, uint32_t conn, int rot) {
    if (at >= layout_.pieces.size() || piece >= s_.pieces.size() ||
        at_conn >= s_.pieces[layout_.pieces[at].piece].connectors.size() || conn >= s_.pieces[piece].connectors.size()) {
        note("attach: no such piece or connector");
        return -1;
    }
    PlacedPiece p;
    if (!placement_to_meet(s_, layout_.pieces[at], at_conn, piece, conn, rot, &p)) {
        note("attach: '" + s_.pieces[piece].name + "' connector " + connector_label(s_.pieces[piece].connectors[conn], conn) +
             " cannot meet piece " + std::to_string(at) + " connector " +
             connector_label(s_.pieces[layout_.pieces[at].piece].connectors[at_conn], at_conn));
        return -1;
    }
    return place(p.piece, p.pos, p.rot);
}

int Builder::cap(uint32_t at, uint32_t at_conn) {
    if (at >= layout_.pieces.size() || at_conn >= s_.pieces[layout_.pieces[at].piece].connectors.size()) {
        note("cap: no such piece or connector");
        return -1;
    }
    const int kind = s_.find_kind(s_.pieces[layout_.pieces[at].piece].connectors[at_conn].kind);
    return attach(at, at_conn, s_.cap_of_kind[static_cast<size_t>(kind)], 0, 0);
}

void Builder::add_prop(Prop p) { added_.push_back(std::move(p)); }

void Builder::fill(const Box& box, Block block) {
    if (!box.empty()) layout_.fills.push_back({box, block});
}

void Builder::fail(std::string reason) {
    layout_.failed = true;
    note("failed: " + reason);
}

bool Builder::fits(const PlacedPiece& p) const {
    const Box b = placed_box(p);
    return std::none_of(layout_.pieces.begin(), layout_.pieces.end(), [&](const PlacedPiece& q) { return overlaps(b, placed_box(q)); });
}

bool Builder::in_limits(const PlacedPiece& p) const {
    const Growth& g = s_.def.growth;
    const Box limits{{anchor_.x - g.reach, anchor_.y - g.reach, anchor_.z + g.z_min},
                     {anchor_.x + g.reach + 1, anchor_.y + g.reach + 1, anchor_.z + g.z_max + 1}};
    const Box b = placed_box(p);
    return intersection(b, limits) == b;
}

std::vector<std::pair<uint32_t, uint32_t>> Builder::open_connectors() const {
    std::vector<std::pair<uint32_t, uint32_t>> out;
    const std::vector<PlacedPiece>& ps = layout_.pieces;
    for (size_t i = 0; i < ps.size(); ++i)
        for (size_t c = 0; c < s_.pieces[ps[i].piece].connectors.size(); ++c) {
            bool met = false;
            for (size_t j = 0; j < ps.size() && !met; ++j) {
                if (j == i) continue;
                for (size_t d = 0; d < s_.pieces[ps[j].piece].connectors.size() && !met; ++d)
                    met = connectors_meet(s_, ps[i], c, ps[j], d);
            }
            if (!met) out.emplace_back(static_cast<uint32_t>(i), static_cast<uint32_t>(c));
        }
    return out;
}

Layout Builder::finish() {
    add_piece_props(s_, layout_, props_rng_);
    for (Prop& p : added_) layout_.props.push_back(std::move(p));
    added_.clear();
    layout_.bounds = layout_bounds(layout_);
    return std::exchange(layout_, Layout{});
}

Layout build_once(const Structure& s, const Generator& gen, uint64_t seed, Vec3i anchor, GrowLog* log,
                  const std::function<int32_t(int32_t, int32_t)>* ground) {
    Builder b(s, seed, anchor, log);
    b.set_ground(ground);
    gen(b);
    return b.finish();
}

Layout build(const Structure& s, const Generator& gen, uint64_t world_seed, Vec3i anchor, GrowLog* log, uint32_t* attempts_used,
             const std::function<int32_t(int32_t, int32_t)>* ground) {
    Layout l;
    const uint32_t tries = std::max<uint32_t>(1, s.def.growth.layout_tries);
    for (uint32_t a = 0; a < tries; ++a) {
        if (log) log->lines.push_back("attempt " + std::to_string(a));
        l = build_once(s, gen, instance_seed(world_seed, s.def.id, anchor.x, anchor.y, a), anchor, log, ground);
        if (attempts_used) *attempts_used = a + 1;
        if (l.failed) continue;
        const std::vector<std::string> problems = validate_layout(s, l);
        if (problems.empty()) return l;
        if (log)
            for (const std::string& p : problems) log->lines.push_back("invalid: " + p);
    }
    l.failed = true;
    if (log) log->lines.push_back("failed after " + std::to_string(tries) + " attempts");
    return l;
}

}  // namespace kyubu::structgen
