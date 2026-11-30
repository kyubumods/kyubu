#include "structgen/grow.h"

#include <algorithm>
#include <deque>
#include <string_view>

#include "structgen/rng.h"

namespace kyubu::structgen {

Box placed_connector_cells(const Structure& s, const PlacedPiece& p, size_t c) {
    return placed_box_to_world(p, s.pieces[p.piece].connectors[c].cells);
}

Dir placed_connector_facing(const Structure& s, const PlacedPiece& p, size_t c) {
    return placed_dir_to_world(p, s.pieces[p.piece].connectors[c].facing);
}

namespace {

bool is_vertical(Dir d) { return d == Dir::ZPos || d == Dir::ZNeg; }

std::string piece_label(const Structure& s, size_t placed, const PlacedPiece& p) {
    return "piece " + std::to_string(placed) + " '" + s.pieces[p.piece].name + "'";
}

std::string conn_label(const Structure& s, size_t placed, const PlacedPiece& p, size_t c) {
    return piece_label(s, placed, p) + " connector " + connector_label(s.pieces[p.piece].connectors[c], c);
}

// The turn that makes connector facing `own` face `want`, -1 when none does. A vertical pair returns 0: any turn does.
int turn_to(Dir own, Dir want) {
    if (is_vertical(own) || is_vertical(want)) return own == want ? 0 : -1;
    return (static_cast<int>(want) - static_cast<int>(own) + 4) & 3;
}

// The placed piece whose connector `c`, turned by `rot`, has its cells at `cells`; false when the sizes differ.
bool place_at(const Piece& piece, uint32_t index, size_t c, int rot, const Box& cells, PlacedPiece* out) {
    const Box own = rotate_box(piece.connectors[c].cells, piece.size, rot);
    if (own.size() != cells.size()) return false;
    out->piece = index;
    out->rot = static_cast<uint8_t>(rot & 3);
    out->size = piece.size;
    out->pos = cells.min - own.min;
    return true;
}

struct Open {
    uint32_t placed = 0;   // index into the layout's pieces
    uint32_t conn = 0;
    uint32_t depth = 0;    // the placed piece's
    bool grow = true;      // false: cap it
    bool closed = false;
};

class Grower {
public:
    Grower(const Structure& s, uint64_t seed, Vec3i anchor, GrowLog* log)
        : s_(s), g_(s.def.growth), rng_(seed), props_rng_(rng_.fork(hash_name("props"))), anchor_(anchor), log_(log) {
        limits_ = Box{{anchor.x - g_.reach, anchor.y - g_.reach, anchor.z + g_.z_min},
                      {anchor.x + g_.reach + 1, anchor.y + g_.reach + 1, anchor.z + g_.z_max + 1}};
        counts_.assign(s.pieces.size(), 0);
    }

    Layout run() {
        place_start();
        while (!queue_.empty()) {
            const uint32_t i = queue_.front();
            queue_.pop_front();
            if (!open_[i].closed) step(i);
        }
        add_props();
        layout_.bounds = layout_bounds(layout_);
        return std::move(layout_);
    }

private:
    void note(std::string line) {
        if (log_) log_->lines.push_back(std::move(line));
    }

    bool fits(const PlacedPiece& p) const {
        const Box b = placed_box(p);
        if (intersection(b, limits_) != b) return false;
        for (const PlacedPiece& q : layout_.pieces)
            if (overlaps(b, placed_box(q))) return false;
        return true;
    }

    // Whether connector `a` of `pa` meets connector `b` of `pb` face to face, of one kind.
    bool meets(const PlacedPiece& pa, size_t a, const PlacedPiece& pb, size_t b) const {
        return connectors_meet(s_, pa, a, pb, b);
    }

    // The cap that would close connector `c` of `p`; false when the cap's connector cannot be turned or sized to it.
    bool cap_for(const PlacedPiece& p, size_t c, PlacedPiece* out) const {
        const Connector& conn = s_.pieces[p.piece].connectors[c];
        const Dir facing = placed_dir_to_world(p, conn.facing);
        const Box target = translate(placed_box_to_world(p, conn.cells), dir_vec(facing));
        const uint32_t cap = s_.cap_of_kind[static_cast<size_t>(s_.find_kind(conn.kind))];
        const Piece& piece = s_.pieces[cap];
        const int rot = turn_to(piece.connectors[0].facing, opposite(facing));
        return rot >= 0 && place_at(piece, cap, 0, rot, target, out);
    }

    // The lookahead: `p`, grown at open connector `i` through its connector `x`, keeps room for the cap of every other open
    // connector and of each of its own, unless the connector would be joined instead.
    bool leaves_room(const PlacedPiece& p, size_t x, uint32_t i) const {
        const Box b = placed_box(p);
        const size_t n = s_.pieces[p.piece].connectors.size();
        auto joins_open = [&](size_t y) {
            for (size_t j = 0; j < open_.size(); ++j)
                if (j != i && !open_[j].closed && meets(p, y, layout_.pieces[open_[j].placed], open_[j].conn)) return true;
            return false;
        };
        for (size_t j = 0; j < open_.size(); ++j) {
            const Open& q = open_[j];
            if (j == i || q.closed) continue;
            const PlacedPiece& qp = layout_.pieces[q.placed];
            PlacedPiece cap;
            if (!cap_for(qp, q.conn, &cap) || !overlaps(b, placed_box(cap))) continue;
            bool joins = false;
            for (size_t y = 0; y < n && !joins; ++y) joins = y != x && meets(p, y, qp, q.conn);
            if (!joins) return false;
        }
        for (size_t y = 0; y < n; ++y) {
            if (y == x || joins_open(y)) continue;
            PlacedPiece cap;
            if (!cap_for(p, y, &cap)) return false;
            const Box cb = placed_box(cap);
            if (intersection(cb, limits_) != cb || overlaps(cb, b)) return false;
            for (const PlacedPiece& q : layout_.pieces)
                if (overlaps(cb, placed_box(q))) return false;
        }
        return true;
    }

    size_t open_count() const {
        size_t n = 0;
        for (const Open& o : open_) n += o.closed ? 0 : 1;
        return n;
    }

    // Puts the piece, opens its connectors but `used`, which is closed by its partner.
    void add(const PlacedPiece& p, uint32_t depth, int used, bool cap) {
        const uint32_t idx = static_cast<uint32_t>(layout_.pieces.size());
        layout_.pieces.push_back(p);
        ++counts_[p.piece];
        if (cap) return;
        bool first = true;
        const Piece& piece = s_.pieces[p.piece];
        for (size_t c = 0; c < piece.connectors.size(); ++c) {
            if (static_cast<int>(c) == used) continue;
            Open o;
            o.placed = idx;
            o.conn = static_cast<uint32_t>(c);
            o.depth = depth;
            o.grow = first || rng_.chance(g_.branch_ppm, 1000000);
            first = false;
            queue_.push_back(static_cast<uint32_t>(open_.size()));
            open_.push_back(o);
        }
    }

    void place_start() {
        const Piece& piece = s_.pieces[s_.start];
        PlacedPiece p;
        p.piece = s_.start;
        p.rot = static_cast<uint8_t>(rng_.below(4));
        p.size = piece.size;
        const Vec3i turned = rotate_size(piece.size, p.rot);
        p.pos = {anchor_.x - turned.x / 2, anchor_.y - turned.y / 2, anchor_.z};
        add(p, 0, -1, false);
        note("start '" + piece.name + "' turn " + std::to_string(p.rot));
    }

    // Another open connector that meets open connector `i` face to face, -1 when none.
    int partner(uint32_t i) const {
        const Open& o = open_[i];
        const PlacedPiece& p = layout_.pieces[o.placed];
        const Box cells = placed_connector_cells(s_, p, o.conn);
        const Dir facing = placed_connector_facing(s_, p, o.conn);
        const std::string& kind = s_.pieces[p.piece].connectors[o.conn].kind;
        for (size_t j = 0; j < open_.size(); ++j) {
            const Open& q = open_[j];
            if (j == i || q.closed || q.placed == o.placed) continue;
            const PlacedPiece& qp = layout_.pieces[q.placed];
            if (s_.pieces[qp.piece].connectors[q.conn].kind != kind) continue;
            if (placed_connector_facing(s_, qp, q.conn) != opposite(facing)) continue;
            if (placed_connector_cells(s_, qp, q.conn) == translate(cells, dir_vec(facing))) return static_cast<int>(j);
        }
        return -1;
    }

    bool may_follow(const Piece& parent, const Piece& child) const {
        bool listed = false;
        for (const auto& [tag, next] : g_.follow) {
            if (!parent.has_tag(tag)) continue;
            listed = true;
            for (const std::string& t : next)
                if (child.has_tag(t)) return true;
        }
        return !listed;
    }

    void step(uint32_t i) {
        const Open o = open_[i];
        const PlacedPiece parent = layout_.pieces[o.placed];
        const Piece& parent_piece = s_.pieces[parent.piece];
        const Connector& conn = parent_piece.connectors[o.conn];
        const std::string where = conn_label(s_, o.placed, parent, o.conn);

        const int j = partner(i);
        if (j >= 0) {
            open_[i].closed = open_[static_cast<size_t>(j)].closed = true;
            const Open& q = open_[static_cast<size_t>(j)];
            note(where + ": joined with " + conn_label(s_, q.placed, layout_.pieces[q.placed], q.conn));
            return;
        }

        const Dir facing = placed_dir_to_world(parent, conn.facing);
        const Box target = translate(placed_box_to_world(parent, conn.cells), dir_vec(facing));
        const int kind = s_.find_kind(conn.kind);

        std::string why;
        if (!o.grow) why = "not branched";
        else if (o.depth >= g_.depth) why = "at depth " + std::to_string(o.depth);
        if (why.empty()) {
            // The pieces that may grow here, by weight: those with a connector of the kind that can be turned to face this one.
            auto fitting = [&](const Connector& x) { return x.kind == conn.kind && turn_to(x.facing, opposite(facing)) >= 0; };
            std::vector<uint32_t> weights(s_.pieces.size(), 0);
            for (size_t k = 0; k < s_.pieces.size(); ++k) {
                const Piece& c = s_.pieces[k];
                if (s_.weight[k] == 0 || (c.max_count && counts_[k] >= c.max_count) || !may_follow(parent_piece, c)) continue;
                if (std::any_of(c.connectors.begin(), c.connectors.end(), fitting)) weights[k] = s_.weight[k];
            }
            uint32_t tries = 0, over_budget = 0;
            for (; tries < g_.tries; ++tries) {
                const int k = rng_.pick_weighted(weights.data(), weights.size());
                if (k < 0) break;
                const Piece& c = s_.pieces[static_cast<size_t>(k)];
                std::vector<size_t> usable;
                for (size_t x = 0; x < c.connectors.size(); ++x)
                    if (fitting(c.connectors[x])) usable.push_back(x);
                const size_t x = usable[rng_.below(usable.size())];
                int rot = turn_to(c.connectors[x].facing, opposite(facing));
                if (is_vertical(facing)) rot = static_cast<int>(rng_.below(4));
                PlacedPiece p;
                if (!place_at(c, static_cast<uint32_t>(k), x, rot, target, &p) || !fits(p) || !leaves_room(p, x, i)) continue;
                // The pieces, this one, and the connectors left open after it (its own but one, the others but this one).
                if (layout_.pieces.size() + 1 + (open_count() - 1) + (c.connectors.size() - 1) > g_.budget) {
                    ++over_budget;
                    continue;
                }
                open_[i].closed = true;
                add(p, o.depth + 1, static_cast<int>(x), false);
                note(where + ": '" + c.name + "' at depth " + std::to_string(o.depth + 1));
                return;
            }
            if (tries == 0) why = "no piece may follow";
            else if (over_budget == tries) why = "budget";
            else why = std::to_string(tries) + " tries refused";
        }

        const Piece& c = s_.pieces[s_.cap_of_kind[static_cast<size_t>(kind)]];
        PlacedPiece p;
        if (cap_for(parent, o.conn, &p) && fits(p)) {
            open_[i].closed = true;
            add(p, o.depth + 1, 0, true);
            note(where + ": capped (" + why + ")");
            return;
        }
        layout_.failed = true;
        note(where + ": left open, the cap '" + c.name + "' does not fit (" + why + ")");
    }

    void add_props() { add_piece_props(s_, layout_, props_rng_); }

    const Structure& s_;
    const Growth& g_;
    Rng rng_;
    Rng props_rng_;
    Vec3i anchor_;
    GrowLog* log_;
    Box limits_;
    Layout layout_;
    std::vector<uint32_t> counts_;
    std::vector<Open> open_;
    std::deque<uint32_t> queue_;
};

}  // namespace

namespace {

void add_params(Params& to, const Params& from) {
    for (const auto& kv : from)
        if (std::none_of(to.begin(), to.end(), [&](const auto& t) { return t.first == kv.first; })) to.push_back(kv);
}

}  // namespace

void add_piece_props(const Structure& s, Layout& l, Rng& rng) {
    for (size_t i = 0; i < l.pieces.size(); ++i) {
        const PlacedPiece& p = l.pieces[i];
        for (const PieceProp& pp : s.pieces[p.piece].props) {
            Prop prop;
            prop.kind = pp.kind;
            const Box b = placed_box_to_world(p, pp.cells);
            prop.pos = b.min;
            prop.size = b.size();
            prop.facing = placed_dir_to_world(p, pp.facing);
            prop.piece = static_cast<int32_t>(i);
            prop.params = pp.params;
            if (const PropTable* t = s.prop_table(pp.kind)) {
                if (!t->choices.empty()) {
                    std::vector<uint32_t> w;
                    for (const PropChoice& ch : t->choices) w.push_back(ch.weight);
                    const int k = rng.pick_weighted(w.data(), w.size());
                    if (k >= 0) add_params(prop.params, t->choices[static_cast<size_t>(k)].params);
                }
                add_params(prop.params, t->params);
            }
            l.props.push_back(std::move(prop));
        }
    }
}

bool connectors_meet(const Structure& s, const PlacedPiece& pa, size_t a, const PlacedPiece& pb, size_t b) {
    const Connector& ca = s.pieces[pa.piece].connectors[a];
    const Connector& cb = s.pieces[pb.piece].connectors[b];
    if (ca.kind != cb.kind) return false;
    const Dir fa = placed_dir_to_world(pa, ca.facing);
    if (placed_dir_to_world(pb, cb.facing) != opposite(fa)) return false;
    return placed_box_to_world(pb, cb.cells) == translate(placed_box_to_world(pa, ca.cells), dir_vec(fa));
}

bool placement_to_meet(const Structure& s, const PlacedPiece& at, size_t at_conn, uint32_t piece, size_t conn, int vertical_rot,
                       PlacedPiece* out) {
    const Connector& a = s.pieces[at.piece].connectors[at_conn];
    const Piece& c = s.pieces[piece];
    if (c.connectors[conn].kind != a.kind) return false;
    const Dir facing = placed_dir_to_world(at, a.facing);
    int rot = turn_to(c.connectors[conn].facing, opposite(facing));
    if (rot < 0) return false;
    if (is_vertical(facing)) rot = vertical_rot & 3;
    const Box target = translate(placed_box_to_world(at, a.cells), dir_vec(facing));
    return place_at(c, piece, conn, rot, target, out);
}

Layout grow_once(const Structure& s, uint64_t seed, Vec3i anchor, GrowLog* log) {
    return Grower(s, seed, anchor, log).run();
}

Layout grow(const Structure& s, uint64_t world_seed, Vec3i anchor, GrowLog* log, uint32_t* attempts_used) {
    Layout l;
    const uint32_t tries = std::max<uint32_t>(1, s.def.growth.layout_tries);
    for (uint32_t a = 0; a < tries; ++a) {
        if (log) log->lines.push_back("attempt " + std::to_string(a));
        l = grow_once(s, instance_seed(world_seed, s.def.id, anchor.x, anchor.y, a), anchor, log);
        const std::vector<std::string> problems = validate_layout(s, l);
        if (attempts_used) *attempts_used = a + 1;
        if (problems.empty()) return l;
        if (log)
            for (const std::string& p : problems) log->lines.push_back("invalid: " + p);
    }
    l.failed = true;
    if (log) log->lines.push_back("failed after " + std::to_string(tries) + " attempts");
    return l;
}

std::vector<std::string> validate_layout(const Structure& s, const Layout& l, std::vector<int>* depth_out) {
    std::vector<std::string> out;
    const size_t n = l.pieces.size();
    if (n == 0) {
        out.push_back("the layout has no piece");
        if (depth_out) depth_out->clear();
        return out;
    }
    for (size_t i = 0; i < n; ++i)
        if (l.pieces[i].piece >= s.pieces.size()) {
            out.push_back("piece " + std::to_string(i) + ": index " + std::to_string(l.pieces[i].piece) + " is not a piece of the set");
            if (depth_out) depth_out->assign(n, -1);
            return out;
        }
    if (l.pieces[0].piece != s.start)
        out.push_back(piece_label(s, 0, l.pieces[0]) + " is not the start '" + s.pieces[s.start].name + "'");

    for (size_t i = 0; i < n; ++i)
        for (size_t j = i + 1; j < n; ++j)
            if (overlaps(placed_box(l.pieces[i]), placed_box(l.pieces[j])))
                out.push_back(piece_label(s, i, l.pieces[i]) + " overlaps " + piece_label(s, j, l.pieces[j]));

    // Matches: every connector against every connector of the other pieces.
    struct End {
        uint32_t placed, conn;
        Box cells;
        Dir facing;
        const std::string* kind;
    };
    std::vector<End> ends;
    for (size_t i = 0; i < n; ++i) {
        const Piece& piece = s.pieces[l.pieces[i].piece];
        for (size_t c = 0; c < piece.connectors.size(); ++c)
            ends.push_back({static_cast<uint32_t>(i), static_cast<uint32_t>(c), placed_connector_cells(s, l.pieces[i], c),
                            placed_connector_facing(s, l.pieces[i], c), &piece.connectors[c].kind});
    }
    std::vector<std::vector<uint32_t>> next(n);
    for (size_t a = 0; a < ends.size(); ++a) {
        const End& e = ends[a];
        const Box outside = translate(e.cells, dir_vec(e.facing));
        size_t matches = 0;
        for (size_t b = 0; b < ends.size(); ++b) {
            const End& f = ends[b];
            if (f.placed == e.placed || *f.kind != *e.kind || f.facing != opposite(e.facing) || f.cells != outside) continue;
            ++matches;
            next[e.placed].push_back(f.placed);
        }
        if (matches != 1)
            out.push_back(conn_label(s, e.placed, l.pieces[e.placed], e.conn) +
                          (matches == 0 ? " is open" : " meets " + std::to_string(matches) + " connectors"));
    }

    std::vector<int> depth(n, -1);
    std::deque<uint32_t> q{0};
    depth[0] = 0;
    while (!q.empty()) {
        const uint32_t i = q.front();
        q.pop_front();
        for (uint32_t j : next[i])
            if (depth[j] < 0) depth[j] = depth[i] + 1, q.push_back(j);
    }
    for (size_t i = 0; i < n; ++i)
        if (depth[i] < 0) out.push_back(piece_label(s, i, l.pieces[i]) + " is not reached from the start");

    std::vector<uint32_t> counts(s.pieces.size(), 0);
    for (const PlacedPiece& p : l.pieces) ++counts[p.piece];
    for (size_t k = 0; k < s.pieces.size(); ++k)
        if (s.pieces[k].max_count && counts[k] > s.pieces[k].max_count)
            out.push_back("piece '" + s.pieces[k].name + "' is placed " + std::to_string(counts[k]) + " times, its max is " +
                          std::to_string(s.pieces[k].max_count));

    for (size_t r = 0; r < s.def.growth.require.size(); ++r) {
        const Requirement& q = s.def.growth.require[r];
        uint32_t have = 0;
        for (size_t i = 0; i < n; ++i) {
            const Piece& p = s.pieces[l.pieces[i].piece];
            const bool is = q.piece.empty() ? p.has_tag(q.tag) : p.name == q.piece;
            if (is && depth[i] >= 0 && static_cast<uint32_t>(depth[i]) >= q.min_depth) ++have;
        }
        if (have < q.count)
            out.push_back("growth.require #" + std::to_string(r + 1) + ": " + std::to_string(have) + " of " + std::to_string(q.count) +
                          (q.piece.empty() ? " tagged '" + q.tag + "'" : " '" + q.piece + "'") + " at depth " +
                          std::to_string(q.min_depth) + " or more");
    }
    if (depth_out) *depth_out = std::move(depth);
    return out;
}

}  // namespace kyubu::structgen
