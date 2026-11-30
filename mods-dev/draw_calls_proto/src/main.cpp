// draw_calls_proto: probe draw-calls-0720. The 1.6 drawing members on the local player, phase by phase, counted in World steps:
// "draw: <name> ok" or "draw: <name> FAIL", "draw: shot <name>" where the replay takes a picture, then "draw: done".
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "kyubu.hpp"

namespace {

constexpr int64_t kBlock = 65536;
constexpr int kStart = 450;   // the world has loaded and the camera has settled

kyubu::Mod* g_mod = nullptr;
int g_steps = 0, g_passed = 0, g_failed = 0;
bool g_done = false;

int g_plants = 0, g_after = 0, g_after_map = 0;
bool g_model_after_refused = true, g_order_ok = true;
int g_plants_this_frame = 0, g_after_this_frame = 0;

int g_lighting = 0;
bool g_paint = false;
int32_t g_time_seen = -1;
float g_alpha_seen[4] = {-1, -1, -1, -1};

int g_push_game = 0, g_push_other = 0, g_push_cancelled = 0;
bool g_cancel_mine = false;

KyubuCreature g_player = 0;
KyubuCreatureInfo g_info = {};
KyubuId g_copy[2] = {0, 0};
bool g_registered = false;
int g_map_plants = 0, g_map_after = 0;
float g_arm[3] = {};   // hand B's origin and first axis, relative to the player, as sampled

// How far hand B's matrix is from the sample, then takes a new sample.
float arm_moved() {
    KyubuCreaturePart p = {};
    if (g_mod->creature_part_transform(g_player, KY_PART_HAND_B, p) != KY_OK) return -1.0f;
    const float now[3] = {p.matrix[0], p.matrix[1], p.matrix[2]};
    float d = 0.0f;
    for (int i = 0; i < 3; ++i) d += std::fabs(now[i] - g_arm[i]);
    std::memcpy(g_arm, now, sizeof g_arm);
    return d;
}

void swing() {
    KyubuCreatureState s = {};
    s.size = sizeof s;
    s.fields = KY_STATE_MODE | KY_STATE_MODE_MS;
    s.mode = 1;
    s.mode_ms = 150;
    g_mod->creature_state_set(g_player, &s);
}

void check(const char* name, bool ok, const char* fmt, ...) {
    char detail[200] = {};
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(detail, sizeof detail, fmt, ap);
    va_end(ap);
    (ok ? g_passed : g_failed) += 1;
    g_mod->info("draw: %s %s: %s", name, ok ? "ok" : "FAIL", detail);
}

void KYUBU_CALL on_plants(const KyubuDrawFrame*, void*) {
    ++g_plants;
    ++g_plants_this_frame;
}

void KYUBU_CALL on_after(const KyubuDrawFrame* f, void*) {
    ++g_after;
    ++g_after_this_frame;
    if (f->flags & KY_DRAW_FRAME_MAP) ++g_after_map;
    if (g_plants_this_frame != 1 || g_after_this_frame != 1) g_order_ok = false;
    const float w[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    if (g_mod->api()->render_model_draw(g_mod->handle(), f, 0x347, w, 1.0f) != KY_E_PHASE) g_model_after_refused = false;
}

// The draw callbacks need the game thread and a world: registered at the first World step.
void register_draws() {
    KyubuId id = 0;
    const KyubuResult a = g_mod->render_draw_register_at(KY_DRAW_AFTER_PLANTS, on_plants, nullptr, &id);
    const KyubuResult b = g_mod->render_draw_register_at(KY_DRAW_AFTER_WORLD, on_after, nullptr, &id);
    g_registered = true;
    g_mod->info("draw: registered %d %d", (int)a, (int)b);
}

void spawn_marker_particles(float scale) {
    KyubuParticle p = {};
    p.type = KY_PARTICLE_NO_GRAVITY;
    for (int i = 0; i < 3; ++i) p.pos[i] = g_info.pos[i];
    p.pos[2] += 4 * kBlock;
    p.color[0] = p.color[3] = 1.0f;
    p.scale = scale;
    p.count = 5;
    p.spreading = 1.0f;
    g_mod->particle_spawn(p);
}

KyubuCreatureCopy copy_at(int64_t dx, int64_t dy) {
    KyubuCreatureCopy c = {};
    c.pos[0] = g_info.pos[0] + dx;
    c.pos[1] = g_info.pos[1] + dy;
    c.pos[2] = g_info.pos[2];
    c.yaw = 0.0f;
    c.color[0] = c.color[1] = c.color[2] = 1.0f;
    c.opacity = 1.0f;
    c.mode = -1;
    return c;
}

void part_check(const char* name, uint32_t part) {
    KyubuCreaturePart p = {};
    const KyubuResult r = g_mod->creature_part_transform(g_player, part, p);
    if (r != KY_OK) {
        check(name, false, "result %d", (int)r);
        return;
    }
    const double d[3] = {double(p.pos[0] - g_info.pos[0]) / kBlock, double(p.pos[1] - g_info.pos[1]) / kBlock,
                         double(p.pos[2] - g_info.pos[2]) / kBlock};
    const double len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    const float voxel = std::sqrt(p.matrix[0] * p.matrix[0] + p.matrix[1] * p.matrix[1] + p.matrix[2] * p.matrix[2]);
    check(name, len < 3.0 && voxel > 0.01f && voxel < 1.0f, "origin %.2f %.2f %.2f blocks from the player, voxel %.3f, size %d %d %d, scales %.2f %.2f",
          d[0], d[1], d[2], voxel, p.model_size[0], p.model_size[1], p.model_size[2], p.hand_scale, p.weapon_scale);
}

void step() {
    if (g_done) return;
    ++g_steps;
    if (!g_registered) register_draws();
    if (g_steps < kStart) return;
    kyubu::Mod& m = *g_mod;
    if (m.creature_player(g_player) != KY_OK) return;
    g_info.size = sizeof g_info;
    if (m.creature_get(g_player, g_info) != KY_OK) return;
    const int t = g_steps - kStart;

    if (t == 0) {
        g_mod->info("draw: shot plain");
    } else if (t == 60) {
        check("after_world", g_after > 10 && g_order_ok && g_model_after_refused && g_after_map == 0,
              "%d plant passes, %d after-world calls, order %d, model refused %d, map %d", g_plants, g_after, g_order_ok, g_model_after_refused, g_after_map);
        check("lighting_event", g_lighting > 10, "%d calls, time %d, alphas %.2f %.2f %.2f %.2f", g_lighting, g_time_seen, g_alpha_seen[0],
              g_alpha_seen[1], g_alpha_seen[2], g_alpha_seen[3]);
        g_paint = true;
    } else if (t == 120) {
        g_mod->info("draw: shot painted");
    } else if (t == 180) {
        g_paint = false;
        spawn_marker_particles(0.21f);
    } else if (t == 210) {
        check("particle_push_mod", g_push_other > 0, "%d pushes not the game's, %d the game's", g_push_other, g_push_game);
        g_cancel_mine = true;
        spawn_marker_particles(0.21f);
    } else if (t == 240) {
        check("particle_cancel", g_push_cancelled > 0, "%d cancelled", g_push_cancelled);
        g_cancel_mine = false;
        const float tint[3] = {0.2f, 1.0f, 0.2f};
        check("tint_set", m.creature_set_tint(g_player, tint) == KY_OK, "green");
        KyubuCreatureCopy a = copy_at(2 * kBlock, 0), b = copy_at(-2 * kBlock, 0);
        b.color[0] = b.color[1] = b.color[2] = 0.0f;
        b.opacity = 0.5f;
        const KyubuResult ra = m.creature_copy_set(g_player, a, &g_copy[0]), rb = m.creature_copy_set(g_player, b, &g_copy[1]);
        check("copy_set", ra == KY_OK && rb == KY_OK, "ids %u %u", g_copy[0], g_copy[1]);
        check("marker_set", m.creature_marker_set(g_player, 0x347, 0.2f) == KY_OK, "slot 0x347");
    } else if (t == 330) {
        g_mod->info("draw: shot visuals");
    } else if (t == 360) {
        part_check("part_head", KY_PART_HEAD);
        part_check("part_hand_b", KY_PART_HAND_B);
        part_check("part_root", KY_PART_ROOT);
        check("pose_freeze", m.creature_pose_freeze(g_player, true) == KY_OK, "on");
    } else if (t == 390) {
        arm_moved();
        swing();
    } else if (t == 396) {
        const float d = arm_moved();
        check("freeze_holds", d >= 0.0f && d < 0.001f, "hand B turned by %.4f in a swing while frozen", d);
    } else if (t == 450) {
        g_mod->info("draw: shot frozen");
    } else if (t == 480) {
        check("clear", m.creature_pose_freeze(g_player, false) == KY_OK && m.creature_set_tint(g_player, nullptr) == KY_OK &&
                           m.creature_marker_set(g_player, -1) == KY_OK && m.creature_copy_remove(g_copy[0]) == KY_OK &&
                           m.creature_copy_remove(g_copy[1]) == KY_OK, "all ended");
    } else if (t == 500) {
        arm_moved();
        swing();
    } else if (t == 506) {
        const float d = arm_moved();
        check("freeze_ended", d > 0.01f, "hand B turned by %.4f in a swing after it", d);
    } else if (t == 540) {
        g_mod->info("draw: shot cleared");
    } else if (t == 570) {
        g_mod->info("draw: open the map");
    } else if (t == 690) {
        g_map_plants = g_plants;
        g_map_after = g_after;
    } else if (t == 810) {
        const uintptr_t global = g_mod->symbol("cube::game_controller");
        const uintptr_t gc = global ? *reinterpret_cast<uintptr_t*>(global) : 0;
        const bool open = gc && *reinterpret_cast<const uint8_t*>(gc + 0x8006E4);
        check("map_screen", open && g_plants == g_map_plants && g_after == g_map_after && g_after_map == 0,
              "open %d; in 120 steps %d plant passes and %d after-world calls", open, g_plants - g_map_plants, g_after - g_map_after);
        g_mod->info("draw: map checked");
    } else if (t == 840) {
        g_done = true;
        g_mod->info("draw: done: %d passed, %d failed", g_passed, g_failed);
    }
}

}  // namespace

struct DrawCallsProto {
    explicit DrawCallsProto(kyubu::Mod& m) : mod(m) {
        g_mod = &m;
        m.on("sim.world_step", [](KyubuEvent&) { step(); });
        m.on("frame.begin", [](KyubuEvent&) { g_plants_this_frame = g_after_this_frame = 0; });
        m.on("render.lighting", [](KyubuEvent& ev) {
            auto* d = static_cast<KyubuLightingData*>(ev.data);
            ++g_lighting;
            g_time_seen = d->time_ms;
            const float* const all[4] = {d->sky[0], d->sky[1], d->sky[2], d->fog};
            for (int i = 0; i < 4; ++i) g_alpha_seen[i] = all[i][3];
            if (!g_paint) return;
            for (int s = 0; s < 3; ++s) {
                d->sky[s][0] = 0.1f;
                d->sky[s][1] = 0.0f;
                d->sky[s][2] = 0.2f;
            }
            d->fog[0] = 1.0f;
            d->fog[1] = 0.0f;
            d->fog[2] = 1.0f;
            d->time_ms = 0;   // night: the stars
        });
        m.on("particle.push", [](KyubuEvent& ev) {
            auto* d = static_cast<KyubuParticlePushData*>(ev.data);
            if (d->from_game) {
                ++g_push_game;
                return;
            }
            ++g_push_other;
            if (g_cancel_mine) {
                ++g_push_cancelled;
                ev.cancelled = 1;
            }
        });
    }
    kyubu::Mod& mod;
};

KYUBU_MOD("draw_calls_proto", KY_SIDE_CLIENT, DrawCallsProto)
