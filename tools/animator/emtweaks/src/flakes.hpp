// The flakes effect without the game: small 3D pieces, each a few voxels joined together in the caller's colours, that leave the
// surface of an ellipsoid, tumble, fall, may land on a floor and shrink away. Every piece is a pure function of the seed and its age,
// so clients given the same definition draw the same pieces. Nothing here touches Direct3D or the game, so the unit tests build it
// on its own (test_flakes.cpp).
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "../api/emtweaks.h"

namespace flakes {

constexpr double kUnitsPerBlock = 65536.0;
constexpr double kPi = 3.14159265358979323846;
constexpr uint32_t kMaxEffects = 32;
constexpr uint32_t kMaxCells = 64;       // voxels in a piece
constexpr uint32_t kDefaultCellsMin = 5, kDefaultCellsMax = 10;
constexpr float kDefaultVoxel = 1.2f / 18.0f, kDefaultSpeed = 3.5f, kDefaultSpeedRandom = 0.55f, kDefaultLift = 1.5f,
                kDefaultGravity = 14.0f, kDefaultDrag = 1.8f, kDefaultLife = 1.2f, kDefaultSpin = 420.0f;
constexpr double kShrinkFrom = 0.65;     // of a piece's life: whole until here, then down to nothing
constexpr double kFloorLift = 0.012;     // blocks: a landed piece rests this far above the floor
constexpr double kScanStep = 1.0 / 60.0;

struct Params {
    int64_t units[3] = {0, 0, 0};
    bool has_floor = false;
    double floor = 0;                    // blocks, from the centre
    float extent[3] = {0, 0, 0};
    uint32_t count = 0, colours = 0;
    float colour[EM_FLAKES_MAX_COLORS][3] = {};
    float voxel = kDefaultVoxel;
    uint32_t cells_min = kDefaultCellsMin, cells_max = kDefaultCellsMax;
    float speed = kDefaultSpeed, speed_random = kDefaultSpeedRandom, lift = kDefaultLift, gravity = kDefaultGravity, drag = kDefaultDrag,
          life = kDefaultLife, spin = kDefaultSpin;
    uint32_t seed = 0;
};

// One outer face of a voxel, in blocks from the piece's middle.
struct Face {
    float v[4][3];
    float n[3];
    uint8_t rgb[3];
};

struct Flake {
    float p0[3] = {0, 0, 0}, v0[3] = {0, 0, 0};
    float axis[3] = {0, 0, 1};           // the axis it tumbles round
    float phase = 0, spin = 0;           // radians, radians a second
    float life = 1, land = -1;           // seconds; land < 0: it never lands
    float reach = 0;                     // blocks: how far under its middle it touches the floor
    float rest_low = 0;                  // blocks: its lowest point under its middle, as it lies once landed
    int across[3] = {0, 0, 0};           // voxels
    uint32_t cells = 0;
    std::vector<Face> faces;
};

struct Vertex {
    float x, y, z;
    uint32_t argb;
};

struct Effect {
    uint32_t id = 0;
    Params p;
    std::vector<Flake> flakes;
    double age = 0, end = 0;             // seconds
};

// A small fixed generator: the same seed gives the same pieces on every client.
struct Rng {
    uint32_t s;
    double unit() {
        s += 0x9E3779B9u;
        uint32_t z = s;
        z = (z ^ (z >> 15)) * (z | 1u);
        z ^= z + (z ^ (z >> 7)) * (z | 61u);
        return double(z ^ (z >> 14)) / 4294967296.0;
    }
};

// A value where 0 means the default and below 0 means none.
inline float or_default(float v, float fallback) { return v == 0.0f ? fallback : v < 0.0f ? 0.0f : v; }

inline bool make_params(const EmFlakesDef* d, Params* out, std::string* why) {
    constexpr uint32_t kMinSize = offsetof(EmFlakesDef, seed) + sizeof(uint32_t);
    if (!d) {
        *why = "the definition is NULL";
        return false;
    }
    if (d->size < kMinSize) {
        *why = "def->size is " + std::to_string(d->size) + ", below " + std::to_string(kMinSize);
        return false;
    }
    std::vector<float> f = {d->extent[0], d->extent[1], d->extent[2], d->voxel_size, d->speed, d->speed_random,
                            d->lift,      d->gravity,   d->drag,      d->life,       d->spin};
    for (const auto& c : d->colors)
        for (float v : c) f.push_back(v);
    for (float v : f)
        if (!std::isfinite(v)) {
            *why = "a field is not a number";
            return false;
        }
    for (float v : d->extent)
        if (v < 0.0f || v > 64.0f) {
            *why = "extent is not 0 to 64";
            return false;
        }
    if (d->count < 1 || d->count > EM_FLAKES_MAX_COUNT) {
        *why = "count is not 1 to " + std::to_string(EM_FLAKES_MAX_COUNT);
        return false;
    }
    if (d->color_count < 1 || d->color_count > EM_FLAKES_MAX_COLORS) {
        *why = "color_count is not 1 to " + std::to_string(EM_FLAKES_MAX_COLORS);
        return false;
    }
    Params q;
    for (uint32_t i = 0; i < d->color_count; ++i)
        for (int c = 0; c < 3; ++c) {
            if (d->colors[i][c] < 0.0f || d->colors[i][c] > 1.0f) {
                *why = "a colour is not 0 to 1";
                return false;
            }
            q.colour[i][c] = d->colors[i][c];
        }
    q.voxel = d->voxel_size == 0.0f ? kDefaultVoxel : d->voxel_size;
    if (!(q.voxel > 0.0f) || q.voxel > 1.0f) {
        *why = "voxel_size is not above 0 and at most 1";
        return false;
    }
    q.cells_min = d->cells_min ? d->cells_min : kDefaultCellsMin;
    q.cells_max = d->cells_max ? d->cells_max : std::max(kDefaultCellsMax, q.cells_min);
    if (q.cells_min > kMaxCells || q.cells_max > kMaxCells || q.cells_min > q.cells_max) {
        *why = "cells_min and cells_max are not 1 to 64, least first";
        return false;
    }
    q.speed = d->speed == 0.0f ? kDefaultSpeed : d->speed;
    if (q.speed < 0.0f || q.speed > 64.0f) {
        *why = "speed is not 0 to 64";
        return false;
    }
    q.life = d->life == 0.0f ? kDefaultLife : d->life;
    if (q.life < 0.05f || q.life > 10.0f) {
        *why = "life is not 0.05 to 10 seconds";
        return false;
    }
    q.speed_random = or_default(d->speed_random, kDefaultSpeedRandom);
    if (q.speed_random > 1.0f) {
        *why = "speed_random is above 1";
        return false;
    }
    q.lift = or_default(d->lift, kDefaultLift);
    q.gravity = or_default(d->gravity, kDefaultGravity);
    q.drag = or_default(d->drag, kDefaultDrag);
    q.spin = or_default(d->spin, kDefaultSpin);
    if (q.lift > 64.0f || q.gravity > 128.0f || q.drag > 32.0f || q.spin > 7200.0f) {
        *why = "lift, gravity, drag or spin is too large (64, 128, 32, 7200)";
        return false;
    }
    for (int i = 0; i < 3; ++i) {
        q.units[i] = d->pos[i];
        q.extent[i] = d->extent[i];
    }
    q.has_floor = (d->flags & EM_FLAKES_FLOOR) != 0;
    q.floor = q.has_floor ? double(d->floor_z - d->pos[2]) / kUnitsPerBlock : 0.0;
    q.count = d->count;
    q.colours = d->color_count;
    q.seed = d->seed;
    *out = q;
    return true;
}

// Where a piece's middle is `t` seconds after the spawn if nothing stops it, in blocks from the centre: gravity with a drag.
inline void flight(const Params& p, const Flake& f, double t, double out[3]) {
    const double k = p.drag, g = p.gravity;
    if (k > 1e-6) {
        const double e = (1.0 - std::exp(-k * t)) / k;
        out[0] = f.p0[0] + f.v0[0] * e;
        out[1] = f.p0[1] + f.v0[1] * e;
        out[2] = f.p0[2] + (f.v0[2] + g / k) * e - g / k * t;
    } else {
        out[0] = f.p0[0] + f.v0[0] * t;
        out[1] = f.p0[1] + f.v0[1] * t;
        out[2] = f.p0[2] + f.v0[2] * t - 0.5 * g * t * t;
    }
}

// The first time the piece's underside reaches the floor within its life, or -1.
inline float landing(const Params& p, const Flake& f) {
    if (!p.has_floor) return -1.0f;
    const double at = p.floor + f.reach;
    double o[3];
    flight(p, f, 0.0, o);
    if (o[2] <= at) return 0.0f;
    for (double hi = kScanStep; hi < double(f.life) + kScanStep; hi += kScanStep) {
        flight(p, f, hi, o);
        if (o[2] > at) continue;
        double lo = hi - kScanStep, top = hi;
        for (int i = 0; i < 10; ++i) {
            const double mid = 0.5 * (lo + top);
            flight(p, f, mid, o);
            (o[2] > at ? lo : top) = mid;
        }
        return float(top);
    }
    return -1.0f;
}

// The turn by `angle` radians round the unit axis `a`.
inline void rotation(const float a[3], double angle, double r[3][3]) {
    const double c = std::cos(angle), s = std::sin(angle), t = 1.0 - c, x = a[0], y = a[1], z = a[2];
    r[0][0] = t * x * x + c, r[0][1] = t * x * y - s * z, r[0][2] = t * x * z + s * y;
    r[1][0] = t * x * y + s * z, r[1][1] = t * y * y + c, r[1][2] = t * y * z - s * x;
    r[2][0] = t * x * z - s * y, r[2][1] = t * y * z + s * x, r[2][2] = t * z * z + c;
}

// The piece's voxels: `cells_min` to `cells_max` of them in all, joined face to face. The first four take all three directions, so a
// piece of four or more is never flat; the rest grow from any voxel. Most take the piece's main colour, the rest any of the list. Only
// the faces that show are kept.
inline void make_chunk(const Params& p, Rng& r, Flake* f) {
    static const int kDirs[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    static const int kFirst[4][3] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    const uint32_t n = p.cells_min + std::min(p.cells_max - p.cells_min, uint32_t(r.unit() * double(p.cells_max - p.cells_min + 1)));
    std::vector<std::array<int, 3>> placed;
    placed.reserve(n);
    for (uint32_t i = 0; i < std::min(n, 4u); ++i) placed.push_back({kFirst[i][0], kFirst[i][1], kFirst[i][2]});
    while (placed.size() < n) {
        const auto& from = placed[std::min(placed.size() - 1, size_t(r.unit() * double(placed.size())))];
        const int* dir = kDirs[std::min(5, int(r.unit() * 6.0))];
        const std::array<int, 3> next = {from[0] + dir[0], from[1] + dir[1], from[2] + dir[2]};
        if (std::find(placed.begin(), placed.end(), next) == placed.end()) placed.push_back(next);
    }
    int lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
    for (const auto& c : placed)
        for (int k = 0; k < 3; ++k) {
            lo[k] = std::min(lo[k], c[k]);
            hi[k] = std::max(hi[k], c[k]);
        }
    const int nx = hi[0] - lo[0] + 1, ny = hi[1] - lo[1] + 1, nz = hi[2] - lo[2] + 1;
    f->across[0] = nx, f->across[1] = ny, f->across[2] = nz;
    f->cells = n;
    const uint32_t main = std::min(p.colours - 1, uint32_t(r.unit() * p.colours));
    std::vector<uint8_t> grid(size_t(nx) * ny * nz, 0);    // 0 empty, else the colour's number + 1
    const auto at = [&](int x, int y, int z) { return size_t(x) + size_t(nx) * (size_t(y) + size_t(ny) * size_t(z)); };
    for (const auto& c : placed) {
        const double pick = r.unit(), other = r.unit();
        const uint32_t col = pick < 0.6 ? main : std::min(p.colours - 1, uint32_t(other * p.colours));
        grid[at(c[0] - lo[0], c[1] - lo[1], c[2] - lo[2])] = uint8_t(col + 1);
    }
    const int size[3] = {nx, ny, nz};
    f->faces.clear();
    for (int z = 0; z < nz; ++z)
        for (int y = 0; y < ny; ++y)
            for (int x = 0; x < nx; ++x) {
                const uint8_t cell = grid[at(x, y, z)];
                if (!cell) continue;
                const int c[3] = {x, y, z};
                for (int axis = 0; axis < 3; ++axis)
                    for (int side = 0; side < 2; ++side) {
                        int o[3] = {x, y, z};
                        o[axis] += side ? 1 : -1;
                        if (o[axis] >= 0 && o[axis] < size[axis] && grid[at(o[0], o[1], o[2])]) continue;
                        Face q{};
                        const int b = (axis + 1) % 3, e = (axis + 2) % 3;
                        static const int kCorner[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
                        for (int k = 0; k < 4; ++k) {
                            int v[3] = {c[0], c[1], c[2]};
                            v[axis] += side;
                            v[b] += kCorner[k][0];
                            v[e] += kCorner[k][1];
                            for (int i = 0; i < 3; ++i) q.v[k][i] = float((v[i] - 0.5 * size[i]) * p.voxel);
                        }
                        q.n[axis] = side ? 1.0f : -1.0f;
                        for (int i = 0; i < 3; ++i) q.rgb[i] = uint8_t(std::lround(p.colour[cell - 1][i] * 255.0f));
                        f->faces.push_back(q);
                    }
            }
    f->reach = float(0.5 * nz * p.voxel);
}

inline void make_flakes(const Params& p, std::vector<Flake>* out, double* end) {
    Rng r{p.seed * 2654435761u + 0x1F123BB5u};
    out->clear();
    out->reserve(p.count);
    double last = 0;
    for (uint32_t i = 0; i < p.count; ++i) {
        Flake f;
        const double z = 2.0 * r.unit() - 1.0, a = 2.0 * kPi * r.unit(), s = std::sqrt(std::max(0.0, 1.0 - z * z));
        const double d[3] = {s * std::cos(a), s * std::sin(a), z};
        const double sp = double(p.speed) * (1.0 + double(p.speed_random) * (2.0 * r.unit() - 1.0));
        for (int k = 0; k < 3; ++k) {
            f.p0[k] = float(d[k] * p.extent[k]);
            f.v0[k] = float(d[k] * sp);
        }
        f.v0[2] += p.lift;
        const double az = 2.0 * r.unit() - 1.0, aa = 2.0 * kPi * r.unit(), as = std::sqrt(std::max(0.0, 1.0 - az * az));
        f.axis[0] = float(as * std::cos(aa));
        f.axis[1] = float(as * std::sin(aa));
        f.axis[2] = float(az);
        const double al = std::sqrt(double(f.axis[0]) * f.axis[0] + double(f.axis[1]) * f.axis[1] + double(f.axis[2]) * f.axis[2]);
        for (float& c : f.axis) c = float(c / al);
        f.phase = float(2.0 * kPi * r.unit());
        f.spin = float(double(p.spin) * kPi / 180.0 * (0.6 + 0.8 * r.unit()) * (r.unit() < 0.5 ? -1.0 : 1.0));
        f.life = float(double(p.life) * (0.7 + 0.6 * r.unit()));
        make_chunk(p, r, &f);
        f.land = landing(p, f);
        if (f.land >= 0.0f) {
            double m[3][3];
            rotation(f.axis, double(f.phase) + double(f.spin) * f.land, m);
            double low = 0;
            for (const Face& q : f.faces)
                for (const auto& v : q.v) low = std::min(low, m[2][0] * v[0] + m[2][1] * v[1] + m[2][2] * v[2]);
            f.rest_low = float(low);
        }
        last = std::max(last, double(f.life));
        out->push_back(std::move(f));
    }
    *end = last;
}

// How big a piece is at `t` seconds, 0 to 1.
inline double size_at(const Flake& f, double t) {
    const double from = kShrinkFrom * f.life;
    if (t <= from) return 1.0;
    return t >= f.life ? 0.0 : 1.0 - (t - from) / (f.life - from);
}

// Where the piece's middle is at `t` (blocks from the centre), its turn and its size. A landed piece stops turning and rests on the floor.
inline bool place(const Params& p, const Flake& f, double t, double c[3], double m[3][3], double* scale) {
    *scale = size_at(f, t);
    if (*scale <= 0.0) return false;
    const bool landed = f.land >= 0.0f && t >= f.land;
    const double when = landed ? double(f.land) : t;
    flight(p, f, when, c);
    rotation(f.axis, double(f.phase) + double(f.spin) * when, m);
    if (landed) c[2] = p.floor + kFloorLift - double(f.rest_low) * *scale;
    return true;
}

// The triangles of every piece still alive at `age`, relative to the centre. A face is brighter as it turns to the light.
inline void build_vertices(const Effect& e, std::vector<Vertex>& out) {
    out.clear();
    size_t faces = 0;
    for (const Flake& f : e.flakes) faces += f.faces.size();
    out.reserve(faces * 6);
    static const double kLight[3] = {0.37, 0.28, 0.886};
    for (const Flake& f : e.flakes) {
        double c[3], m[3][3], scale;
        if (!place(e.p, f, e.age, c, m, &scale)) continue;
        for (const Face& q : f.faces) {
            double facing = 0;
            for (int r = 0; r < 3; ++r) facing += kLight[r] * (m[r][0] * q.n[0] + m[r][1] * q.n[1] + m[r][2] * q.n[2]);
            const double shade = 0.58 + 0.42 * (0.5 + 0.5 * facing);
            uint32_t argb = 0xFF000000u;
            for (int k = 0; k < 3; ++k) argb |= uint32_t(std::lround(q.rgb[k] * shade)) << (16 - 8 * k);
            Vertex w[4];
            for (int k = 0; k < 4; ++k) {
                const float* v = q.v[k];
                w[k].x = float(c[0] + scale * (m[0][0] * v[0] + m[0][1] * v[1] + m[0][2] * v[2]));
                w[k].y = float(c[1] + scale * (m[1][0] * v[0] + m[1][1] * v[1] + m[1][2] * v[2]));
                w[k].z = float(c[2] + scale * (m[2][0] * v[0] + m[2][1] * v[1] + m[2][2] * v[2]));
                w[k].argb = argb;
            }
            out.push_back(w[0]);
            out.push_back(w[1]);
            out.push_back(w[2]);
            out.push_back(w[0]);
            out.push_back(w[2]);
            out.push_back(w[3]);
        }
    }
}

class Manager {
public:
    // The new id (1 or more), or 0 when kMaxEffects are alive.
    uint32_t spawn(const Params& p) {
        if (effects_.size() >= kMaxEffects) return 0;
        Effect e;
        e.id = next_id_++;
        if (next_id_ == 0) next_id_ = 1;
        e.p = p;
        make_flakes(e.p, &e.flakes, &e.end);
        effects_.push_back(std::move(e));
        return effects_.back().id;
    }
    bool cancel(uint32_t id) {
        for (size_t i = 0; i < effects_.size(); ++i)
            if (effects_[i].id == id) {
                effects_.erase(effects_.begin() + std::ptrdiff_t(i));
                return true;
            }
        return false;
    }
    void advance(double ms) {
        for (auto& e : effects_) e.age += ms / 1000.0;
        effects_.erase(std::remove_if(effects_.begin(), effects_.end(), [](const Effect& e) { return e.age >= e.end; }), effects_.end());
    }
    void clear() { effects_.clear(); }
    size_t size() const { return effects_.size(); }
    bool empty() const { return effects_.empty(); }
    const std::vector<Effect>& effects() const { return effects_; }

private:
    std::vector<Effect> effects_;
    uint32_t next_id_ = 1;
};

}  // namespace flakes
