// worldgen_fast: a zone's terrain heights on several cores (probe worldgen-fast-0720, stage 1).
//
// cube::World::generateZone works out the terrain height of the zone's 257 x 257 column corners, one cube::World::terrainHeight
// call after another (about 200 ms of its 1 s on one core). terrainHeight only reads: the
// seed's noise offsets, the region records and the zone's columns, all written before that loop; it writes nothing but its
// own stack and out-parameters (its call tree; the notes of cube::World::terrainHeight in mapping/). So when the loop's first call comes (x, y the zone's corner, the new
// zone), this mod has a pool of threads call the game's own terrainHeight for the whole square at once, the zone thread
// taking its share, and then answers the loop's calls from that table, in the loop's order. Any call out of that order is
// passed to the game, and the table is dropped for the zone. The answers are the game's own floats, so the zone is the same.
//
// The helpers run with the zone thread's x87 control word and MXCSR, so the game's float code rounds as it does there.
//
// With reuse on, the zone's later calls at a corner of the square (its paths and rivers, about 12,000 more) are answered from
// the table too: terrainHeight reads nothing that generateZone writes after the loop (the columns' firelands are written once,
// before it; region records only by generateRegionRecord), which verify checks.
//
// Options (config.toml): enabled, workers, reuse, verify (also call the game for each height answered from the table and
// count the ones that differ; the game's answer is used), hash (log a checksum of each new zone's columns and blocks).
//
//   worldgen_fast:report   zones, heights answered from the table, time spent filling it
#include <windows.h>
#include <xmmintrin.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "kyubu.hpp"

namespace {

kyubu::Mod* g_mod = nullptr;

// ---- the game (07-20; mapping/types/world.toml) ---------------------------------------------------------------------------
constexpr int kSide = 257;                          // corners per side: generateZone's heights[(y - base_y) * 257 + x - base_x]
constexpr int kCorners = kSide * kSide;
constexpr uint32_t kZoneFields = 0xA8;              // cube::Zone.fields: 256 x 256 cube::Field, column x % 256 + 256 * (y % 256)
constexpr uint32_t kZoneObjects = 0xC, kZoneSpawns = 0x18;   // std::vector {first, last, end}
constexpr uint32_t kFieldSize = 0x20, kFieldBlocks = 0x18, kFieldCount = 0x1C;

template <typename T>
T at(uintptr_t base, uint32_t off) {
    return *reinterpret_cast<const T*>(base + off);
}

using GenZoneFn = void(__attribute__((thiscall)) *)(void*, int32_t, int32_t);
using HeightFn = float(__attribute__((thiscall)) *)(void*, int32_t, int32_t, void*);
GenZoneFn n_zone;
HeightFn n_height;

// ---- options and counters ------------------------------------------------------------------------------------------------
bool g_enabled = true, g_reuse = true, g_verify = false, g_hash = false;
int g_workers = 0;
LARGE_INTEGER g_qpf;
double now_ms() {
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return static_cast<double>(q.QuadPart) * 1000.0 / static_cast<double>(g_qpf.QuadPart);
}
struct Totals {
    uint32_t zones = 0, filled = 0, broken = 0;   // zones generated, tables filled, tables dropped before their end
    uint64_t served = 0, reused = 0, differ = 0;  // calls answered in the loop, after it; with verify, answers unlike the game's
    double fill_ms = 0, zone_ms = 0;
} g_totals;

// ---- the pool ---------------------------------------------------------------------------------------------------------------
// One job at a time, from the zone thread. Each helper has its own wake event, so it takes exactly one wake a job, and the
// zone thread waits for all of them to leave the job before it sets up the next.
float g_heights[kCorners];   // [(y - base_y) * 257 + x - base_x], as generateZone's own table
struct Job {
    void* world = nullptr;
    void* zone = nullptr;
    int32_t base_x = 0, base_y = 0;
    uint16_t fpu_cw = 0;
    uint32_t mxcsr = 0;
    volatile LONG next_column = 0;
    volatile LONG pending = 0;   // helpers still in the job
} g_job;
HANDLE g_wake[32];
HANDLE g_threads[32];
HANDLE g_all_left = nullptr;
volatile LONG g_quit = 0;
int g_pool_size = 0;

void fill_columns() {
    for (;;) {
        const LONG c = InterlockedIncrement(&g_job.next_column) - 1;
        if (c >= kSide) return;
        const int32_t x = g_job.base_x + c;
        for (int r = 0; r < kSide; ++r) g_heights[r * kSide + c] = n_height(g_job.world, x, g_job.base_y + r, g_job.zone);
    }
}

DWORD WINAPI helper(void* arg) {
    HANDLE wake = static_cast<HANDLE>(arg);
    for (;;) {
        WaitForSingleObject(wake, INFINITE);
        if (g_quit) return 0;
        const uint16_t cw = g_job.fpu_cw;
        __asm__ volatile("fldcw %0" : : "m"(cw));
        _mm_setcsr(g_job.mxcsr);
        fill_columns();
        if (InterlockedDecrement(&g_job.pending) == 0) SetEvent(g_all_left);
    }
}

void start_pool() {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    int n = g_workers > 0 ? g_workers : static_cast<int>(si.dwNumberOfProcessors) - 2;
    if (n < 1) n = 1;
    if (n > 31) n = 31;
    g_all_left = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    const int priority = GetThreadPriority(GetCurrentThread());   // the zone thread's
    for (int i = 0; i < n; ++i) {
        g_wake[i] = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        g_threads[i] = CreateThread(nullptr, 256 * 1024, helper, g_wake[i], 0, nullptr);
        if (!g_threads[i]) {
            CloseHandle(g_wake[i]);
            break;
        }
        SetThreadPriority(g_threads[i], priority);
        g_pool_size = i + 1;
    }
    g_mod->info("worldgen_fast: %d helper thread(s) beside the zone thread (%lu logical processors)", g_pool_size,
                si.dwNumberOfProcessors);
}

void stop_pool() {
    if (!g_pool_size) return;
    g_quit = 1;
    for (int i = 0; i < g_pool_size; ++i) SetEvent(g_wake[i]);
    WaitForMultipleObjects(static_cast<DWORD>(g_pool_size), g_threads, TRUE, 5000);
    for (int i = 0; i < g_pool_size; ++i) {
        CloseHandle(g_threads[i]);
        CloseHandle(g_wake[i]);
    }
    CloseHandle(g_all_left);
    g_pool_size = 0;
}

// Fills g_heights for the zone whose corner is (base_x, base_y), on the pool and this (the zone) thread.
void fill(void* world, void* zone, int32_t base_x, int32_t base_y) {
    if (!g_pool_size) start_pool();
    g_job.world = world;
    g_job.zone = zone;
    g_job.base_x = base_x;
    g_job.base_y = base_y;
    uint16_t cw;
    __asm__ volatile("fnstcw %0" : "=m"(cw));
    g_job.fpu_cw = cw;
    g_job.mxcsr = _mm_getcsr();
    g_job.next_column = 0;
    g_job.pending = g_pool_size;
    MemoryBarrier();
    for (int i = 0; i < g_pool_size; ++i) SetEvent(g_wake[i]);
    fill_columns();
    WaitForSingleObject(g_all_left, INFINITE);
}

// ---- generateZone and terrainHeight ---------------------------------------------------------------------------------------
// The zone being generated (zone thread only).
struct Current {
    bool in = false;
    DWORD tid = 0;
    int32_t base_x = 0, base_y = 0;
    void* zone = nullptr;      // the zone that terrainHeight was given (the new one)
    bool filled = false;       // the table was filled for this zone
    bool serving = false;      // the next calls in the loop's order are answered from it
    bool reusing = false;      // the loop ran to its end: later calls at a corner are answered from it (option reuse)
    int next = 0;              // the loop's next corner: column next / 257, row next % 257
    uint32_t served = 0, reused = 0, differ = 0;
    double fill_ms = 0;
} g_cur;

// FNV-1a over 32-bit words: the columns' climate, base_z, ground_z and size; their blocks (with the light bytes); and the
// counts of the zone's objects and spawns, each on its own so that a difference says where it is.
struct ZoneHash {
    uint64_t columns = 0, blocks = 0;
    uint32_t objects = 0, spawns = 0;
    uint64_t all() const { return columns * 31 + blocks * 17 + objects * 7 + spawns; }
};
ZoneHash zone_hash(uintptr_t zone) {
    ZoneHash z;
    uint64_t hc = 1469598103934665603ull, hb = hc;
    auto mix = [](uint64_t& h, uint32_t v) { h = (h ^ v) * 1099511628211ull; };
    const uintptr_t fields = at<uintptr_t>(zone, kZoneFields);
    if (!fields) return z;
    for (int i = 0; i < 256 * 256; ++i) {
        const uintptr_t f = fields + static_cast<uintptr_t>(i) * kFieldSize;
        for (uint32_t off = 0x4; off < kFieldBlocks; off += 4) mix(hc, at<uint32_t>(f, off));   // humidity .. ground_z
        const int32_t n = at<int32_t>(f, kFieldCount);
        mix(hc, static_cast<uint32_t>(n));
        const uint32_t* b = at<const uint32_t*>(f, kFieldBlocks);
        if (b)
            for (int k = 0; k < n; ++k) mix(hb, b[k]);
    }
    z.columns = hc;
    z.blocks = hb;
    z.objects = static_cast<uint32_t>((at<uintptr_t>(zone, kZoneObjects + 4) - at<uintptr_t>(zone, kZoneObjects)) / 0x188);
    z.spawns = static_cast<uint32_t>((at<uintptr_t>(zone, kZoneSpawns + 4) - at<uintptr_t>(zone, kZoneSpawns)) / 4);
    return z;
}

void __attribute__((thiscall)) h_zone(void* w, int32_t x, int32_t y) {
    if (g_cur.in) {   // not seen nested; leave an inner one to the game
        n_zone(w, x, y);
        return;
    }
    g_cur = Current{};
    g_cur.in = true;
    g_cur.tid = GetCurrentThreadId();
    g_cur.base_x = x * 256;
    g_cur.base_y = y * 256;
    const double t0 = now_ms();
    n_zone(w, x, y);
    const double t1 = now_ms();
    g_cur.in = false;
    if (!g_cur.zone) return;   // the zone existed, or was out of range: nothing generated
    ++g_totals.zones;
    g_totals.zone_ms += t1 - t0;
    if (g_cur.filled) {
        ++g_totals.filled;
        g_totals.fill_ms += g_cur.fill_ms;
        g_totals.served += g_cur.served;
        g_totals.reused += g_cur.reused;
        g_totals.differ += g_cur.differ;
        if (g_cur.served != kCorners) ++g_totals.broken;
    }
    char hash[120] = "";
    if (g_hash) {
        const ZoneHash z = zone_hash(reinterpret_cast<uintptr_t>(g_cur.zone));
        std::snprintf(hash, sizeof hash, " hash %016llx (columns %016llx, blocks %016llx, objects %u, spawns %u)",
                      static_cast<unsigned long long>(z.all()), static_cast<unsigned long long>(z.columns),
                      static_cast<unsigned long long>(z.blocks), z.objects, z.spawns);
    }
    g_mod->info("worldgen_fast: zone %d %d%s: %.1f ms; heights %s, %u of %d from the table and %u later%s, filled in %.1f ms",
                static_cast<int>(x), static_cast<int>(y), hash, t1 - t0, g_cur.filled ? "on the pool" : "by the game", g_cur.served,
                kCorners, g_cur.reused, g_verify ? (g_cur.differ ? ", SOME DIFFER" : ", all equal to the game's") : "", g_cur.fill_ms);
    if (g_verify && g_cur.differ) g_mod->warn("worldgen_fast: zone %d %d: %u height(s) differ from the game's", static_cast<int>(x),
                                              static_cast<int>(y), g_cur.differ);
}

float __attribute__((thiscall)) h_height(void* w, int32_t x, int32_t y, void* zone) {
    if (!g_cur.in || !zone || GetCurrentThreadId() != g_cur.tid) return n_height(w, x, y, zone);
    if (!g_cur.zone) {
        // generateZone's first call with a zone: its heights loop, at the zone's corner (region_generate passes no zone)
        g_cur.zone = zone;
        if (g_enabled && x == g_cur.base_x && y == g_cur.base_y) {
            const double t0 = now_ms();
            fill(w, zone, x, y);
            g_cur.fill_ms = now_ms() - t0;
            g_cur.filled = g_cur.serving = true;
        }
    }
    auto answer = [&](float v) {
        if (!g_verify) return v;
        const float game = n_height(w, x, y, zone);
        if (std::memcmp(&game, &v, sizeof v) != 0) ++g_cur.differ;
        return game;
    };
    if (g_cur.serving) {
        const int c = g_cur.next / kSide, r = g_cur.next % kSide;
        if (zone == g_cur.zone && x == g_cur.base_x + c && y == g_cur.base_y + r) {
            ++g_cur.served;
            if (++g_cur.next == kCorners) {
                g_cur.serving = false;
                g_cur.reusing = g_reuse;
            }
            return answer(g_heights[r * kSide + c]);
        }
        g_cur.serving = false;   // out of the loop's order: the game answers from here on
    }
    if (g_cur.reusing && zone == g_cur.zone) {
        const uint32_t c = static_cast<uint32_t>(x - g_cur.base_x), r = static_cast<uint32_t>(y - g_cur.base_y);
        if (c < kSide && r < kSide) {
            ++g_cur.reused;
            return answer(g_heights[r * kSide + c]);
        }
    }
    return n_height(w, x, y, zone);
}

void KYUBU_CALL cmd_report(const char*, KyubuPrintFn print, void* ctx, void*) {
    char line[300];
    std::snprintf(line, sizeof line,
                  "worldgen_fast: %u zone(s), %.1f ms each; %u table(s) filled (%u dropped early), %.1f ms each; %llu height(s) "
                  "from the tables in the loop, %llu after it%s",
                  g_totals.zones, g_totals.zones ? g_totals.zone_ms / g_totals.zones : 0.0, g_totals.filled, g_totals.broken,
                  g_totals.filled ? g_totals.fill_ms / g_totals.filled : 0.0, static_cast<unsigned long long>(g_totals.served),
                  static_cast<unsigned long long>(g_totals.reused),
                  g_verify ? (g_totals.differ ? ", SOME DIFFER from the game's" : ", all equal to the game's") : "");
    g_mod->info("%s", line);
    if (print) print(ctx, line);
}

}  // namespace

struct WorldgenFast {
    explicit WorldgenFast(kyubu::Mod& m) : mod(m) {
        if (m.side() != KY_SIDE_CLIENT) return;
        g_mod = &m;
        QueryPerformanceFrequency(&g_qpf);
        g_enabled = m.config_bool("enabled", true);
        g_workers = static_cast<int>(m.config_int("workers", 0));
        g_reuse = m.config_bool("reuse", true);
        g_verify = m.config_bool("verify", false);
        g_hash = m.config_bool("hash", false);
        const KyubuApi* api = m.api();
        KyubuId id = 0;
        int ok = 0;
        if (api->hook_symbol(m.handle(), "cube::World::generateZone", reinterpret_cast<void*>(&h_zone), 0,
                             reinterpret_cast<void**>(&n_zone), &id) == KY_OK)
            ++ok;
        else
            m.warn("worldgen_fast: could not hook cube::World::generateZone");
        if (api->hook_symbol(m.handle(), "cube::World::terrainHeight", reinterpret_cast<void*>(&h_height), 0,
                             reinterpret_cast<void**>(&n_height), &id) == KY_OK)
            ++ok;
        else
            m.warn("worldgen_fast: could not hook cube::World::terrainHeight");
        api->register_command(m.handle(), "worldgen_fast:report", "worldgen_fast:report: zones generated and the heights tables",
                              cmd_report, nullptr);
        m.info("worldgen_fast: loaded, %d of 2 hooks; enabled %s, reuse %s, verify %s, hash %s", ok, g_enabled ? "yes" : "no",
               g_reuse ? "yes" : "no", g_verify ? "yes" : "no", g_hash ? "yes" : "no");
    }
    ~WorldgenFast() { stop_pool(); }
    kyubu::Mod& mod;
};

KYUBU_MOD("worldgen_fast", KY_SIDE_CLIENT, WorldgenFast)
