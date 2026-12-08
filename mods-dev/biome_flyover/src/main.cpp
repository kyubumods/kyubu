// Biome flyover (trailer prototype): F7 flies the camera forward over each biome in turn: 16 seconds in all, the first
// shot a little longer, hard cuts between them (the screen is black while the next one loads: trim that in the edit).
//
// A biome is a region of 16,384 blocks, so one unbroken flight through all of them would take most of an hour: each gets
// its own shot. For each, the player is carried to the shot (flying, untouchable, always behind the camera) so the game
// loads and draws that part of the world; the screen stays black until the chunk grid is meshed; then the ground along
// the path is read and the camera flies a smooth line over it. At the end the player is put back.
//
// Every region has a city at its climate column, so a shot never aims there: once the region is loaded, its area records
// are read and a natural square with nothing built near it is picked (shot.hpp).
//
// The camera is written at cameraViewMatrixSite and the player's own angles put back at cameraRotationBlendSite, as
// Freecam does; the HUD is hidden at hudVisibleSite.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d9.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

#include <cubeworld/types.h>

#include "kyubu.hpp"
#include "shot.hpp"

namespace {

kyubu::Mod* g_mod = nullptr;
uintptr_t g_controller_global = 0;
using RecordFn = void*(__thiscall*)(void* world, int32_t region_x, int32_t region_y);
RecordFn g_record = nullptr;

constexpr double kUnits = 65536.0;
constexpr double kRadians = 3.14159265358979323846 / 180.0;
constexpr int kRegionBlocks = 16384;
constexpr int kSearch = 16;              // regions each way from the player a biome is looked for in
constexpr double kPlayerBehind = 8.0;    // blocks behind the camera: never in the picture
constexpr double kPadding = 100.0;       // blocks of ground read before and after the path
constexpr int kRing = 12;                // chunks round the grid's middle that must be meshed before a shot starts
constexpr double kStill = 3.0;           // seconds the meshed count must have stopped growing
constexpr double kStalled = 25.0;       // seconds without a new chunk after which a ring that is not full is accepted
constexpr double kGiveUp = 150.0;        // seconds of loading before a shot starts anyway
constexpr double kLoadingHeight = 400.0;

// the held-input bytes in the controller
constexpr size_t kLeftButton = 0x4, kMiddleButton = 0xA, kW = 0xB, kShift2 = 0x15, kQ = 0x17;

uint8_t* controller() { return g_controller_global ? *reinterpret_cast<uint8_t**>(g_controller_global) : nullptr; }
template <typename T> T* field(uint8_t* base, size_t offset) { return reinterpret_cast<T*>(base + offset); }

constexpr double kSettle = 0.7;        // seconds the shot already flies, black, before it is shown
constexpr size_t kRecords = 0x14018, kRecordSize = 0x68;   // cube::Region.records (mapping/types/world.toml)

struct Settings {
    double speed = 30.0;     // blocks a second
    double total = 16.0;     // seconds of the whole show
    double first = 3.0;      // of which the first biome's shot; the others share the rest
    double height = 35.0;    // blocks over the ground
    double down = 12.0;      // degrees the camera looks below level
    double heading = 0.0;    // compass degrees: 0 north, 90 east
    double hour = 10.0;      // time of day, below 0 leaves the world's
    double fade = 0.0;       // seconds in and out; 0 cuts
};
Settings g_set;

struct Found {
    double x, y, distance;
};

struct Shot {
    std::string name;
    double x = 0, y = 0;     // where the camera starts
    double heading = 0;
    double seconds = 0;
    int biome = -1;          // -1: from where the player stands
    int n = 0;               // which of the region's good squares, from 0
    std::vector<Found> regions;   // the biome's, nearest first
    size_t region = 0;       // the one being tried
};

enum class Phase { Idle, FadeOut, Scouting, Loading, Flying, Returning, FadeIn };
Phase g_phase = Phase::Idle;
std::vector<Shot> g_shots;
size_t g_shot = 0;
double g_time = 0.0;             // seconds in the phase
double g_still = 0.0;
int g_meshed = 0;
std::vector<double> g_heights;
double g_black = 0.0;
double g_cam[3] = {};            // the camera now
double g_dir[2] = {0, 1};
double g_yaw = 180.0;            // the game's camera yaw for g_dir
float g_own[3] = {}, g_before[3] = {};
bool g_overridden = false, g_restore_before = false;
int64_t g_home[3] = {};
int32_t g_home_time = -1;
bool g_text_hidden = false;
std::string g_request;           // a go command waiting for the next frame
int g_request_n = 1;
LARGE_INTEGER g_last = {}, g_rate = {};

bool active() { return g_phase != Phase::Idle && g_phase != Phase::FadeIn; }

// the time since the last frame, from the counter itself: the picture's smoothness is this number's
double tick() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const double s = g_last.QuadPart ? static_cast<double>(now.QuadPart - g_last.QuadPart) / static_cast<double>(g_rate.QuadPart) : 0.0;
    g_last = now;
    return std::min(s, 0.05);   // a hitch holds the camera rather than jumping it
}

// ---- the biomes ---------------------------------------------------------------------------------------------------------
std::vector<Found> find_biomes(uint8_t* gc, int biome, double px, double py) {
    uint8_t* world = gc + offsetof(cube_GameController, world);
    auto* lock = reinterpret_cast<CRITICAL_SECTION*>(world + offsetof(cube_World, lock));
    const int rx = static_cast<int>(px) / kRegionBlocks, ry = static_cast<int>(py) / kRegionBlocks;
    std::vector<Found> out;
    for (int x = std::max(rx - kSearch, 1); x <= std::min(rx + kSearch, 1022); ++x)
        for (int y = std::max(ry - kSearch, 1); y <= std::min(ry + kSearch, 1022); ++y) {
            EnterCriticalSection(lock);
            const uint8_t* r = static_cast<const uint8_t*>(g_record(world, x, y));
            LeaveCriticalSection(lock);
            if (!r) continue;
            int32_t column[2], height;
            float humidity, temperature;
            std::memcpy(column, r, sizeof column);
            std::memcpy(&humidity, r + 0xC, 4);
            std::memcpy(&temperature, r + 0x10, 4);
            std::memcpy(&height, r + 0x18, 4);
            if (flyover::classify(r[8] != 0, humidity, temperature, height) != biome) continue;
            out.push_back({double(column[0]), double(column[1]), std::hypot(column[0] - px, column[1] - py)});
        }
    std::sort(out.begin(), out.end(), [](const Found& a, const Found& b) { return a.distance < b.distance; });
    return out;
}

// the area records of the region that holds a column; false until the game has made the region
bool read_squares(uint8_t* gc, double x, double y, std::vector<flyover::Square>& out) {
    uint8_t* world = gc + offsetof(cube_GameController, world);
    auto* lock = reinterpret_cast<CRITICAL_SECTION*>(world + offsetof(cube_World, lock));
    const int rx = static_cast<int>(x) / kRegionBlocks, ry = static_cast<int>(y) / kRegionBlocks;
    out.clear();
    EnterCriticalSection(lock);
    const uint8_t* region = reinterpret_cast<uint8_t**>(world + offsetof(cube_World, regions))[rx * 1024 + ry];
    for (int i = 0; region && i < 64; ++i) {
        const uint8_t* r = region + kRecords + i * kRecordSize;
        int64_t centre[2];
        float radius;
        int32_t kind;
        std::memcpy(centre, r, sizeof centre);
        std::memcpy(&radius, r + 0x10, 4);
        std::memcpy(&kind, r + 0x18, 4);
        out.push_back({kind, centre[0] / kUnits, centre[1] / kUnits, radius});
    }
    LeaveCriticalSection(lock);
    return !out.empty();
}

// ---- the world ----------------------------------------------------------------------------------------------------------
// the top of the ground or water in a column; false when its zone is not loaded
bool ground(int x, int y, double& top) {
    KyubuBlock b = {};
    for (int z = 600; z > 0; z -= 2) {
        if (g_mod->world_block(x, y, z, &b) != KY_OK) return false;
        if ((b.type & KY_BLOCK_KIND_MASK) != KY_BLOCK_AIR) {
            top = z + 1;
            return true;
        }
    }
    top = 0;
    return true;
}

// the highest ground across the picture at each sample along the path
std::vector<double> read_ground(const Shot& s) {
    const double length = g_set.speed * s.seconds + 2 * kPadding;
    std::vector<double> out;
    int unread = 0;
    double last = 0;
    for (double d = -kPadding; d <= length - kPadding; d += flyover::kStep) {
        double high = -1;
        for (int side = -2; side <= 2; ++side) {
            const double x = s.x + g_dir[0] * d + g_dir[1] * side * 20.0, y = s.y + g_dir[1] * d - g_dir[0] * side * 20.0;
            double top;
            if (ground(static_cast<int>(x), static_cast<int>(y), top)) high = std::max(high, top);
        }
        if (high < 0) ++unread, high = last;
        last = high;
        out.push_back(high);
    }
    if (unread) g_mod->warn("biome_flyover: %d of %d ground samples were not loaded", unread, static_cast<int>(out.size()));
    return out;
}

// chunks of the grid that hold a mesh; `ring_full` when every one within `ring` of the middle does
int meshed_chunks(uint8_t* gc, int ring, bool& ring_full) {
    const int side = *field<int32_t>(gc, offsetof(cube_GameController, view_distance));
    const uint8_t* chunks = *field<uint8_t*>(gc, offsetof(cube_GameController, chunks));
    const int32_t* origin = field<int32_t>(gc, offsetof(cube_GameController, chunk_origin));
    ring_full = false;
    if (!chunks || side <= 0 || side > 512) return 0;
    int count = 0, missing = 0;
    for (int i = 0; i < side; ++i)
        for (int j = 0; j < side; ++j) {
            const int x = origin[0] + i, y = origin[1] + j;
            if (x < 0 || y < 0) continue;
            const uint8_t* c = chunks + static_cast<size_t>((y % side) * side + x % side) * 0x268;
            int32_t at[2];
            uint32_t shown, fresh;
            std::memcpy(at, c + 0x18, sizeof at);
            std::memcpy(&shown, c + 0xC, 4);
            std::memcpy(&fresh, c + 0x14, 4);
            const bool has = at[0] == x && at[1] == y && (shown || fresh);
            count += has;
            const int dx = i - side / 2, dy = j - side / 2;
            if (!has && dx * dx + dy * dy <= ring * ring) ++missing;
        }
    ring_full = missing == 0;
    return count;
}

void carry(KyubuCreature me, double x, double y, double z) {
    const int64_t pos[3] = {static_cast<int64_t>(x * kUnits), static_cast<int64_t>(y * kUnits), static_cast<int64_t>(z * kUnits)};
    g_mod->creature_teleport(me, pos);
}
void carry_behind(KyubuCreature me) { carry(me, g_cam[0] - g_dir[0] * kPlayerBehind, g_cam[1] - g_dir[1] * kPlayerBehind, g_cam[2]); }

// ---- the show -----------------------------------------------------------------------------------------------------------
void enter(Phase p) {
    g_phase = p;
    g_time = 0.0;
    g_still = 0.0;
    g_meshed = 0;
}

void aim(const Shot& s) {
    g_dir[0] = std::sin(s.heading * kRadians);
    g_dir[1] = std::cos(s.heading * kRadians);
    g_yaw = 180.0 - s.heading;
}

void load_shot() {
    const Shot& s = g_shots[g_shot];
    aim(s);
    g_black = 1.0;
    const bool scout = s.biome >= 0;   // first to the region's column, where its records can be read once it exists
    g_cam[0] = scout ? s.regions[s.region].x : s.x;
    g_cam[1] = scout ? s.regions[s.region].y : s.y;
    g_cam[2] = kLoadingHeight;
    enter(scout ? Phase::Scouting : Phase::Loading);
    g_mod->info("biome_flyover: loading %s at %.0f %.0f", s.name.c_str(), g_cam[0], g_cam[1]);
}

void leave() {
    g_shots.clear();
    g_black = 1.0;
    g_restore_before = true;   // the player looks where they looked before
    enter(Phase::Returning);
}

void reset() {   // the world is gone, and the player with it
    g_phase = Phase::Idle;
    g_shots.clear();
    g_request.clear();
    g_black = 0.0;
    g_overridden = g_restore_before = g_text_hidden = false;
}

// ---- the hooks' places --------------------------------------------------------------------------------------------------
void KYUBU_CALL view_site(KyubuCpuContext* ctx, void*);
void KYUBU_CALL restore_site(KyubuCpuContext* ctx, void*);
void KYUBU_CALL hud_site(KyubuCpuContext* ctx, void*);
struct Site {
    const char* name;
    KyubuMidHookFn fn;
    uint8_t bytes[6];
};
const Site kSites[] = {
    {"cube::GameController::cameraViewMatrixSite", view_site, {0x8D, 0x8F, 0x2C, 0x02, 0x00, 0x00}},
    {"cube::GameController::cameraRotationBlendSite", restore_site, {0x8D, 0x87, 0xB0, 0x01, 0x00, 0x00}},
    {"cube::GameController::hudVisibleSite", hud_site, {0x89, 0x14, 0x88, 0x8B, 0x87, 0xA0}},
};

// Hooked at the first flyover, not at load: Freecam checks these places' own bytes when it loads, and this mod loads first.
// Callbacks run in the order they were installed, so this camera also wins over Freecam's.
bool hook() {
    static int state = 0;   // 0 not tried, 1 hooked, -1 failed
    if (state) return state > 0;
    state = -1;
    for (const Site& s : kSites) {
        KyubuId id = 0;
        const KyubuResult r = g_mod->api()->hook_mid(g_mod->handle(), g_mod->symbol(s.name), s.fn, nullptr, &id);
        if (r != KY_OK) {
            g_mod->warn("biome_flyover: %s could not be hooked (result %d)", s.name, static_cast<int>(r));
            return false;
        }
    }
    state = 1;
    return true;
}

void begin(uint8_t* gc, KyubuCreature me, const KyubuCreatureInfo& info) {
    const std::string what = g_request;
    const int n = g_request_n;
    g_request.clear();
    if (!hook()) return;
    const double px = info.pos[0] / kUnits, py = info.pos[1] / kUnits;
    std::vector<Shot> shots;
    if (what == "here") {   // from where the player stands, the way the camera looks
        const double yaw = field<float>(gc, offsetof(cube_GameController, camera_rotation))[2];
        Shot s;
        s.name = "here", s.x = px, s.y = py, s.heading = 180.0 - yaw, s.seconds = g_set.first;
        shots.push_back(s);
    } else {
        for (int b = 0; b < flyover::kBiomes; ++b) {
            if (what != "all" && what != flyover::biome_name(b)) continue;
            const std::vector<Found> found = find_biomes(gc, b, px, py);
            if (found.empty()) {
                g_mod->warn("biome_flyover: no %s within %d regions", flyover::biome_name(b), kSearch);
                continue;
            }
            Shot s;
            s.name = flyover::biome_name(b), s.biome = b, s.n = n - 1, s.heading = g_set.heading, s.regions = found;
            s.seconds = b == flyover::Greenlands ? g_set.first : (g_set.total - g_set.first) / (flyover::kBiomes - 1);
            shots.push_back(s);
        }
    }
    if (shots.empty()) return;
    // not KY_CREATURE_UNSEEN: only the server side may set it, and one refused bit refuses the whole call
    const KyubuResult flags = g_mod->creature_set_flags(me, KY_CREATURE_FLYING | KY_CREATURE_INVULNERABLE | KY_CREATURE_DISARMED);
    if (flags != KY_OK) return g_mod->warn("biome_flyover: the player cannot be made to fly (result %d)", static_cast<int>(flags));
    g_shots = shots;
    g_shot = 0;
    std::memcpy(g_home, info.pos, sizeof g_home);
    std::memcpy(g_before, field<float>(gc, offsetof(cube_GameController, camera_rotation)), sizeof g_before);
    if (g_mod->world_time_get(g_home_time) != KY_OK) g_home_time = -1;
    enter(Phase::FadeOut);
}

void step(uint8_t* gc, KyubuCreature me, double seconds) {
    g_time += seconds;
    switch (g_phase) {
    case Phase::Idle:
        return;
    case Phase::FadeOut:
        g_black = std::min(g_time / 0.5, 1.0);
        if (g_time >= 0.5) load_shot();
        return;
    case Phase::Scouting: {
        carry_behind(me);
        Shot& s = g_shots[g_shot];
        std::vector<flyover::Square> squares;
        const Found region = s.regions[s.region];
        const bool made = read_squares(gc, region.x, region.y, squares);
        if (!made && g_time < kGiveUp) return;
        const int at = made ? flyover::pick(s.biome, squares, region.x, region.y, s.n) : -1;
        if (at < 0) {   // all of it built over, or it never loaded: the next region of this biome, then the next biome
            if (made && s.region + 1 < std::min<size_t>(s.regions.size(), 4)) {
                ++s.region;
                load_shot();
                return;
            }
            g_mod->warn("biome_flyover: no natural spot for %s, skipped", s.name.c_str());
            if (++g_shot < g_shots.size()) load_shot();
            else leave();
            return;
        }
        const flyover::Square& q = squares[at];
        const double back = flyover::lead(q.kind) + g_set.speed * s.seconds;
        s.x = q.x - g_dir[0] * back;
        s.y = q.y - g_dir[1] * back;
        g_cam[0] = s.x, g_cam[1] = s.y;
        enter(Phase::Loading);
        carry_behind(me);
        g_mod->info("biome_flyover: %s aims at a %s at %.0f %.0f", s.name.c_str(), flyover::kind_name(q.kind), q.x, q.y);
        return;
    }
    case Phase::Loading: {
        carry_behind(me);
        bool ring_full;
        const int count = meshed_chunks(gc, kRing, ring_full);
        g_still = count > g_meshed ? 0.0 : g_still + seconds;
        g_meshed = count;
        // the console draws over the picture: the shot waits for it to close
        // The game's chunk budget can be spent before the ring is full: then nothing more comes, and the shot starts.
        const bool ready = (ring_full && g_still >= kStill) || (count > 0 && g_still >= kStalled) || g_time >= kGiveUp;
        if (!ready || g_mod->api()->ui_want_input()) return;
        if (!ring_full) g_mod->warn("biome_flyover: the land did not finish loading, flying anyway");
        g_heights = flyover::heights(read_ground(g_shots[g_shot]), g_set.height);
        if (g_set.hour >= 0) g_mod->world_time_set(static_cast<int32_t>(g_set.hour * 3600000.0));
        enter(Phase::Flying);
        g_time = -kSettle;
        g_cam[2] = flyover::height_at(g_heights, (kPadding - g_set.speed * kSettle) / flyover::kStep);
        carry_behind(me);
        g_mod->info("biome_flyover: flying %s (%d chunks)", g_shots[g_shot].name.c_str(), count);
        return;
    }
    case Phase::Flying: {
        const Shot& s = g_shots[g_shot];
        const double along = g_set.speed * std::min(g_time, s.seconds);
        g_cam[0] = s.x + g_dir[0] * along;
        g_cam[1] = s.y + g_dir[1] * along;
        g_cam[2] = flyover::height_at(g_heights, (along + kPadding) / flyover::kStep);
        g_black = g_time < 0 ? 1.0 : flyover::blackness(g_time, s.seconds, g_set.fade);
        carry_behind(me);
        if (g_time < s.seconds) return;
        if (++g_shot < g_shots.size()) load_shot();
        else leave();
        return;
    }
    case Phase::Returning: {
        g_mod->creature_teleport(me, g_home);   // held there, flying, until the ground is back under them
        bool ring_full;
        meshed_chunks(gc, 5, ring_full);
        KyubuBlock b;
        const bool loaded = g_mod->world_block(static_cast<int32_t>(g_home[0] / 65536), static_cast<int32_t>(g_home[1] / 65536),
                                               static_cast<int32_t>(g_home[2] / 65536), &b) == KY_OK;
        if (g_time < 0.5 || ((!loaded || !ring_full) && g_time < kGiveUp)) return;
        g_mod->creature_set_flags(me, 0);
        if (g_home_time >= 0) g_mod->world_time_set(g_home_time);
        enter(Phase::FadeIn);
        g_mod->info("biome_flyover: done");
        return;
    }
    case Phase::FadeIn:
        g_black = std::max(1.0 - g_time / 1.0, 0.0);
        if (g_time >= 1.0) g_phase = Phase::Idle;
        return;
    }
}

void text_fx(bool hide) {   // the floating texts are not under the HUD root
    if (!hide && !g_text_hidden) return;
    KyubuUiNode n = {};
    n.size = sizeof n;
    if (g_mod->ui_node_game("text_fx", &n) != KY_OK) return;
    g_mod->ui_node_set_visible(n.node, !hide);
    g_text_hidden = hide;
}

void frame(KyubuEvent&) {
    const double seconds = tick();
    uint8_t* gc = controller();
    KyubuCreature me = 0;
    if (!gc || g_mod->creature_player(me) != KY_OK || !me) {
        if (g_phase != Phase::Idle || !g_request.empty()) reset();
        return;
    }
    if (!g_request.empty() && g_phase == Phase::Idle) {
        KyubuCreatureInfo info = {};
        info.size = sizeof info;
        if (g_mod->creature_get(me, info) == KY_OK) begin(gc, me, info);
    }
    if (g_phase != Phase::Idle) {   // the player does nothing meanwhile
        std::memset(gc + kLeftButton, 0, kMiddleButton - kLeftButton + 1);
        std::memset(gc + kW, 0, kShift2 - kW + 1);
        gc[kQ] = 0;
    }
    step(gc, me, seconds);
    text_fx(active());
}

// ---- the hooks ----------------------------------------------------------------------------------------------------------
// after the game placed its camera, before it builds the view (EDI the controller)
void KYUBU_CALL view_site(KyubuCpuContext* ctx, void*) {
    if (g_phase != Phase::Scouting && g_phase != Phase::Loading && g_phase != Phase::Flying) return;
    uint8_t* gc = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(ctx->edi));
    float* rotation = field<float>(gc, offsetof(cube_GameController, camera_rotation));
    std::memcpy(g_own, rotation, sizeof g_own);
    g_overridden = true;
    rotation[0] = static_cast<float>(90.0 + g_set.down);
    rotation[1] = 0.0f;
    rotation[2] = static_cast<float>(g_yaw);
    // a cast, not llround: under Direct3D 9's single precision llround snaps a place to a whole block
    const int64_t pos[3] = {static_cast<int64_t>(g_cam[0] * kUnits), static_cast<int64_t>(g_cam[1] * kUnits),
                            static_cast<int64_t>(g_cam[2] * kUnits)};
    std::memcpy(gc + offsetof(cube_GameController, camera_position), pos, sizeof pos);
    *field<float>(gc, offsetof(cube_GameController, camera_distance_actual)) = static_cast<float>(kPlayerBehind);
}

// before the game blends the angles, ahead of the movement that reads them (EDI the controller)
void KYUBU_CALL restore_site(KyubuCpuContext* ctx, void*) {
    if (!g_overridden && !g_restore_before) return;
    uint8_t* gc = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(ctx->edi));
    float* rotation = field<float>(gc, offsetof(cube_GameController, camera_rotation));
    if (g_overridden) std::memcpy(rotation, g_own, sizeof g_own);
    if (g_restore_before) {
        std::memcpy(rotation, g_before, sizeof g_before);
        std::memcpy(field<float>(gc, offsetof(cube_GameController, camera_rotation_target)), g_before, sizeof g_before);
    }
    g_overridden = g_restore_before = false;
}

// render() is about to store the HUD root's visibility (EDX)
void KYUBU_CALL hud_site(KyubuCpuContext* ctx, void*) {
    if (active()) ctx->edx = 0;
}

// the fade: one black rectangle over the finished frame
void overlay(KyubuEvent& ev) {
    const KyubuRenderData* r = kyubu::Mod::data<KyubuRenderData>(ev);
    if (!r || !r->device || g_phase == Phase::Idle || g_black <= 0.0) return;
    auto* d = static_cast<IDirect3DDevice9*>(r->device);
    IDirect3DStateBlock9* saved = nullptr;
    if (FAILED(d->CreateStateBlock(D3DSBT_ALL, &saved)) || !saved) return;
    d->SetVertexShader(nullptr);
    d->SetPixelShader(nullptr);
    d->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    d->SetTexture(0, nullptr);
    d->SetRenderState(D3DRS_ZENABLE, FALSE);
    d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    d->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    d->SetRenderState(D3DRS_FOGENABLE, FALSE);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    D3DVIEWPORT9 whole = {0, 0, r->width, r->height, 0.0f, 1.0f};
    d->SetViewport(&whole);
    const DWORD colour = static_cast<DWORD>(g_black * 255.0) << 24;
    const float w = static_cast<float>(r->width), h = static_cast<float>(r->height);
    const struct { float x, y, z, rhw; DWORD c; } v[4] = {
        {-0.5f, -0.5f, 0, 1, colour}, {w, -0.5f, 0, 1, colour}, {-0.5f, h, 0, 1, colour}, {w, h, 0, 1, colour}};
    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof v[0]);
    saved->Apply();
    saved->Release();
}

// ---- input and commands -------------------------------------------------------------------------------------------------
void stop() {
    g_request.clear();
    if (g_phase == Phase::FadeOut || g_phase == Phase::Scouting || g_phase == Phase::Loading || g_phase == Phase::Flying) leave();
}

void on_key(KyubuEvent& ev) {
    const KyubuKeyData* d = kyubu::Mod::data<KyubuKeyData>(ev);
    if (!d || !d->down) return;
    if (d->vk == VK_F7) {
        g_mod->cancel(ev);
        if (d->repeat) return;
        if (g_phase == Phase::Idle) g_request = "all", g_request_n = 1;
        else stop();
    } else if (d->vk == VK_ESCAPE && active()) {
        g_mod->cancel(ev);
        stop();
    }
}

void KYUBU_CALL go_command(const char* args, KyubuPrintFn print, void* ctx, void*) {
    std::istringstream in(args ? args : "");
    std::string what = "all";
    int n = 1;
    in >> what >> n;
    bool known = what == "all" || what == "here";
    for (int b = 0; b < flyover::kBiomes; ++b) known = known || what == flyover::biome_name(b);
    if (!known) return print(ctx, "biome_flyover:go all | here | greenlands | ocean | jungle | desert | lava | snow  [which spot, 1 = best]");
    if (g_phase != Phase::Idle) return print(ctx, "a flyover is running: biome_flyover:stop first");
    g_request = what;
    g_request_n = std::max(n, 1);
    print(ctx, "close the console: the screen stays black while the land loads (up to a minute), then the camera flies");
}

void KYUBU_CALL stop_command(const char*, KyubuPrintFn print, void* ctx, void*) {
    stop();
    print(ctx, "stopped: you are taken back to where you started");
}

void KYUBU_CALL set_command(const char* args, KyubuPrintFn print, void* ctx, void*) {
    struct Key {
        const char* name;
        double* value;
        double low, high;
    };
    const Key keys[] = {{"speed", &g_set.speed, 1, 60},     {"total", &g_set.total, 6, 600},    {"first", &g_set.first, 1, 60},
                        {"height", &g_set.height, 5, 200},
                        {"down", &g_set.down, -30, 60},     {"heading", &g_set.heading, -360, 360}, {"time", &g_set.hour, -1, 23.9},
                        {"fade", &g_set.fade, 0, 5}};
    std::istringstream in(args ? args : "");
    std::string word;
    while (in >> word) {
        const size_t eq = word.find('=');
        const Key* key = nullptr;
        for (const Key& k : keys)
            if (eq != std::string::npos && word.compare(0, eq, k.name) == 0 && std::strlen(k.name) == eq) key = &k;
        char* end = nullptr;
        const double v = key ? std::strtod(word.c_str() + eq + 1, &end) : 0.0;
        if (!key || end == word.c_str() + eq + 1 || *end) {
            print(ctx, ("not understood: " + word).c_str());
            continue;
        }
        *key->value = std::clamp(v, key->low, key->high);
    }
    char line[200];
    g_set.total = std::max(g_set.total, g_set.first + (flyover::kBiomes - 1));   // at least a second for each of the others
    std::snprintf(line, sizeof line, "speed=%g total=%g first=%g height=%g down=%g heading=%g time=%g fade=%g", g_set.speed,
                  g_set.total, g_set.first, g_set.height, g_set.down, g_set.heading, g_set.hour, g_set.fade);
    print(ctx, line);
    g_mod->info("biome_flyover: %s", line);
}

void install(kyubu::Mod& m) {
    g_controller_global = m.symbol("cube::game_controller");
    g_record = reinterpret_cast<RecordFn>(m.symbol("cube::World::generateRegionRecord"));
    bool found = g_controller_global && g_record;
    for (const Site& s : kSites) {
        const uint8_t* at = reinterpret_cast<const uint8_t*>(m.symbol(s.name));
        found = found && at && (at[0] == 0xE9 || std::memcmp(at, s.bytes, sizeof s.bytes) == 0);
    }
    if (!found) return m.warn("biome_flyover: the game's code is not the expected build: nothing is changed");
    QueryPerformanceFrequency(&g_rate);
    m.on("frame.begin", frame);
    m.on("render.overlay", overlay);
    m.on("input.key", on_key);
    // a command's name must begin with the mod's id, or the loader refuses it
    const struct {
        const char *name, *help;
        KyubuCommandFn fn;
    } commands[] = {{"biome_flyover:go", "all | here | <biome> [n]: fly over the biomes (F7 = all)", go_command},
                    {"biome_flyover:stop", "end the flyover and go back (Escape too)", stop_command},
                    {"biome_flyover:set", "speed= total= first= height= down= heading= time= fade=", set_command}};
    for (const auto& c : commands) {
        const KyubuResult r = m.api()->register_command(m.handle(), c.name, c.help, c.fn, nullptr);
        if (r != KY_OK) m.warn("biome_flyover: no console command %s (result %d)", c.name, static_cast<int>(r));
    }
    m.info("biome_flyover: loaded");
}

}  // namespace

struct BiomeFlyover {
    explicit BiomeFlyover(kyubu::Mod& m) : mod(m) {
        if (m.side() != KY_SIDE_CLIENT) return;
        KyubuHostInfo host{};
        host.size = sizeof host;
        if (m.api()->host_info(&host) == KY_OK && host.host == KY_HOST_SERVER) return;
        g_mod = &m;
        install(m);
    }
    kyubu::Mod& mod;
};

// Every call used here is in API 1.6 (1.7 only appended calls), so the mod asks for 1.6 and loads in a 1.6 loader too.
#undef KYUBU_API_VERSION
#define KYUBU_API_VERSION ((KYUBU_API_VERSION_MAJOR << 16) | 6)

KYUBU_MOD("biome_flyover", KY_SIDE_CLIENT, BiomeFlyover)
