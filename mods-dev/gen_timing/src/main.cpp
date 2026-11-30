// gen_timing: where one world load spends its time (probe gen-timing-0720).
//
// From each change_world call to the moment the zone thread runs out of zones to generate, it measures (rdtsc, calibrated
// against QueryPerformanceCounter at the report):
//   - each cube::World::generateZone, split into three spans: entry to the last cube::World::terrainHeight call before the first
//     dungeon, house or sprite (the terrain: column parameters, heights, block fill, paths, rivers), from there to
//     cube::World::zoneGeneratedSite (dungeons, camps, houses, trees, creatures, decoration), and the site to the return (saved
//     changes, sunlight, the object lists);
//   - the exclusive time and calls of the steps that are functions: Zone::Zone, terrainHeight, generateDungeon, generateHouse,
//     placeSprite, refreshZonePopulation, Serializer::loadZone, computeLight;
//   - the zone and chunk threads' passes: their work between two Sleep calls, and how long each Sleep(20) and Sleep(5) really
//     lasted (the Windows timer tick);
//   - when the chunks within 3, 6 and 10 chunks of the camera hold the new world's meshes (3 frames running).
// Then it logs the report and "gen_timing: done". The hooks only time: nothing the game does changes.
//
//   gen_timing:report      the report so far
#include <windows.h>
#include <x86intrin.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "kyubu.hpp"

namespace {

kyubu::Mod* g_mod = nullptr;

template <typename T>
T at(uintptr_t base, uint32_t off) {
    return *reinterpret_cast<T*>(base + off);
}

// ---- the game (07-20; mapping/ and types/) --------------------------------------------------------------------------------
constexpr uint32_t kGcWorld = 0x2E4, kWorldSeed = 0x800164;
constexpr uint32_t kGcChunkOrigin = 0x2AC, kGcViewDistance = 0x2DC, kGcChunks = 0x2E0;
constexpr uint32_t kChunkSize = 0x268, kChunkNewMeshCount = 0x14, kChunkPosition = 0x18;
uintptr_t g_gc_global = 0;
uintptr_t controller() { return g_gc_global ? at<uintptr_t>(g_gc_global, 0) : 0; }

// ---- clock --------------------------------------------------------------------------------------------------------------
uint64_t g_tsc0 = 0;
LARGE_INTEGER g_qpc0, g_qpf;
double ticks_per_ms() {
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    const double ms = static_cast<double>(q.QuadPart - g_qpc0.QuadPart) * 1000.0 / static_cast<double>(g_qpf.QuadPart);
    return ms > 0 ? static_cast<double>(__rdtsc() - g_tsc0) / ms : 1.0;
}

// ---- the window --------------------------------------------------------------------------------------------------------
bool g_armed = false;          // between a change_world and the report
bool g_reported = false;
uint64_t g_t0 = 0;             // change_world
uint64_t g_t_seed = 0;         // the first frame with the new seed (setup done)
uint64_t g_t_first_zone = 0, g_t_last_zone = 0;
uint64_t g_t_ring[3] = {0, 0, 0};
const int kRings[3] = {3, 6, 10};
int g_ring_frames[3] = {0, 0, 0};
int32_t g_old_seed = 0;
int g_idle_passes = 0;         // zone-thread passes since the last generateZone

// ---- generateZone and its steps (zone thread) ---------------------------------------------------------------------------
enum Step { kZone, kZoneCtor, kHeight, kDungeon, kHouse, kSprite, kPopulation, kLoad, kLight, kStepCount };
const char* const kStepNames[kStepCount] = {"generateZone (own code)", "Zone::Zone", "terrainHeight", "generateDungeon",
                                            "generateHouse", "placeSprite", "refreshZonePopulation", "Serializer::loadZone",
                                            "computeLight"};
uint64_t g_excl[kStepCount], g_calls[kStepCount];
struct Frame {
    int step;
    uint64_t start, child;
};
Frame g_stack[32];
int g_depth = 0;
DWORD g_zone_tid = 0;
bool g_in_zone = false;
// spans of the current zone, then the sums
uint64_t g_z_start = 0, g_z_last_height = 0, g_z_terrain_end = 0, g_z_site = 0;
uint64_t g_span_terrain = 0, g_span_rest = 0, g_span_post = 0, g_zone_total = 0, g_zone_max = 0;
uint32_t g_zones = 0, g_zones_no_site = 0;
uint64_t g_height_outside = 0;   // terrainHeight calls on other threads or outside a zone

inline bool on_zone() { return g_in_zone && GetCurrentThreadId() == g_zone_tid; }
inline void enter(int step) {
    if (g_depth < 32) g_stack[g_depth] = {step, __rdtsc(), 0};
    ++g_depth;
}
inline void leave() {
    --g_depth;
    if (g_depth < 0 || g_depth >= 32) return;
    const Frame& f = g_stack[g_depth];
    const uint64_t incl = __rdtsc() - f.start;
    if (g_armed) {
        g_excl[f.step] += incl - f.child;
        ++g_calls[f.step];
    }
    if (g_depth > 0) g_stack[g_depth - 1].child += incl;
}
inline void end_terrain() {
    if (!g_z_terrain_end) g_z_terrain_end = g_z_last_height ? g_z_last_height : __rdtsc();
}

using GenZoneFn = void(__attribute__((thiscall)) *)(void*, int32_t, int32_t);
using HeightFn = float(__attribute__((thiscall)) *)(void*, int32_t, int32_t, void*);
using CtorFn = void*(__attribute__((thiscall)) *)(void*);
using DungeonFn = void(__attribute__((thiscall)) *)(void*, void*, void*, int32_t, int32_t, int32_t, int32_t);
using HouseFn = uint32_t(__attribute__((thiscall)) *)(void*, void*, void*);
using SpriteFn = void(__attribute__((thiscall)) *)(void*, void*, const void*, int32_t, int32_t, int32_t, void*, int32_t, const void*, void*);
using PopFn = void(__attribute__((thiscall)) *)(void*, void*);
using LoadFn = void(__attribute__((thiscall)) *)(void*, void*, void*);
using LightFn = void(__attribute__((thiscall)) *)(void*, int32_t, int32_t, int32_t, int32_t, int32_t, void*);
using ChangeWorldFn = void(__attribute__((thiscall)) *)(void*, int32_t, const void*);
using SleepFn = void(WINAPI*)(DWORD);

GenZoneFn n_zone;
HeightFn n_height;
CtorFn n_ctor;
DungeonFn n_dungeon;
HouseFn n_house;
SpriteFn n_sprite;
PopFn n_pop;
LoadFn n_load;
LightFn n_light;
ChangeWorldFn n_change;
SleepFn n_sleep;

void __attribute__((thiscall)) h_zone(void* w, int32_t x, int32_t y) {
    if (g_in_zone) {   // never seen nested; time it as the outer one
        n_zone(w, x, y);
        return;
    }
    g_zone_tid = GetCurrentThreadId();
    g_in_zone = true;
    g_depth = 0;
    g_z_start = __rdtsc();
    g_z_last_height = g_z_terrain_end = g_z_site = 0;
    enter(kZone);
    n_zone(w, x, y);
    leave();
    const uint64_t end = __rdtsc();
    g_in_zone = false;
    if (!g_armed) return;
    end_terrain();
    const uint64_t total = end - g_z_start;
    g_zone_total += total;
    if (total > g_zone_max) g_zone_max = total;
    g_span_terrain += g_z_terrain_end - g_z_start;
    if (g_z_site) {
        g_span_rest += g_z_site - g_z_terrain_end;
        g_span_post += end - g_z_site;
    } else {
        ++g_zones_no_site;
    }
    ++g_zones;
    if (!g_t_first_zone) g_t_first_zone = g_z_start;
    g_t_last_zone = end;
    g_idle_passes = 0;
}
float __attribute__((thiscall)) h_height(void* w, int32_t x, int32_t y, void* zone) {
    if (!on_zone()) {
        ++g_height_outside;
        return n_height(w, x, y, zone);
    }
    enter(kHeight);
    const float r = n_height(w, x, y, zone);
    leave();
    if (!g_z_terrain_end) g_z_last_height = __rdtsc();
    return r;
}
void* __attribute__((thiscall)) h_ctor(void* self) {
    if (!on_zone()) return n_ctor(self);
    enter(kZoneCtor);
    void* r = n_ctor(self);
    leave();
    return r;
}
void __attribute__((thiscall)) h_dungeon(void* w, void* z, void* r, int32_t x, int32_t y, int32_t v, int32_t l) {
    if (!on_zone()) return n_dungeon(w, z, r, x, y, v, l);
    end_terrain();
    enter(kDungeon);
    n_dungeon(w, z, r, x, y, v, l);
    leave();
}
uint32_t __attribute__((thiscall)) h_house(void* w, void* z, void* rec) {
    if (!on_zone()) return n_house(w, z, rec);
    end_terrain();
    enter(kHouse);
    const uint32_t r = n_house(w, z, rec);
    leave();
    return r;
}
void __attribute__((thiscall)) h_sprite(void* w, void* s, const void* p, int32_t rot, int32_t bt, int32_t st, void* z, int32_t f,
                                        const void* m, void* u) {
    if (!on_zone()) return n_sprite(w, s, p, rot, bt, st, z, f, m, u);
    end_terrain();
    enter(kSprite);
    n_sprite(w, s, p, rot, bt, st, z, f, m, u);
    leave();
}
void __attribute__((thiscall)) h_pop(void* w, void* z) {
    if (!on_zone()) return n_pop(w, z);
    end_terrain();
    enter(kPopulation);
    n_pop(w, z);
    leave();
}
void __attribute__((thiscall)) h_load(void* s, void* w, void* z) {
    if (!on_zone()) return n_load(s, w, z);
    enter(kLoad);
    n_load(s, w, z);
    leave();
}
void __attribute__((thiscall)) h_light(void* w, int32_t a, int32_t b, int32_t c, int32_t d, int32_t m, void* z) {
    if (!on_zone()) return n_light(w, a, b, c, d, m, z);
    enter(kLight);
    n_light(w, a, b, c, d, m, z);
    leave();
}
void KYUBU_CALL site_zone_generated(KyubuCpuContext*, void*) {
    if (!on_zone()) return;
    end_terrain();
    g_z_site = __rdtsc();
}

// ---- the threads' passes and sleeps ------------------------------------------------------------------------------------
struct Thread {
    DWORD tid = 0;
    uint64_t after_sleep = 0;      // when its last Sleep returned
    uint64_t work = 0, slept = 0, sleep_max = 0;
    uint32_t passes = 0, sleeps = 0;
};
Thread g_zone_thread, g_chunk_thread;
std::vector<uint32_t>* g_chunk_work_list = nullptr;   // every chunk pass's work, in rdtsc/1024 (never grown past its reserve)

void pass_site(Thread& t, KyubuCpuContext*) {
    t.tid = GetCurrentThreadId();
    if (!g_armed || !t.after_sleep) return;
    const uint64_t work = __rdtsc() - t.after_sleep;
    t.work += work;
    ++t.passes;
    if (&t == &g_chunk_thread && g_chunk_work_list && g_chunk_work_list->size() < g_chunk_work_list->capacity())
        g_chunk_work_list->push_back(static_cast<uint32_t>(work >> 10));
    if (&t == &g_zone_thread && g_t_first_zone) ++g_idle_passes;
}
void KYUBU_CALL site_zone_sleep(KyubuCpuContext* c, void*) { pass_site(g_zone_thread, c); }
void KYUBU_CALL site_chunk_sleep(KyubuCpuContext* c, void*) { pass_site(g_chunk_thread, c); }

void WINAPI h_sleep(DWORD ms) {
    const DWORD tid = GetCurrentThreadId();
    Thread* t = tid == g_zone_thread.tid ? &g_zone_thread : tid == g_chunk_thread.tid ? &g_chunk_thread : nullptr;
    if (!t) return n_sleep(ms);
    const uint64_t a = __rdtsc();
    n_sleep(ms);
    const uint64_t b = __rdtsc();
    if (g_armed) {
        t->slept += b - a;
        if (b - a > t->sleep_max) t->sleep_max = b - a;
        ++t->sleeps;
    }
    t->after_sleep = b;
}

// ---- the start of a load -----------------------------------------------------------------------------------------------
void __attribute__((thiscall)) h_change(void* gc, int32_t seed, const void* name) {
    const uintptr_t g = reinterpret_cast<uintptr_t>(gc);
    g_old_seed = at<int32_t>(g + kGcWorld, kWorldSeed);
    std::memset(g_excl, 0, sizeof g_excl);
    std::memset(g_calls, 0, sizeof g_calls);
    g_span_terrain = g_span_rest = g_span_post = g_zone_total = g_zone_max = 0;
    g_zones = g_zones_no_site = 0;
    g_height_outside = 0;
    for (Thread* t : {&g_zone_thread, &g_chunk_thread}) {
        t->work = t->slept = t->sleep_max = 0;
        t->passes = t->sleeps = 0;
    }
    if (g_chunk_work_list) g_chunk_work_list->clear();
    g_t_seed = g_t_first_zone = g_t_last_zone = 0;
    for (int i = 0; i < 3; ++i) g_t_ring[i] = 0, g_ring_frames[i] = 0;
    g_idle_passes = 0;
    g_reported = false;
    g_t0 = __rdtsc();
    g_armed = true;
    g_mod->info("gen_timing: change_world(seed %d), timing from here", static_cast<int>(seed));
    n_change(gc, seed, name);
}

bool ring_ready(uintptr_t gc, int r) {
    const int vd = at<int32_t>(gc, kGcViewDistance);
    const uintptr_t chunks = at<uintptr_t>(gc, kGcChunks);
    if (vd <= 2 || !chunks) return false;
    const int cx = at<int32_t>(gc, kGcChunkOrigin) + vd / 2, cy = at<int32_t>(gc, kGcChunkOrigin + 4) + vd / 2;
    if (r > vd / 2 - 1) r = vd / 2 - 1;
    for (int dx = -r; dx <= r; ++dx)
        for (int dy = -r; dy <= r; ++dy) {
            if (dx * dx + dy * dy > r * r) continue;
            const int x = cx + dx, y = cy + dy;
            if (x < 0 || y < 0) continue;
            const uintptr_t c = chunks + static_cast<uintptr_t>((y % vd) * vd + x % vd) * kChunkSize;
            if (at<int32_t>(c, kChunkPosition) != x || at<int32_t>(c, kChunkPosition + 4) != y) return false;
            if (at<uint32_t>(c, kChunkNewMeshCount) != 0) return false;
        }
    return true;
}

// ---- the report --------------------------------------------------------------------------------------------------------
void report(KyubuPrintFn print, void* ctx) {
    const double tpm = ticks_per_ms();
    auto ms = [&](uint64_t t) { return static_cast<double>(t) / tpm; };
    auto since = [&](uint64_t t) { return t ? ms(t - g_t0) : -1.0; };
    char line[400];
    auto out = [&](const char* s) {
        g_mod->info("%s", s);
        if (print) print(ctx, s);
    };
    std::snprintf(line, sizeof line, "gen_timing: timeline (ms after change_world): new seed in %.0f, first zone %.0f, last zone %.0f, "
                  "chunks ready within 3: %.0f, within 6: %.0f, within 10: %.0f (-1: not reached)",
                  since(g_t_seed), since(g_t_first_zone), since(g_t_last_zone), since(g_t_ring[0]), since(g_t_ring[1]), since(g_t_ring[2]));
    out(line);
    std::snprintf(line, sizeof line, "gen_timing: zones %u, generateZone %.1f ms in all, %.1f ms each, slowest %.1f ms; spans: terrain %.1f ms, "
                  "sites/plants/creatures %.1f ms, saved state + light + lists %.1f ms (%u zones without the site)",
                  g_zones, ms(g_zone_total), g_zones ? ms(g_zone_total) / g_zones : 0.0, ms(g_zone_max), ms(g_span_terrain),
                  ms(g_span_rest), ms(g_span_post), g_zones_no_site);
    out(line);
    for (int i = 0; i < kStepCount; ++i) {
        std::snprintf(line, sizeof line, "gen_timing: step %-24s %9.1f ms exclusive (%5.1f%%), %llu calls, %.2f us a call", kStepNames[i],
                      ms(g_excl[i]), g_zone_total ? 100.0 * static_cast<double>(g_excl[i]) / static_cast<double>(g_zone_total) : 0.0,
                      static_cast<unsigned long long>(g_calls[i]), g_calls[i] ? ms(g_excl[i]) * 1000.0 / static_cast<double>(g_calls[i]) : 0.0);
        out(line);
    }
    std::snprintf(line, sizeof line, "gen_timing: terrainHeight calls on other threads or outside a zone: %llu",
                  static_cast<unsigned long long>(g_height_outside));
    out(line);
    for (int k = 0; k < 2; ++k) {
        const Thread& t = k ? g_chunk_thread : g_zone_thread;
        std::snprintf(line, sizeof line, "gen_timing: %s thread: %u passes, work %.1f ms, %u sleeps of %d ms asked: %.1f ms slept, %.2f ms each, longest %.2f ms",
                      k ? "chunk" : "zone", t.passes, ms(t.work), t.sleeps, k ? 5 : 20, ms(t.slept),
                      t.sleeps ? ms(t.slept) / t.sleeps : 0.0, ms(t.sleep_max));
        out(line);
    }
    if (g_chunk_work_list && !g_chunk_work_list->empty()) {
        uint32_t b[5] = {0, 0, 0, 0, 0};
        double big = 0;
        for (uint32_t w : *g_chunk_work_list) {
            const double m = ms(static_cast<uint64_t>(w) << 10);
            b[m < 0.05 ? 0 : m < 0.5 ? 1 : m < 2 ? 2 : m < 10 ? 3 : 4]++;
            if (m >= 0.5) big += m;
        }
        std::snprintf(line, sizeof line, "gen_timing: chunk passes by work: <0.05 ms %u, 0.05-0.5 %u, 0.5-2 %u, 2-10 %u, >10 %u; passes of 0.5 ms+ take %.1f ms",
                      b[0], b[1], b[2], b[3], b[4], big);
        out(line);
    }
    std::snprintf(line, sizeof line, "gen_timing: clock %.0f ticks a ms", tpm);
    out(line);
}

void KYUBU_CALL cmd_report(const char*, KyubuPrintFn print, void* ctx, void*) { report(print, ctx); }

void frame() {
    if (!g_armed || g_reported) return;
    const uintptr_t gc = controller();
    if (!gc) return;
    const uint64_t now = __rdtsc();
    const int32_t seed = at<int32_t>(gc + kGcWorld, kWorldSeed);
    if (!g_t_seed && seed != g_old_seed) g_t_seed = now;
    if (!g_t_seed) return;
    for (int i = 0; i < 3; ++i) {
        if (g_t_ring[i]) continue;
        g_ring_frames[i] = ring_ready(gc, kRings[i]) ? g_ring_frames[i] + 1 : 0;
        if (g_ring_frames[i] >= 3) g_t_ring[i] = now;
    }
    // done: the zone thread has passed 100 times with nothing to generate, and the near chunks are in
    if (g_t_first_zone && g_idle_passes >= 100 && g_t_ring[1]) {
        g_reported = true;
        report(nullptr, nullptr);
        g_armed = false;
        g_mod->info("gen_timing: done");
    }
}

}  // namespace

struct GenTiming {
    explicit GenTiming(kyubu::Mod& m) : mod(m) {
        if (m.side() != KY_SIDE_CLIENT) return;
        g_mod = &m;
        QueryPerformanceFrequency(&g_qpf);
        QueryPerformanceCounter(&g_qpc0);
        g_tsc0 = __rdtsc();
        g_chunk_work_list = new std::vector<uint32_t>();
        g_chunk_work_list->reserve(1 << 16);
        const KyubuApi* api = m.api();
        g_gc_global = m.symbol("cube::game_controller");
        KyubuId id = 0;
        int ok = 0, want = 0;
        auto hook = [&](const char* name, void* h, void* next) {
            ++want;
            if (api->hook_symbol(m.handle(), name, h, 0, static_cast<void**>(next), &id) == KY_OK) ++ok;
            else m.warn("gen_timing: could not hook %s", name);
        };
        hook("cube::World::generateZone", reinterpret_cast<void*>(&h_zone), &n_zone);
        hook("cube::World::terrainHeight", reinterpret_cast<void*>(&h_height), &n_height);
        hook("cube::Zone::Zone", reinterpret_cast<void*>(&h_ctor), &n_ctor);
        hook("cube::World::generateDungeon", reinterpret_cast<void*>(&h_dungeon), &n_dungeon);
        hook("cube::World::generateHouse", reinterpret_cast<void*>(&h_house), &n_house);
        hook("cube::World::placeSprite", reinterpret_cast<void*>(&h_sprite), &n_sprite);
        hook("cube::World::refreshZonePopulation", reinterpret_cast<void*>(&h_pop), &n_pop);
        hook("cube::Serializer::loadZone", reinterpret_cast<void*>(&h_load), &n_load);
        hook("cube::World::computeLight", reinterpret_cast<void*>(&h_light), &n_light);
        hook("change_world", reinterpret_cast<void*>(&h_change), &n_change);
        auto mid = [&](const char* name, KyubuMidHookFn fn) {
            ++want;
            const uintptr_t a = m.symbol(name);
            if (a && api->hook_mid(m.handle(), a, fn, nullptr, &id) == KY_OK) ++ok;
            else m.warn("gen_timing: could not hook the site %s", name);
        };
        mid("cube::World::zoneGeneratedSite", &site_zone_generated);
        mid("cube::GameController::zoneThreadSleepSite", &site_zone_sleep);
        mid("cube::GameController::chunkThreadSleepSite", &site_chunk_sleep);
        ++want;
        if (api->hook_import(m.handle(), "kernel32.dll", "Sleep", reinterpret_cast<void*>(&h_sleep), 0,
                             reinterpret_cast<void**>(&n_sleep), &id) == KY_OK) ++ok;
        else m.warn("gen_timing: could not hook Sleep");
        m.on("frame.begin", [](KyubuEvent&) { frame(); });
        api->register_command(m.handle(), "gen_timing:report", "gen_timing:report: print where the last world load spent its time", cmd_report, nullptr);
        m.info("gen_timing: loaded, %d of %d hooks", ok, want);
    }
    kyubu::Mod& mod;
};

KYUBU_MOD("gen_timing", KY_SIDE_CLIENT, GenTiming)
