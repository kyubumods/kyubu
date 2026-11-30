// kyubu-structures, the batch check (check.h).
#include "check.h"

#include <algorithm>
#include <cstdio>

namespace kstructures {

namespace {

bool has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

int64_t cells(sg::Vec3i v) { return int64_t(v.x) * v.y * v.z; }

}  // namespace

CheckReport run_check(const sg::Structure& s, const CheckOptions& o) {
    CheckReport r;
    r.structure = s.def.id;
    const sg::GroundFn ground = ground_fn(o.ground);
    for (uint32_t i = 0; i < o.count; ++i) {
        const uint64_t seed = o.first_seed + i;
        uint32_t attempts = 0;
        const sg::Layout l = sg::generate(s, seed, 0, 0, ground, nullptr, nullptr, &attempts);
        const std::vector<std::string> problems = sg::validate_layout(s, l);
        ++r.layouts;
        r.attempts_total += attempts;
        r.attempts_max = std::max(r.attempts_max, attempts);
        const uint32_t n = uint32_t(l.pieces.size());
        r.pieces_min = r.layouts == 1 ? n : std::min(r.pieces_min, n);
        r.pieces_max = std::max(r.pieces_max, n);
        r.pieces_total += n;
        if (!l.bounds.empty() && cells(l.bounds.size()) > cells(r.largest)) {
            r.largest = l.bounds.size();
            r.largest_seed = seed;
        }
        if (l.failed) ++r.failed;
        if (!l.failed && problems.empty()) continue;
        ++r.bad;
        bool ov = false, un = false, req = false, open = false, max = false, oth = false;
        for (const std::string& p : problems) {
            if (has(p, " overlaps ")) ov = true;
            else if (has(p, "is not reached")) un = true;
            else if (p.rfind("growth.require", 0) == 0) req = true;
            else if (has(p, " is open") || has(p, " connectors")) open = true;
            else if (has(p, "its max is")) max = true;
            else oth = true;
        }
        r.overlaps += ov;
        r.unreachable += un;
        r.missing_required += req;
        r.open_connectors += open;
        r.over_max += max;
        r.other += oth;
        if (r.examples.size() < 10) r.examples.emplace_back(seed, problems.empty() ? std::string("marked failed") : problems[0]);
    }
    return r;
}

std::string format_report(const CheckReport& r, const CheckOptions& o) {
    std::string out;
    char buf[256];
    std::snprintf(buf, sizeof buf, "structure %s: %u layouts, seeds %llu to %llu, ground %s, anchor (0, 0)\n", r.structure.c_str(),
                  r.layouts, (unsigned long long)o.first_seed, (unsigned long long)(o.first_seed + (r.layouts ? r.layouts - 1 : 0)),
                  ground_name(o.ground));
    out += buf;
    std::snprintf(buf, sizeof buf, "failed %u, invalid %u (overlaps %u, unreachable %u, missing required %u, open connectors %u, over max %u, other %u)\n",
                  r.failed, r.bad, r.overlaps, r.unreachable, r.missing_required, r.open_connectors, r.over_max, r.other);
    out += buf;
    std::snprintf(buf, sizeof buf, "pieces %u to %u (mean %.1f), attempts mean %.2f, at most %u\n", r.pieces_min, r.pieces_max,
                  r.layouts ? double(r.pieces_total) / r.layouts : 0.0, r.layouts ? double(r.attempts_total) / r.layouts : 0.0,
                  r.attempts_max);
    out += buf;
    std::snprintf(buf, sizeof buf, "largest box %d x %d x %d (seed %llu)\n", r.largest.x, r.largest.y, r.largest.z,
                  (unsigned long long)r.largest_seed);
    out += buf;
    for (const auto& e : r.examples) {
        std::snprintf(buf, sizeof buf, "  seed %llu: ", (unsigned long long)e.first);
        out += buf + e.second + "\n";
    }
    if (r.bad) {
        std::snprintf(buf, sizeof buf, "BAD %u of %u\n", r.bad, r.layouts);
        out += buf;
    } else {
        out += "ok\n";
    }
    return out;
}

}  // namespace kstructures
