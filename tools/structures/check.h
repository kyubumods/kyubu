// kyubu-structures, the batch check (`--check <n>`). Pure: no window.
//
// Generates `count` layouts of a structure, world seeds first_seed, first_seed + 1, ..., the instance anchored at column (0, 0) on
// a terrain stand-in, with the same calls the loader makes (structgen::generate), and validates each (validate_layout). A layout is
// bad when the grower marked it failed or it is not valid; its problems are counted by kind. Exit code 0 when every layout is good,
// 1 when one is not (kExitBad); the tool itself uses 2 for a load or usage error.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "scene.h"

namespace kstructures {

constexpr int kExitBad = 1;
constexpr int kExitError = 2;

struct CheckOptions {
    uint32_t count = 100;
    uint64_t first_seed = 1;
    Ground ground = Ground::Flat;
};

struct CheckReport {
    std::string structure;
    uint32_t layouts = 0;
    uint32_t bad = 0;            // failed or invalid
    uint32_t failed = 0;         // marked failed by the grower
    // problems, counted once per layout that has them
    uint32_t overlaps = 0, unreachable = 0, missing_required = 0, open_connectors = 0, over_max = 0, other = 0;
    uint32_t pieces_min = 0, pieces_max = 0;
    uint64_t pieces_total = 0;
    uint32_t attempts_max = 0;
    uint64_t attempts_total = 0;
    sg::Vec3i largest;           // the largest bounding box, by cells
    uint64_t largest_seed = 0;
    // the first problems found: seed and line
    std::vector<std::pair<uint64_t, std::string>> examples;
};

CheckReport run_check(const sg::Structure& s, const CheckOptions& o);
// The report as text, a line each, ending with "ok" or "BAD n of m".
std::string format_report(const CheckReport& r, const CheckOptions& o);
inline int check_exit_code(const CheckReport& r) { return r.bad ? kExitBad : 0; }

}  // namespace kstructures
