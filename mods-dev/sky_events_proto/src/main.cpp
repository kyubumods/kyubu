// sky_events_proto: probe sky-events-0720.
// Daylight: render.lighting writes 0.4, 0 and an out of range value into `daylight`.
// Clouds: render.cloud cancels the clouds by place (one, then those within a distance of it), then those the fog leaves visible,
// then those it hides. Only the camera is turned through memory. "sky: shot <name>" tells the replay to take a picture.
#include <cmath>
#include <cstdint>

#include "kyubu.hpp"

namespace {

constexpr double kUnits = 65536.0;
// cube::GameController (cube-0x51EA955E): the camera's angles, target angles and distance.
constexpr size_t kRotation = 0x1A4, kRotationTarget = 0x1B0, kDistance = 0x1C0;
constexpr float kRadians = 3.14159265f / 180.0f;
constexpr double kRadius = 400.0;   // blocks, for the cancel by place
constexpr int kStart = 450, kHold = 600, kShotAt = 300;

enum Phase {
    DayBase, DayForty, DayZero, DayBad, DayAfter,
    CloudBase, CloudOne, CloudRadius, CloudNear, CloudFar, CloudAfter,
    Count
};
const char* const kNames[Count] = {"day-base", "day-40", "day-0", "day-bad", "day-after",
                                   "cloud-base", "cloud-one", "cloud-radius", "cloud-near", "cloud-far", "cloud-after"};

kyubu::Mod* g_mod = nullptr;
int g_steps = 0, g_phase = -1;
bool g_registered = false, g_done = false, g_day_logged = false;

struct Cloud {
    int64_t place[3];
    float hidden;
};
constexpr int kMax = 200;
Cloud g_clouds[kMax], g_listed[kMax];
int g_count = 0, g_listed_count = 0, g_cancelled = 0, g_listed_cancelled = 0;
int64_t g_camera[3] = {}, g_one[3] = {};
bool g_have_one = false;

float g_forward[3] = {};
bool g_have_frame = false;
// The heading of the camera's forward vector at yaw 0 and at yaw 90.
float g_head0 = 0.0f, g_head90 = 0.0f;
float g_yaw = 0.0f, g_cloud_yaw = 0.0f, g_cloud_up = 30.0f;

uint8_t* controller() {
    static const uintptr_t global = g_mod->symbol("cube::game_controller");
    return global ? *reinterpret_cast<uint8_t**>(global) : nullptr;
}

double blocks(const int64_t* a, const int64_t* b, int axes) {
    double d2 = 0;
    for (int i = 0; i < axes; ++i) {
        const double d = double(a[i] - b[i]) / kUnits;
        d2 += d * d;
    }
    return std::sqrt(d2);
}

// render.lighting comes before the frame's clouds are drawn, so the list of the frame before is whole here.
void lighting(KyubuEvent& ev) {
    KyubuLightingData& d = *static_cast<KyubuLightingData*>(ev.data);
    for (int i = 0; i < 3; ++i) g_camera[i] = d.pos[i];
    for (int i = 0; i < g_count; ++i) g_listed[i] = g_clouds[i];
    g_listed_count = g_count;
    g_listed_cancelled = g_cancelled;
    g_count = g_cancelled = 0;
    if (g_phase < 0) return;
    const bool there = d.size >= offsetof(KyubuLightingData, daylight) + sizeof d.daylight;
    if (!g_day_logged) {
        g_day_logged = true;
        const float x = float(d.time_ms) * 2.0f / 86400000.0f - 1.0f;
        const float formula = std::pow(1.0f - x * x * x * x, 5.0f);
        g_mod->info("sky: %s: size %u, time %d, daylight %.4f (formula %.4f)", kNames[g_phase], d.size, d.time_ms,
                    there ? d.daylight : -1.0f, formula);
    }
    if (!there) return;
    if (g_phase == DayForty) d.daylight = 0.4f;
    if (g_phase == DayZero) d.daylight = 0.0f;
    if (g_phase == DayBad) d.daylight = 2.0f;
}

void cloud(KyubuEvent& ev) {
    const KyubuCloudData& d = *static_cast<const KyubuCloudData*>(ev.data);
    if (g_count < kMax) g_clouds[g_count++] = {{d.pos[0], d.pos[1], d.pos[2]}, d.hidden_distance};
    const bool unseen = blocks(d.pos, g_camera, 3) >= d.hidden_distance;
    bool cancel = false;
    if (g_phase == CloudOne) cancel = g_have_one && blocks(d.pos, g_one, 2) < 1.0;
    if (g_phase == CloudRadius) cancel = g_have_one && blocks(d.pos, g_one, 2) < kRadius;
    if (g_phase == CloudNear) cancel = !unseen;
    if (g_phase == CloudFar) cancel = unseen;
    if (cancel) {
        ++g_cancelled;
        g_mod->cancel(ev);
    }
}

void KYUBU_CALL draw(const KyubuDrawFrame* f, void*) {
    for (int i = 0; i < 3; ++i) g_forward[i] = f->forward[i];
    g_have_frame = true;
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

// The cloud nearest the camera; the camera is turned to it.
bool choose() {
    int best = -1;
    for (int i = 0; i < g_listed_count; ++i)
        if (best < 0 || blocks(g_listed[i].place, g_camera, 3) < blocks(g_listed[best].place, g_camera, 3)) best = i;
    if (best < 0) return false;
    const Cloud& c = g_listed[best];
    for (int i = 0; i < 3; ++i) g_one[i] = c.place[i];
    g_have_one = true;
    const float dx = float(double(c.place[0] - g_camera[0]) / kUnits), dy = float(double(c.place[1] - g_camera[1]) / kUnits);
    const float dz = float(double(c.place[2] - g_camera[2]) / kUnits) + 20.0f;
    const float heading = std::atan2(dx, dy) / kRadians;
    const float turn = std::remainder(g_head90 - g_head0, 360.0f) > 0 ? 1.0f : -1.0f;
    g_cloud_yaw = std::remainder((heading - g_head0) * turn, 360.0f);
    g_cloud_up = std::atan2(dz, std::hypot(dx, dy)) / kRadians;
    g_mod->info("sky: chosen cloud %.0f %.0f %.0f, distance %.0f, hidden from %.0f", c.place[0] / kUnits, c.place[1] / kUnits,
                c.place[2] / kUnits, blocks(c.place, g_camera, 3), c.hidden);
    return true;
}

void report() {
    int unseen = 0, near_one = 0;
    for (int i = 0; i < g_listed_count; ++i) {
        if (blocks(g_listed[i].place, g_camera, 3) >= g_listed[i].hidden) ++unseen;
        if (blocks(g_listed[i].place, g_one, 2) < kRadius) ++near_one;
    }
    g_mod->info("sky: %s: %d clouds a frame, %d past the fog, %d within %.0f of the chosen one, %d cancelled", kNames[g_phase],
                g_listed_count, unseen, near_one, kRadius, g_listed_cancelled);
}

void step() {
    if (g_done) return;
    kyubu::Mod& m = *g_mod;
    if (!g_registered) {
        g_registered = true;
        KyubuId id = 0;
        const KyubuResult r = m.render_draw_register_at(KY_DRAW_AFTER_WORLD, draw, nullptr, &id);
        m.info("sky: registered: draw %d", int(r));
        return;
    }
    if (++g_steps < kStart || !controller()) return;
    const int t = g_steps - kStart;
    if (t == 0) g_yaw = reinterpret_cast<float*>(controller() + kRotation)[2];
    const int index = t / kHold, at = t % kHold;
    if (index >= Count) {
        g_done = true;
        g_phase = -1;
        m.info("sky: done");
        return;
    }
    if (index != g_phase) {
        g_phase = index;
        g_day_logged = false;
    }
    if (index < CloudBase) {
        camera(-10.0f, g_yaw, 9.0f);   // behind the player, a little down: sky, land and a creature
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

struct SkyEventsProto {
    explicit SkyEventsProto(kyubu::Mod& m) : mod(m) {
        g_mod = &m;
        m.on("sim.world_step", [](KyubuEvent&) { step(); });
        m.on("render.lighting", [](KyubuEvent& ev) { lighting(ev); });
        m.on("render.cloud", [](KyubuEvent& ev) { cloud(ev); });
    }
    kyubu::Mod& mod;
};

KYUBU_MOD("sky_events_proto", KY_SIDE_CLIENT, SkyEventsProto)
