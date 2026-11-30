// The drawing events (docs/events.md, Drawing).
//
// render.lighting: cube::World::lighting has one caller, cube::GameController::render, which asks it for the frame's sky colours
// and fog with the camera's position (it never writes its two light arguments), and reads World.time for the sun and stars right after. The detour hands the outputs and
// the time to the handlers. A changed time is written to World.time for the rest of the draw and put back by the render detour.
//
// particle.push: the game spawns every particle effect through one push onto a step output's list. The detour sits above every other
// hook of it, so its return address is the caller's own: inside the executable for the game, elsewhere for the loader and mods.
#include "draw_events.h"

#include <cmath>
#include <cstring>

#include "events.h"
#include "game.h"
#include "game_hooks.h"
#include "hooks.h"
#include "log.h"
#include "symbols.h"
#include "world.h"

namespace kyubu::game {

namespace {

constexpr const char* kLighting = "cube::World::lighting";
constexpr const char* kRender = "cube::GameController::render";
constexpr const char* kPush = "step_output_push_particle";
constexpr int32_t kDayMs = 86400000;
constexpr int32_t kPushPriority = 1000000;   // the outermost hook: the return address is the real caller's
constexpr uint32_t kMaxCount = 10000;
constexpr float kMaxScale = 16.0f, kMaxSpreading = 64.0f;

LightingFn g_lighting_next = nullptr;
RenderFn g_render_next = nullptr;
PushFn g_push_next = nullptr;
KyubuId g_lighting_hook = 0, g_render_hook = 0, g_push_hook = 0;
uintptr_t g_image_lo = 0, g_image_hi = 0;

// World.time as it was before a handler changed it for the draw. Render thread only.
cube_World* g_time_world = nullptr;
int32_t g_time_was = 0;

void restore_time() {
    if (g_time_world) g_time_world->time = g_time_was;
    g_time_world = nullptr;
}

bool finite(const float* v, int n) {
    for (int i = 0; i < n; ++i)
        if (!std::isfinite(v[i])) return false;
    return true;
}

// A handler's value is taken only when it was changed and every number of it is finite.
void take(float* to, const float* from, const float* was, int n) {
    if (std::memcmp(from, was, n * sizeof(float)) != 0 && finite(from, n)) std::memcpy(to, from, n * sizeof(float));
}

void CW_FASTCALL push_detour(void* list, void* edx, const cube_ParticleData* p) {
    (void)edx;
    const uintptr_t caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    particle_pushed(list, p, caller, caller >= g_image_lo && caller < g_image_hi);
}

}  // namespace

void CW_FASTCALL lighting_detour(cube_World* self, void* edx, const cube_LongVector3* position, float* sky0, float* sky1, float* sky2,
                                 float* front, float* back, float* fog) {
    if (g_lighting_next) g_lighting_next(self, edx, position, sky0, sky1, sky2, front, back, fog);
    restore_time();
    if (!self || !sky0 || !sky1 || !sky2 || !fog) return;
    if (!Events::get().has_subscribers("render.lighting", KY_SIDE_CLIENT)) return;
    float* const out[4] = {sky0, sky1, sky2, fog};
    KyubuLightingData d = {};
    d.size = sizeof d;
    d.time_ms = self->time;
    if (position) {
        d.pos[0] = position->x;
        d.pos[1] = position->y;
        d.pos[2] = position->z;
    }
    float* const in[4] = {d.sky[0], d.sky[1], d.sky[2], d.fog};
    float was[4][4];
    for (int i = 0; i < 4; ++i) {
        std::memcpy(in[i], out[i], sizeof was[i]);
        std::memcpy(was[i], out[i], sizeof was[i]);
    }
    const int32_t time = d.time_ms;
    Events::get().emit("render.lighting", KY_SIDE_CLIENT, &d, sizeof d);
    for (int i = 0; i < 4; ++i) take(out[i], in[i], was[i], 4);
    // The time is put back only by the render detour, so without it the time stays as it is.
    if (d.time_ms != time && d.time_ms >= 0 && d.time_ms < kDayMs && g_render_next) {
        g_time_world = self;
        g_time_was = time;
        self->time = d.time_ms;
    }
}

void CW_FASTCALL render_detour(void* controller, void* edx) {
    if (g_render_next) g_render_next(controller, edx);
    restore_time();
}

void particle_pushed(void* list, const cube_ParticleData* p, uintptr_t caller, bool from_game) {
    // Only on the threads a mod's handlers expect: the game thread's World step and the main thread.
    if (!p || !(on_game_thread() || on_main_thread()) || !Events::get().has_subscribers("particle.push", KY_SIDE_CLIENT)) {
        if (g_push_next) g_push_next(list, nullptr, p);
        return;
    }
    KyubuParticlePushData d = {};
    d.size = sizeof d;
    d.from_game = from_game ? 1 : 0;
    d.caller = caller;
    KyubuParticle& q = d.particle;
    q.size = sizeof q;
    q.type = p->particle_type;
    q.pos[0] = p->pos.x;
    q.pos[1] = p->pos.y;
    q.pos[2] = p->pos.z;
    std::memcpy(q.accel, p->accel, sizeof q.accel);
    std::memcpy(q.color, p->color, sizeof q.color);
    q.scale = p->scale;
    q.count = p->count;
    q.spreading = p->spreading;
    if (Events::get().emit("particle.push", KY_SIDE_CLIENT, &d, sizeof d, true)) return;   // cancelled: no effect

    // The handlers' values go into a copy; a member that was not changed keeps its bits, a bad one keeps the game's.
    cube_ParticleData n = *p;
    if (q.type <= KY_PARTICLE_NO_GRAVITY) n.particle_type = q.type;
    n.pos.x = q.pos[0];
    n.pos.y = q.pos[1];
    n.pos.z = q.pos[2];
    if (finite(q.accel, 3)) std::memcpy(n.accel, q.accel, sizeof q.accel);
    if (finite(q.color, 4)) std::memcpy(n.color, q.color, sizeof q.color);
    if (std::isfinite(q.scale) && q.scale > 0.0f && (q.scale <= kMaxScale || q.scale == p->scale)) n.scale = q.scale;
    if (q.count <= kMaxCount || q.count == p->count) n.count = q.count;
    if (std::isfinite(q.spreading) && q.spreading >= 0.0f && (q.spreading <= kMaxSpreading || q.spreading == p->spreading))
        n.spreading = q.spreading;
    if (g_push_next) g_push_next(list, nullptr, &n);
}

void set_draw_event_nexts_for_test(LightingFn lighting, RenderFn render, PushFn push) {
    g_lighting_next = lighting;
    g_render_next = render;
    g_push_next = push;
    g_time_world = nullptr;
}

void install_draw_event_hooks() {
    if (g_lighting_hook || g_push_hook) return;
    std::string why;
    auto off = [&](const char* event, const char* prim, const std::string& reason) {
        KINFO("drawing events: %s is off: %s", event, reason.c_str());
        Events::get().set_unavailable(event, std::string(prim) + " is unavailable: " + reason);
    };
    auto detour = [&](const char* name, void* fn, int32_t priority, void** next, KyubuId* id) {
        const uintptr_t a = verified_symbol(name, &why);
        if (a && Hooks::get().hook_function("kyubu", a, fn, priority, next, id, &why) == KY_OK) return true;
        *id = 0;
        return false;
    };

    if (!available(Prim::lighting, &why)) {
        off("render.lighting", "lighting", why);
    } else if (!detour(kRender, (void*)&render_detour, kLoaderPriority, (void**)&g_render_next, &g_render_hook) ||
               !detour(kLighting, (void*)&lighting_detour, kLoaderPriority, (void**)&g_lighting_next, &g_lighting_hook)) {
        off("render.lighting", "lighting", why);
    } else {
        KINFO("drawing events: render.lighting installed at %s", kLighting);
    }

    if (!available(Prim::particle_events, &why)) {
        off("particle.push", "particle_events", why);
        return;
    }
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    g_image_lo = base;
    g_image_hi = base + nt->OptionalHeader.SizeOfImage;
    if (!detour(kPush, (void*)&push_detour, kPushPriority, (void**)&g_push_next, &g_push_hook))
        off("particle.push", "particle_events", why);
    else
        KINFO("drawing events: particle.push installed at %s", kPush);
}

void remove_draw_event_hooks() {
    for (KyubuId* id : {&g_lighting_hook, &g_render_hook, &g_push_hook}) {
        if (*id) Hooks::get().remove("kyubu", *id);
        *id = 0;
    }
    for (const char* event : {"render.lighting", "particle.push"}) Events::get().set_unavailable(event, "");
    set_draw_event_nexts_for_test(nullptr, nullptr, nullptr);
}

}  // namespace kyubu::game
