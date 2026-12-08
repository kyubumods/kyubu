// The flyover's arithmetic: which biome a climate record is, and a smooth height for the camera over the ground.
// No game access. Places are in blocks: x east, y north, z up.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace flyover {

enum Biome { Greenlands, Ocean, Jungle, Desert, Lava, Snow, kBiomes };   // the order of the tour

inline const char* biome_name(int b) {
    static const char* const names[kBiomes] = {"greenlands", "ocean", "jungle", "desert", "lava", "snow"};
    return names[b];
}

// A region's climate record: the world generator draws these ranges. A land biome that sits barely above the sea would
// show mostly water, so it is passed over (-1), as is a sea too shallow to read as ocean.
inline int classify(bool firelands, float humidity, float temperature, int height) {
    if (height <= -40) return Ocean;
    if (height < 15) return -1;
    if (firelands) return Lava;
    if (temperature < 0.2f) return Snow;
    if (temperature > 0.85f) {
        if (humidity < 0.2f) return Desert;
        if (humidity > 0.8f) return Jungle;
        return -1;
    }
    return Greenlands;
}

// One of a region's 8 by 8 squares, as the world generator filed it (kinds: the game's area record kinds).
enum Kind { kNone = 0, kCity = 1, kMountain = 2, kForest = 3, kLake = 4, kRuins = 5, kCanyon = 6, kValley = 7, kPortal = 10,
            kRock = 11, kTree = 12, kPeak = 13, kCastle = 14, kIsland = 15 };
struct Square {
    int kind = kNone;
    double x = 0, y = 0;     // its centre; 0, 0 for a square of another climate
    double radius = 0;
};

inline const char* kind_name(int kind) {
    static const char* const names[] = {"open land", "city", "mountain", "forest", "lake", "ruins", "canyon", "valley", "crater",
                                        "cave", "portal", "giant rock", "giant tree", "peak", "castle", "island"};
    return kind >= 0 && kind < 16 ? names[kind] : "?";
}

constexpr double kClear = 800.0;   // blocks from the aim to anything built: farther than the game draws
inline bool built(int kind) { return kind == kCity || kind == kRuins || kind == kPortal || kind == kCastle; }

// how good a kind of square looks for a biome: smaller is better
inline int taste(int biome, int kind) {
    static const int liked[kBiomes][7] = {
        {kForest, kMountain, kValley, kTree, kLake, kRock, kCanyon},   // greenlands
        {kIsland, kRock, kTree, kMountain, -1, -1, -1},                // ocean
        {kForest, kTree, kCanyon, kMountain, kValley, kLake, -1},      // jungle
        {kCanyon, kRock, kMountain, kValley, -1, -1, -1},              // desert
        {kMountain, kCanyon, kRock, kValley, -1, -1, -1},              // lava
        {kMountain, kForest, kValley, kPeak, kTree, kLake, -1},        // snow
    };
    for (int i = 0; i < 7; ++i)
        if (liked[biome][i] == kind) return i;
    return 7;
}

// The n-th best (from 0, wrapping) natural square of a region with nothing built near it, or -1 when there is none.
// The best liked kinds first, then the nearest to the climate's own column, where the biome is purest.
inline int pick(int biome, const std::vector<Square>& squares, double column_x, double column_y, int n) {
    std::vector<int> good;
    for (size_t i = 0; i < squares.size(); ++i) {
        const Square& s = squares[i];
        if ((s.x == 0 && s.y == 0) || built(s.kind)) continue;
        bool clear = true;
        for (const Square& b : squares) {
            if (!built(b.kind) || (b.x == 0 && b.y == 0)) continue;
            const double reach = b.kind == kCity || b.kind == kRuins ? b.radius : 0.0;   // a castle or portal is one spot
            clear = clear && std::hypot(s.x - b.x, s.y - b.y) - reach >= kClear;
        }
        if (clear) good.push_back(static_cast<int>(i));
    }
    if (good.empty()) return -1;
    const auto rank = [&](int i) {
        const Square& s = squares[i];
        return taste(biome, s.kind) * 1e7 + std::hypot(s.x - column_x, s.y - column_y);
    };
    std::sort(good.begin(), good.end(), [&](int a, int b) { return rank(a) < rank(b); });
    return good[static_cast<size_t>(n) % good.size()];
}

// how far before a square's centre the camera stops, so that what stands there is still ahead of it
inline double lead(int kind) { return kind == kMountain || kind == kPeak || kind == kIsland ? 350.0 : 150.0; }

constexpr double kStep = 8.0;     // blocks between two ground samples along the path
constexpr int kReach = 10;        // samples each way the highest ground is taken from (80 blocks)
constexpr int kBlur = 5;          // half width of each of the two averages; together they stay within kReach

// The camera's heights from the ground under each sample: never under ground + clearance, and with no sharp bends.
inline std::vector<double> heights(const std::vector<double>& ground, double clearance) {
    const int n = static_cast<int>(ground.size());
    const auto at = [n](const std::vector<double>& v, int i) { return v[std::clamp(i, 0, n - 1)]; };
    std::vector<double> out(n);
    for (int i = 0; i < n; ++i) {
        double high = at(ground, i);
        for (int j = -kReach; j <= kReach; ++j) high = std::max(high, at(ground, i + j));
        out[i] = high + clearance;
    }
    for (int pass = 0; pass < 2; ++pass) {
        std::vector<double> next(n);
        for (int i = 0; i < n; ++i) {
            double sum = 0;
            for (int j = -kBlur; j <= kBlur; ++j) sum += at(out, i + j);
            next[i] = sum / (2 * kBlur + 1);
        }
        out.swap(next);
    }
    return out;
}

// the height at sample position s (Catmull-Rom, so the climb has no corners)
inline double height_at(const std::vector<double>& h, double s) {
    const int n = static_cast<int>(h.size());
    if (n == 0) return 0;
    s = std::clamp(s, 0.0, static_cast<double>(n - 1));
    const int i = static_cast<int>(s);
    const double t = s - i;
    const auto at = [&](int k) { return h[std::clamp(k, 0, n - 1)]; };
    const double a = at(i - 1), b = at(i), c = at(i + 1), d = at(i + 2);
    return b + 0.5 * t * (c - a + t * (2 * a - 5 * b + 4 * c - d + t * (3 * (b - c) + d - a)));
}

// how black the screen is at time t of a shot of `seconds`, with `fade` seconds in and out
inline double blackness(double t, double seconds, double fade) {
    if (fade <= 0) return 0;
    return std::clamp(std::max(1.0 - t / fade, 1.0 - (seconds - t) / fade), 0.0, 1.0);
}

}  // namespace flyover
