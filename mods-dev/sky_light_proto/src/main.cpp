// sky_light_proto: probe sky-light-0720.
// Daylight: right after World::lighting returns, render's daylight local and the alpha of its frame colour are scaled.
// Colours: render.lighting writes one of its four colours at a time, to see which part of the picture each one is.
// Clouds: a mid hook reads each cloud's place before its draw, and the draw call is pointed at a function that skips the
// chosen ones: one cloud, then all the fog leaves visible, then all the fog hides.
// "sky: shot <name>" tells the replay to take a picture.
#include <windows.h>
#undef near
#undef far
#include <d3d9.h>

#include <cmath>
#include <cstdint>
#include <cstring>

#include "kyubu.hpp"

namespace {

constexpr double kUnits = 65536.0;
// cube::GameController (cube-0x51EA955E): the camera's place, the mesh radius, the camera's angles, target angles and distance.
constexpr size_t kCameraPos = 0x140, kMeshRadius = 0x1D4, kRotation = 0x1A4, kRotationTarget = 0x1B0, kDistance = 0x1C0;
constexpr float kRadians = 3.14159265f / 180.0f;

// cube::GameController::render (function at 0x4AC260). Offsets of the sites from its start, and of its locals from ESP.
constexpr uintptr_t kRenderAt = 0x4AC260;
constexpr uintptr_t kDaySite = 0x4AD7A6 - kRenderAt;      // just after the call to World::lighting
constexpr uintptr_t kCloudSite = 0x4B1A3B - kRenderAt;    // mov ecx,[esp+0x94]: the matrices are set, the draw is next
constexpr uintptr_t kCloudCall = 0x4B1A42 - kRenderAt;    // call Model::draw
constexpr size_t kDayLocal = 0xC4, kFrameColour = 0x73C;  // float daylight; float[4] (1,1,1,daylight)
constexpr size_t kCloudModel = 0x94, kCloudPlace = 0xCBC, kCloudMatrix = 0x14A4;
constexpr size_t kModelSize = 0x44;                       // int x, y, z

constexpr int kStart = 450, kHold = 600, kShotAt = 300;

enum Phase {
    DayBase, DayFortyBoth, DayZeroBoth, DayZeroLocal, DayZeroColour,
    ColBase, ColSky0, ColSky1, ColSky2, ColFog,
    CloudBase, CloudOne, CloudNear, CloudFar,
    Count
};
const char* const kNames[Count] = {"day-base", "day-40", "day-0", "day-0-local", "day-0-colour",
                                   "col-base", "col-sky0", "col-sky1", "col-sky2", "col-fog",
                                   "cloud-base", "cloud-one", "cloud-near", "cloud-far"};

kyubu::Mod* g_mod = nullptr;
int g_steps = 0, g_phase = -1;
bool g_registered = false, g_done = false, g_day_logged = false;

struct Cloud {
    int64_t place[3];
    float scale, radius, distance, hidden;  // blocks; hidden: the 3D distance from which no vertex of any cloud shows
};
constexpr int kMax = 200;
Cloud g_clouds[kMax], g_listed[kMax];
int g_count = 0, g_listed_count = 0, g_skipped = 0, g_drawn = 0;
int64_t g_one[3] = {};
bool g_have_one = false, g_skip = false;

float g_view[16], g_proj[16], g_forward[3];
int64_t g_origin[2];
float g_eye[3];
bool g_have_frame = false;

// The camera's yaw in degrees and the heading of its forward vector: heading = sign * yaw + zero.
float g_head0 = 0.0f, g_head90 = 0.0f;

uint8_t* controller() {
    static const uintptr_t global = g_mod->symbol("cube::game_controller");
    return global ? *reinterpret_cast<uint8_t**>(global) : nullptr;
}

float day_scale_local() {
    switch (g_phase) {
        case DayFortyBoth: return 0.4f;
        case DayZeroBoth:
        case DayZeroLocal: return 0.0f;
        default: return 1.0f;
    }
}

float day_scale_colour() {
    switch (g_phase) {
        case DayFortyBoth: return 0.4f;
        case DayZeroBoth:
        case DayZeroColour: return 0.0f;
        default: return 1.0f;
    }
}

void KYUBU_CALL day_site(KyubuCpuContext* ctx, void*) {
    float* day = reinterpret_cast<float*>(ctx->esp + kDayLocal);
    float* colour = reinterpret_cast<float*>(ctx->esp + kFrameColour);
    if (g_phase >= 0 && !g_day_logged) {
        g_day_logged = true;
        const uint8_t* gc = reinterpret_cast<const uint8_t*>(ctx->edi);
        const int32_t time = *reinterpret_cast<const int32_t*>(gc + 0x800440);
        const float formula = std::pow(1.0f - std::pow(float(time) * 2.0f / 86400000.0f - 1.0f, 4.0f), 5.0f);
        g_mod->info("sky: %s: time %d, daylight %.4f (formula %.4f), frame colour %.2f %.2f %.2f %.4f", kNames[g_phase], time, *day, formula,
                    colour[0], colour[1], colour[2], colour[3]);
    }
    *day *= day_scale_local();
    colour[3] *= day_scale_colour();
}

float hidden_distance(const uint8_t* gc) { return *reinterpret_cast<const float*>(gc + kMeshRadius) * 1.5f; }

void KYUBU_CALL cloud_site(KyubuCpuContext* ctx, void*) {
    g_skip = false;
    const uint8_t* gc = reinterpret_cast<const uint8_t*>(ctx->edi);
    const int64_t* place = reinterpret_cast<const int64_t*>(ctx->esp + kCloudPlace);
    const int64_t* camera = reinterpret_cast<const int64_t*>(gc + kCameraPos);
    const float* m = reinterpret_cast<const float*>(ctx->esp + kCloudMatrix);
    const uint8_t* model = *reinterpret_cast<uint8_t* const*>(ctx->esp + kCloudModel);
    if (!model) return;
    const int32_t* size = reinterpret_cast<const int32_t*>(model + kModelSize);

    Cloud c = {};
    for (int i = 0; i < 3; ++i) c.place[i] = place[i];
    c.scale = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
    // The model stands on its place: half its width and depth to each side, its height upward.
    const float hx = c.scale * size[0] * 0.5f, hy = c.scale * size[1] * 0.5f, hz = c.scale * size[2];
    c.radius = std::sqrt(hx * hx + hy * hy + hz * hz);
    double d2 = 0;
    for (int i = 0; i < 3; ++i) {
        const double d = double(place[i] - camera[i]) / kUnits;
        d2 += d * d;
    }
    c.distance = float(std::sqrt(d2));
    c.hidden = hidden_distance(gc);
    if (g_count < kMax) g_clouds[g_count++] = c;

    const bool unseen = c.distance - c.radius >= c.hidden;
    if (g_phase == CloudOne) g_skip = g_have_one && c.place[0] == g_one[0] && c.place[1] == g_one[1];
    if (g_phase == CloudNear) g_skip = !unseen;
    if (g_phase == CloudFar) g_skip = unseen;
}

using DrawFn = void(__fastcall*)(void* model, void* edx);
DrawFn g_model_draw = nullptr;

void __fastcall cloud_draw(void* model, void* edx) {
    if (g_skip) {
        ++g_skipped;
        return;
    }
    ++g_drawn;
    g_model_draw(model, edx);
}

// Points the cloud loop's Model::draw call at cloud_draw, or back.
bool redirect(bool on) {
    static int32_t original = 0;
    static bool taken = false;
    if (on == taken) return true;
    const uintptr_t render = g_mod->symbol("cube::GameController::render"), model_draw = g_mod->symbol("Model::draw");
    if (!render || !model_draw) return false;
    uint8_t* at = reinterpret_cast<uint8_t*>(render + kCloudCall);
    int32_t rel = 0;
    std::memcpy(&rel, at + 1, 4);
    if (on) {
        if (at[0] != 0xE8 || reinterpret_cast<uintptr_t>(at) + 5 + rel != model_draw) return false;
        original = rel;
        g_model_draw = reinterpret_cast<DrawFn>(model_draw);
        rel = int32_t(reinterpret_cast<uintptr_t>(&cloud_draw) - reinterpret_cast<uintptr_t>(at) - 5);
    } else {
        rel = original;
    }
    DWORD old = 0;
    if (!VirtualProtect(at, 5, PAGE_EXECUTE_READWRITE, &old)) return false;
    std::memcpy(at + 1, &rel, 4);
    VirtualProtect(at, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, 5);
    taken = on;
    return true;
}

void lighting(KyubuEvent& ev) {
    if (!ev.data || ev.data_size < sizeof(KyubuLightingData)) return;
    KyubuLightingData& d = *static_cast<KyubuLightingData*>(ev.data);
    static int logged = -1;
    if (g_phase == ColBase && logged != g_phase) {
        logged = g_phase;
        for (int i = 0; i < 3; ++i)
            g_mod->info("sky: colour %d: %.3f %.3f %.3f %.3f", i, d.sky[i][0], d.sky[i][1], d.sky[i][2], d.sky[i][3]);
        g_mod->info("sky: colour fog: %.3f %.3f %.3f %.3f", d.fog[0], d.fog[1], d.fog[2], d.fog[3]);
    }
    float* target = nullptr;
    float r = 0, g = 0, b = 0;
    if (g_phase == ColSky0) target = d.sky[0], r = 1, b = 1;
    if (g_phase == ColSky1) target = d.sky[1], g = 1;
    if (g_phase == ColSky2) target = d.sky[2], r = 1, g = 1;
    if (g_phase == ColFog) target = d.fog, r = 1;
    if (target) target[0] = r, target[1] = g, target[2] = b;
}

void KYUBU_CALL draw(const KyubuDrawFrame* f, void*) {
    std::memcpy(g_view, f->view, sizeof g_view);
    std::memcpy(g_proj, f->projection, sizeof g_proj);
    std::memcpy(g_forward, f->forward, sizeof g_forward);
    std::memcpy(g_eye, f->eye, sizeof g_eye);
    g_origin[0] = f->origin[0];
    g_origin[1] = f->origin[1];
    g_have_frame = true;
    // The frame's clouds are all collected by now.
    std::memcpy(g_listed, g_clouds, sizeof(Cloud) * g_count);
    g_listed_count = g_count;
    g_count = 0;
}

// Where a cloud's middle falls on the screen (-1 to 1 both ways), and how far along the view.
bool project(const Cloud& c, float& x, float& y, float& depth) {
    const float p[3] = {float(double(c.place[0] + g_origin[0]) / kUnits), float(double(c.place[1] + g_origin[1]) / kUnits),
                        float(double(c.place[2]) / kUnits) + c.scale};
    float v[4], h[4];
    for (int i = 0; i < 4; ++i) v[i] = p[0] * g_view[i] + p[1] * g_view[4 + i] + p[2] * g_view[8 + i] + g_view[12 + i];
    for (int i = 0; i < 4; ++i) h[i] = v[0] * g_proj[i] + v[1] * g_proj[4 + i] + v[2] * g_proj[8 + i] + v[3] * g_proj[12 + i];
    depth = h[3];
    if (h[3] <= 0.1f) return false;
    x = h[0] / h[3];
    y = h[1] / h[3];
    return true;
}

void camera(float up, float yaw, float distance) {
    uint8_t* gc = controller();
    if (!gc) return;
    float* target = reinterpret_cast<float*>(gc + kRotationTarget);
    target[0] = 90.0f - up;
    target[1] = 0.0f;
    target[2] = yaw;
    *reinterpret_cast<float*>(gc + kDistance) = distance;
}

float g_yaw = 0.0f, g_cloud_yaw = 0.0f, g_cloud_up = 30.0f;

// The cloud with the nearest place, as a share of the hiding distance; the camera is turned to it.
bool choose() {
    uint8_t* gc = controller();
    int best = -1;
    for (int i = 0; i < g_listed_count; ++i)
        if (best < 0 || g_listed[i].distance < g_listed[best].distance) best = i;
    if (!gc || best < 0) return false;
    const Cloud& c = g_listed[best];
    for (int i = 0; i < 3; ++i) g_one[i] = c.place[i];
    g_have_one = true;
    const int64_t* cam = reinterpret_cast<const int64_t*>(gc + kCameraPos);
    const float dx = float(double(c.place[0] - cam[0]) / kUnits), dy = float(double(c.place[1] - cam[1]) / kUnits);
    const float dz = float(double(c.place[2] - cam[2]) / kUnits) + c.scale;
    const float heading = std::atan2(dx, dy) / kRadians;
    const float turn = std::remainder(g_head90 - g_head0, 360.0f) > 0 ? 1.0f : -1.0f;
    g_cloud_yaw = std::remainder((heading - g_head0) * turn, 360.0f);
    g_cloud_up = std::atan2(dz, std::hypot(dx, dy)) / kRadians;
    g_mod->info("sky: chosen cloud %.0f %.0f %.0f, distance %.0f of %.0f, radius %.0f; yaw %.1f up %.1f (heading at yaw 0 %.1f, at 90 %.1f)",
                c.place[0] / kUnits, c.place[1] / kUnits, c.place[2] / kUnits, c.distance, c.hidden, c.radius, g_cloud_yaw, g_cloud_up,
                g_head0, g_head90);
    return true;
}

void report() {
    int unseen = 0;
    for (int i = 0; i < g_listed_count; ++i)
        if (g_listed[i].distance - g_listed[i].radius >= g_listed[i].hidden) ++unseen;
    g_mod->info("sky: %s: %d clouds a frame, %d of them past the fog, %d skipped and %d drawn since the last report", kNames[g_phase],
                g_listed_count, unseen, g_skipped, g_drawn);
    g_skipped = g_drawn = 0;
    float x = 0, y = 0, depth = 0;
    for (int i = 0; i < g_listed_count; ++i) {
        const Cloud& c = g_listed[i];
        if (c.place[0] != g_one[0] || c.place[1] != g_one[1] || !project(c, x, y, depth)) continue;
        g_mod->info("sky: the chosen cloud is on screen at %.3f %.3f (-1 to 1), depth %.0f, scale %.2f", x, y, depth, c.scale);
    }
    if (g_phase == CloudBase)
        for (int i = 0; i < g_listed_count && i < 12; ++i) {
            const Cloud& c = g_listed[i];
            g_mod->info("sky: cloud %.0f %.0f %.0f, distance %.0f, radius %.0f", c.place[0] / kUnits, c.place[1] / kUnits,
                        c.place[2] / kUnits, c.distance, c.radius);
        }
}

void step() {
    if (g_done) return;
    kyubu::Mod& m = *g_mod;
    if (!g_registered) {
        g_registered = true;
        KyubuId draw_id = 0, day_id = 0, cloud_id = 0;
        const uintptr_t render = m.symbol("cube::GameController::render");
        const KyubuResult a = m.render_draw_register_at(KY_DRAW_AFTER_WORLD, draw, nullptr, &draw_id);
        const KyubuResult b = render ? m.api()->hook_mid(m.handle(), render + kDaySite, day_site, nullptr, &day_id) : KY_E_NOT_FOUND;
        const KyubuResult c = render ? m.api()->hook_mid(m.handle(), render + kCloudSite, cloud_site, nullptr, &cloud_id) : KY_E_NOT_FOUND;
        const bool d = redirect(true);
        m.info("sky: registered: draw %d, day site %d, cloud site %d, cloud call %d", int(a), int(b), int(c), int(d));
        if (a != KY_OK || b != KY_OK || c != KY_OK || !d) {
            g_done = true;
            m.error("sky: a site is not where it was expected");
        }
        return;
    }
    if (++g_steps < kStart || !controller()) return;
    const int t = g_steps - kStart;
    if (t == 0) g_yaw = reinterpret_cast<float*>(controller() + kRotation)[2];
    const int index = t / kHold, at = t % kHold;
    if (index >= Count) {
        g_done = true;
        g_phase = -1;
        redirect(false);
        m.info("sky: done");
        return;
    }
    if (index != g_phase) {
        g_phase = index;
        g_day_logged = false;
        g_skipped = g_drawn = 0;
    }
    if (index <= DayZeroColour) {
        camera(-18.0f, g_yaw, 9.0f);   // behind the player, a little down: land and a creature
    } else if (index <= ColFog) {
        camera(8.0f, g_yaw, 9.0f);     // the horizon, with land below it
    } else if (index == CloudBase && at < 90) {
        camera(30.0f, 0.0f, 0.0f);
        if (at == 89 && g_have_frame) g_head0 = std::atan2(g_forward[0], g_forward[1]) / kRadians;
    } else if (index == CloudBase && at < 180) {
        camera(30.0f, 90.0f, 0.0f);
        if (at == 179 && g_have_frame) g_head90 = std::atan2(g_forward[0], g_forward[1]) / kRadians;
    } else {
        if (index == CloudBase && at == 180 && !choose()) {
            g_done = true;
            m.error("sky: no cloud was drawn");
            return;
        }
        camera(g_cloud_up, g_cloud_yaw, 0.0f);
    }
    if (at == kShotAt) {
        if (index >= CloudBase) report();
        m.info("sky: shot %s", kNames[index]);
    }
}

}  // namespace

struct SkyLightProto {
    explicit SkyLightProto(kyubu::Mod& m) : mod(m) {
        g_mod = &m;
        m.on("sim.world_step", [](KyubuEvent&) { step(); });
        m.on("render.lighting", [](KyubuEvent& ev) { lighting(ev); });
    }
    kyubu::Mod& mod;
};

KYUBU_MOD("sky_light_proto", KY_SIDE_CLIENT, SkyLightProto)
