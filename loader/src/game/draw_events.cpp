// The drawing events (docs/events.md, Drawing).
//
// render.lighting: cube::World::lighting has one caller, cube::GameController::render, which asks it for the frame's sky colours
// and fog with the camera's position (it never writes its two light arguments), and reads World.time for the sun and stars right after. The detour hands the outputs and
// the time to the handlers. A changed time is written to World.time for the rest of the draw and put back by the render detour.
//
// The daylight: render computes it once from World.time, before the lighting call, and keeps it in a local and in the alpha of its
// frame colour. The handlers get the same number computed again; a changed one is written to both just after the lighting call.
//
// The haze: the world's pixel shader takes things toward the fog colour with distance, at most 0.75 of the way. That number is a
// constant in the shader's own code, so a changed one is a copy of the shader with another number, put into the game's shader
// object for the draw and taken out by the render detour.
//
// The sun and the stars: render draws both with the fixed-function pipeline in one stretch. A second texture stage there takes a
// handler's share of their opacity, and is switched off again after them.
//
// render.cloud: render draws each cloud with one call of Model::draw. A mid hook before it raises the event; the call itself, which
// a mid hook cannot move, is pointed at the loader and skipped for a cancelled cloud.
//
// particle.push: the game spawns every particle effect through one push onto a step output's list. The detour sits above every other
// hook of it, so its return address is the caller's own: inside the executable for the game, elsewhere for the loader and mods.
#include "draw_events.h"

#include <d3d9.h>

#include <cmath>
#include <cstring>
#include <vector>

#include "events.h"
#include "game.h"
#include "game_hooks.h"
#include "guard.h"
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
constexpr const char* kDaylightSite = "cube::GameController::renderDaylightSite";
constexpr const char* kCloudSite = "cube::GameController::renderCloudSite";
constexpr const char* kNightSkySite = "cube::GameController::renderNightSkySite";
constexpr const char* kSunStartSite = "cube::GameController::renderSunStartSite";
constexpr const char* kSunEndSite = "cube::GameController::renderSunEndSite";
// What the stars' fade changes in the first texture stage.
constexpr D3DTEXTURESTAGESTATETYPE kStage0[5] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2};
// render's locals, from ESP at those two sites (probe sky-light-0720).
constexpr size_t kDayLocal = 0xC4, kDayInColour = 0x748;                            // float daylight; the frame colour's alpha
constexpr size_t kCloudModel = 0x94, kCloudPlace = 0xCBC, kCloudMatrix = 0x14A4;   // Model*; int64[3]; float[16]
constexpr size_t kModelSize = 0x44;        // int32[3] in a Model: its voxels
constexpr size_t kCloudCallAt = 7;         // the site's one instruction, then the draw call
constexpr float kFogReach = 1.5f;          // times the mesh radius: where the cloud shader has reached the sky's colour
constexpr size_t kShaderPixelAt = 0x08, kShaderDeviceAt = 0x1C;   // in the CubeShader: what cube::CubeShader::apply sets
constexpr float kGameHaze = 0.75f;
constexpr int kHazeSteps = 100;            // copies a step of the haze, made when first asked for

LightingFn g_lighting_next = nullptr;
RenderFn g_render_next = nullptr;
PushFn g_push_next = nullptr;
KyubuId g_lighting_hook = 0, g_render_hook = 0, g_push_hook = 0;
KyubuId g_daylight_hook = 0, g_cloud_hook = 0, g_cloud_patch = 0;
KyubuId g_night_hook = 0, g_sun_start_hook = 0, g_sun_end_hook = 0;
// Render thread only: the share of the sun and stars this frame shows; the device while they are faded; and the first stage as
// the game had it, while the stars' own is in.
bool g_sky_on = false;
float g_sun_shown = 1.0f;
IDirect3DDevice9* g_faded = nullptr;
bool g_stars_stage = false;
DWORD g_stage0[5];
CloudDrawFn g_cloud_draw_next = nullptr;
// Render thread only: a handler's daylight, waiting for the site after the lighting call; and whether the next cloud draw is skipped.
bool g_daylight_on = false, g_daylight_set = false, g_skip_cloud = false;
float g_daylight = 0.0f;
uintptr_t g_image_lo = 0, g_image_hi = 0;

// Render thread only. The controller of the draw in progress, and the haze's copies.
bool g_haze_on = false;
const uint8_t* g_drawing = nullptr;
struct Haze {
    IDirect3DDevice9* device = nullptr;
    IDirect3DPixelShader9* game = nullptr;   // the game's shader, whose code the copies are made from
    std::vector<DWORD> code;                 // empty: that shader has no haze constant
    IDirect3DPixelShader9* copy[kHazeSteps + 1] = {};
    uintptr_t holder = 0;                    // the shader object that holds a copy for this draw
    IDirect3DPixelShader9* held = nullptr;
} g_haze;

// The shader's `def c9, 0.8, 0.2, 0.75, 0`: its third number is the haze. False when the code has no such constant.
bool set_haze_constant(std::vector<DWORD>& code, float haze) {
    constexpr DWORD kDef = 0x05000051, kC9 = 0xA00F0009;
    auto bits = [](float v) {
        DWORD d;
        std::memcpy(&d, &v, sizeof d);
        return d;
    };
    for (size_t i = 0; i + 5 < code.size(); ++i) {
        if (code[i] != kDef || code[i + 1] != kC9) continue;
        if (code[i + 2] != bits(0.8f) || code[i + 3] != bits(0.2f) || code[i + 4] != bits(kGameHaze) || code[i + 5] != bits(0.0f))
            return false;
        code[i + 4] = bits(haze);
        return true;
    }
    return false;
}

void restore_haze() {
    if (g_haze.holder) {
        auto* slot = reinterpret_cast<IDirect3DPixelShader9**>(g_haze.holder + kShaderPixelAt);
        if (*slot == g_haze.held) *slot = g_haze.game;
    }
    g_haze.holder = 0;
    g_haze.held = nullptr;
}

void drop_haze_copies() {
    restore_haze();
    for (IDirect3DPixelShader9*& c : g_haze.copy) {
        if (c) c->Release();
        c = nullptr;
    }
    g_haze.code.clear();
    g_haze.device = nullptr;
    g_haze.game = nullptr;
}

// The controller's shader object, when its world shader is one whose haze can be changed.
uintptr_t haze_shader(const uint8_t* controller) {
    uint32_t shader = 0, device = 0, pixel = 0;
    if (!controller || !safe_read(reinterpret_cast<uintptr_t>(controller) + offsetof(cube_GameController, shader), &shader, 4) || !shader ||
        !safe_read(shader + kShaderDeviceAt, &device, 4) || !safe_read(shader + kShaderPixelAt, &pixel, 4) || !device || !pixel)
        return 0;
    auto* dev = reinterpret_cast<IDirect3DDevice9*>(static_cast<uintptr_t>(device));
    auto* ps = reinterpret_cast<IDirect3DPixelShader9*>(static_cast<uintptr_t>(pixel));
    if (dev != g_haze.device || ps != g_haze.game) {
        drop_haze_copies();
        g_haze.device = dev;
        g_haze.game = ps;
        UINT bytes = 0;
        if (SUCCEEDED(ps->GetFunction(nullptr, &bytes)) && bytes >= sizeof(DWORD) && bytes % sizeof(DWORD) == 0 && bytes < 0x10000) {
            g_haze.code.resize(bytes / sizeof(DWORD));
            std::vector<DWORD> probe;
            if (FAILED(ps->GetFunction(g_haze.code.data(), &bytes)) || !set_haze_constant(probe = g_haze.code, kGameHaze))
                g_haze.code.clear();
        }
        if (g_haze.code.empty()) KINFO("drawing events: render.lighting has no haze: the world's pixel shader is not the one expected");
    }
    return g_haze.code.empty() ? 0 : shader;
}

void apply_haze(uintptr_t shader, float haze) {
    const int step = static_cast<int>(haze * kHazeSteps + 0.5f);
    if (step == static_cast<int>(kGameHaze * kHazeSteps + 0.5f)) return;
    IDirect3DPixelShader9*& copy = g_haze.copy[step];
    if (!copy) {
        std::vector<DWORD> code = g_haze.code;
        set_haze_constant(code, static_cast<float>(step) / kHazeSteps);
        if (FAILED(g_haze.device->CreatePixelShader(code.data(), &copy))) {
            copy = nullptr;
            return;
        }
    }
    *reinterpret_cast<IDirect3DPixelShader9**>(shader + kShaderPixelAt) = copy;
    g_haze.holder = shader;
    g_haze.held = copy;
}

// World.time as it was before a handler changed it for the draw. Render thread only.
cube_World* g_time_world = nullptr;
int32_t g_time_was = 0;

void restore_time() {
    if (g_time_world) g_time_world->time = g_time_was;
    g_time_world = nullptr;
}

// render's daylight for a time of day: (1 - (2t / day - 1)^4)^5.
float daylight_at(int32_t time_ms) {
    const float x = static_cast<float>(time_ms) * 2.0f / static_cast<float>(kDayMs) - 1.0f;
    const float y = 1.0f - x * x * x * x;
    return y * y * y * y * y;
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

// The site's mid hook, then the call after it: its target is checked first, so nothing else is ever overwritten.
void install_cloud_hook() {
    std::string why;
    auto off = [&](const std::string& reason) {
        KINFO("drawing events: render.cloud is off: %s", reason.c_str());
        Events::get().set_unavailable("render.cloud", "cloud_events is unavailable: " + reason);
    };
    if (!available(Prim::cloud_events, &why)) return off(why);
    const uintptr_t site = verified_symbol(kCloudSite, &why);
    const uintptr_t draw = site ? verified_symbol("Model::draw", &why) : 0;
    if (!draw) return off(why);
    const uintptr_t call = site + kCloudCallAt;
    uint8_t bytes[5];
    int32_t rel = 0;
    if (!safe_read(call, bytes, sizeof bytes)) return off("the cloud's draw call cannot be read");
    std::memcpy(&rel, bytes + 1, sizeof rel);
    if (bytes[0] != 0xE8 || call + sizeof bytes + rel != draw) return off("the cloud's draw call is not where it was expected");
    g_cloud_draw_next = reinterpret_cast<CloudDrawFn>(draw);
    if (Hooks::get().hook_mid("kyubu", site, KY_SIDE_CLIENT, cloud_on_site, &g_cloud_hook, &why) != KY_OK) {
        g_cloud_hook = 0;
        return off(why);
    }
    rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&cloud_draw) - call - sizeof bytes);
    std::memcpy(bytes + 1, &rel, sizeof rel);
    if (Hooks::get().patch("kyubu", call, bytes, sizeof bytes, &g_cloud_patch, &why) != KY_OK) {
        Hooks::get().remove("kyubu", g_cloud_hook);
        g_cloud_hook = g_cloud_patch = 0;
        return off(why);
    }
    KINFO("drawing events: render.cloud installed at %s", kCloudSite);
}

}  // namespace

void CW_FASTCALL lighting_detour(cube_World* self, void* edx, const cube_LongVector3* position, float* sky0, float* sky1, float* sky2,
                                 float* front, float* back, float* fog) {
    if (g_lighting_next) g_lighting_next(self, edx, position, sky0, sky1, sky2, front, back, fog);
    restore_time();
    restore_haze();
    g_sun_shown = 1.0f;
    g_daylight_set = false;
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
    // Without the daylight's site the data stops before the member, which is how a mod sees that it is missing.
    if (g_daylight_on) d.daylight = daylight_at(time);
    else d.size = offsetof(KyubuLightingData, daylight);
    const float day_was = d.daylight;
    // The haze sits after the daylight, so without that member there is no haze either.
    const uintptr_t shader = g_daylight_on && g_haze_on ? haze_shader(g_drawing) : 0;
    d.haze = shader ? kGameHaze : 0.0f;
    const bool sky = g_daylight_on && g_sky_on && g_drawing;
    d.sun_and_stars = sky ? 1.0f : 0.0f;
    Events::get().emit("render.lighting", KY_SIDE_CLIENT, &d, d.size);
    for (int i = 0; i < 4; ++i) take(out[i], in[i], was[i], 4);
    if (g_daylight_on && std::memcmp(&d.daylight, &day_was, sizeof day_was) != 0 && std::isfinite(d.daylight) && d.daylight >= 0.0f &&
        d.daylight <= 1.0f) {
        g_daylight = d.daylight;
        g_daylight_set = true;
    }
    if (shader && std::isfinite(d.haze) && d.haze >= 0.0f && d.haze <= 1.0f) apply_haze(shader, d.haze);
    if (sky && d.sun_and_stars >= 0.0f && d.sun_and_stars <= 1.0f) g_sun_shown = d.sun_and_stars;   // false for a NaN
    // The time is put back only by the render detour, so without it the time stays as it is.
    if (d.time_ms != time && d.time_ms >= 0 && d.time_ms < kDayMs && g_render_next) {
        g_time_world = self;
        g_time_was = time;
        self->time = d.time_ms;
    }
}

void CW_FASTCALL render_detour(void* controller, void* edx) {
    g_drawing = static_cast<const uint8_t*>(controller);
    if (g_render_next) g_render_next(controller, edx);
    g_drawing = nullptr;
    restore_haze();
    restore_time();
}

void daylight_on_site(KyubuCpuContext* ctx) {
    if (!g_daylight_set) return;
    g_daylight_set = false;
    *reinterpret_cast<float*>(ctx->esp + kDayLocal) = g_daylight;
    *reinterpret_cast<float*>(ctx->esp + kDayInColour) = g_daylight;
}

void night_sky_on_site(KyubuCpuContext* ctx) {
    if (g_sun_shown >= 1.0f) return;
    const auto* gc = reinterpret_cast<const uint8_t*>(ctx->edi);
    uint32_t shader = 0, device = 0;
    if (!gc || !safe_read(reinterpret_cast<uintptr_t>(gc) + offsetof(cube_GameController, shader), &shader, 4) || !shader ||
        !safe_read(shader + kShaderDeviceAt, &device, 4) || !device)
        return;
    g_faded = reinterpret_cast<IDirect3DDevice9*>(static_cast<uintptr_t>(device));
    const auto alpha = static_cast<DWORD>(g_sun_shown * 255.0f + 0.5f);
    g_faded->SetRenderState(D3DRS_TEXTUREFACTOR, (alpha << 24) | 0x00FFFFFF);
    // The stars have no texture, and with the first stage reading one Direct3D leaves out that stage and every later one. So
    // theirs is changed itself: their own colour, their alpha times the share.
    const DWORD stars[5] = {D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTOP_MODULATE, D3DTA_DIFFUSE, D3DTA_TFACTOR};
    // Direct3D's defaults, kept if the device will not say.
    const DWORD defaults[5] = {D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_CURRENT};
    for (int i = 0; i < 5; ++i) {
        g_stage0[i] = defaults[i];
        g_faded->GetTextureStageState(0, kStage0[i], &g_stage0[i]);
        g_faded->SetTextureStageState(0, kStage0[i], stars[i]);
    }
    g_stars_stage = true;
}

static void restore_stage0() {
    if (!g_stars_stage) return;
    for (int i = 0; i < 5; ++i) g_faded->SetTextureStageState(0, kStage0[i], g_stage0[i]);
    g_stars_stage = false;
}

// The sun is textured: its first stage is the game's again and a second one takes the share.
void sun_start_on_site(KyubuCpuContext*) {
    if (!g_faded) return;
    restore_stage0();
    g_faded->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    g_faded->SetTextureStageState(1, D3DTSS_COLORARG1, D3DTA_CURRENT);
    g_faded->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    g_faded->SetTextureStageState(1, D3DTSS_ALPHAARG1, D3DTA_CURRENT);
    g_faded->SetTextureStageState(1, D3DTSS_ALPHAARG2, D3DTA_TFACTOR);
}

// The second stage and the factor back to Direct3D's defaults: the game uses one stage.
void sun_end_on_site(KyubuCpuContext*) {
    if (!g_faded) return;
    restore_stage0();
    g_faded->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    g_faded->SetTextureStageState(1, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    g_faded->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    g_faded->SetTextureStageState(1, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    g_faded->SetTextureStageState(1, D3DTSS_ALPHAARG2, D3DTA_CURRENT);
    g_faded->SetRenderState(D3DRS_TEXTUREFACTOR, 0xFFFFFFFF);
    g_faded = nullptr;
}

void cloud_on_site(KyubuCpuContext* ctx) {
    g_skip_cloud = false;
    if (!Events::get().has_subscribers("render.cloud", KY_SIDE_CLIENT)) return;
    const auto* gc = reinterpret_cast<const uint8_t*>(ctx->edi);
    const auto* model = *reinterpret_cast<const uint8_t* const*>(ctx->esp + kCloudModel);
    if (!gc || !model) return;
    KyubuCloudData d = {};
    d.size = sizeof d;
    std::memcpy(d.pos, reinterpret_cast<const void*>(ctx->esp + kCloudPlace), sizeof d.pos);
    // The model stands on its place: half its width and depth to each side, its height upward.
    const auto* m = reinterpret_cast<const float*>(ctx->esp + kCloudMatrix);
    const float scale = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
    int32_t size[3];
    std::memcpy(size, model + kModelSize, sizeof size);
    const float x = 0.5f * scale * static_cast<float>(size[0]), y = 0.5f * scale * static_cast<float>(size[1]),
                z = scale * static_cast<float>(size[2]);
    float mesh_radius;
    std::memcpy(&mesh_radius, gc + offsetof(cube_GameController, mesh_radius), sizeof mesh_radius);
    d.hidden_distance = kFogReach * mesh_radius + std::sqrt(x * x + y * y + z * z);
    g_skip_cloud = Events::get().emit("render.cloud", KY_SIDE_CLIENT, &d, sizeof d, true);
}

void CW_FASTCALL cloud_draw(void* model, void* edx) {
    const bool skip = g_skip_cloud;
    g_skip_cloud = false;
    if (!skip && g_cloud_draw_next) g_cloud_draw_next(model, edx);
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

void set_sky_events_for_test(CloudDrawFn draw, bool daylight, bool haze, bool sun_and_stars) {
    drop_haze_copies();
    g_haze_on = haze;
    g_sky_on = sun_and_stars;
    g_sun_shown = 1.0f;
    g_faded = nullptr;
    g_stars_stage = false;
    g_cloud_draw_next = draw;
    g_daylight_on = daylight;
    g_daylight_set = false;
    g_skip_cloud = false;
}

void install_draw_event_hooks() {
    if (g_lighting_hook || g_push_hook || g_cloud_hook) return;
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
        // The daylight is a member of that event, with a site of its own: without it the rest of the event still works.
        if (!available(Prim::daylight, &why)) {
            KINFO("drawing events: render.lighting has no daylight: %s", why.c_str());
        } else {
            const uintptr_t site = verified_symbol(kDaylightSite, &why);
            if (site && Hooks::get().hook_mid("kyubu", site, KY_SIDE_CLIENT, daylight_on_site, &g_daylight_hook, &why) == KY_OK)
                g_daylight_on = true;
            else
                KINFO("drawing events: render.lighting has no daylight: %s", why.c_str());
        }
        g_haze_on = available(Prim::haze, &why) && verified_symbol("cube::CubeShader::apply", &why) != 0;
        if (!g_haze_on) KINFO("drawing events: render.lighting has no haze: %s", why.c_str());
        // the end first: a start without it would leave the stages changed
        const uintptr_t sun_end = available(Prim::sun_and_stars, &why) ? verified_symbol(kSunEndSite, &why) : 0;
        const uintptr_t sun_start = sun_end ? verified_symbol(kSunStartSite, &why) : 0;
        const uintptr_t night = sun_start ? verified_symbol(kNightSkySite, &why) : 0;
        if (night && Hooks::get().hook_mid("kyubu", sun_end, KY_SIDE_CLIENT, sun_end_on_site, &g_sun_end_hook, &why) == KY_OK) {
            if (Hooks::get().hook_mid("kyubu", sun_start, KY_SIDE_CLIENT, sun_start_on_site, &g_sun_start_hook, &why) != KY_OK)
                g_sun_start_hook = 0;
            else if (Hooks::get().hook_mid("kyubu", night, KY_SIDE_CLIENT, night_sky_on_site, &g_night_hook, &why) == KY_OK)
                g_sky_on = true;
            else
                g_night_hook = 0;
        } else {
            g_sun_end_hook = 0;
        }
        if (!g_sky_on) KINFO("drawing events: render.lighting has no sun_and_stars: %s", why.c_str());
    }

    install_cloud_hook();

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
    // the call before the site that feeds it
    for (KyubuId* id : {&g_lighting_hook, &g_render_hook, &g_push_hook, &g_daylight_hook, &g_night_hook, &g_sun_start_hook, &g_sun_end_hook, &g_cloud_patch,
                        &g_cloud_hook}) {
        if (*id) Hooks::get().remove("kyubu", *id);
        *id = 0;
    }
    for (const char* event : {"render.lighting", "render.cloud", "particle.push"}) Events::get().set_unavailable(event, "");
    set_draw_event_nexts_for_test(nullptr, nullptr, nullptr);
    set_sky_events_for_test(nullptr, false);
}

}  // namespace kyubu::game
