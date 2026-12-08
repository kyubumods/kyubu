// sky_far_proto: probe sky-far-0720. Can a mod draw something large and far in the sky?
// A 550-block magenta square 350 blocks over the player, with a cyan one 8 blocks under it (the depth buffer must keep them
// apart), is drawn at KY_DRAW_AFTER_WORLD at one distance after another, the camera aimed at it. "far: shot <blocks>" tells the
// replay to take a picture. The projection's near, far and field of view are read from its matrix and logged. Then the call
// that draws each of the game's clouds is taken out and the same view is pictured again ("far: bare <blocks>").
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
// cube::GameController (cube-0x51EA955E, mapping/types/core.toml): the camera's angles in degrees, the angles the mouse
// turns toward, and the distance behind the player.
constexpr size_t kRotation = 0x1A4, kRotationTarget = 0x1B0, kDistance = 0x1C0;
constexpr float kRadians = 3.14159265f / 180.0f;
constexpr float kSide = 550.0f, kUp = 350.0f, kGap = 8.0f;
constexpr int kStart = 450;   // the world has loaded and the camera has settled
constexpr int kHold = 600;    // World steps a distance is held: wide gaps, so a picture is taken before the view changes
constexpr int kShotAt = 150, kStripAt = 300, kBareAt = 450;
// The cloud loop's Model::draw call in cube::GameController::render (cube-0x51EA955E): 0x4B1A42, the function at 0x4AC260.
constexpr uintptr_t kCloudCall = 0x4B1A42 - 0x4AC260;
constexpr int kDistances[] = {150, 600, 1200, 1500, 1900, 2300};
constexpr int kCount = int(sizeof kDistances / sizeof *kDistances);

kyubu::Mod* g_mod = nullptr;
int g_steps = 0, g_index = -1, g_draws = 0;
bool g_registered = false, g_logged = false, g_done = false;
int64_t g_base[3] = {};   // the player's place at the start
float g_dir[2] = {0.0f, 1.0f};
float g_yaw = 0.0f;

uint8_t* controller() {
    static const uintptr_t global = g_mod->symbol("cube::game_controller");
    return global ? *reinterpret_cast<uint8_t**>(global) : nullptr;
}

// Takes the cloud draw call out (five NOPs; it is a thiscall with nothing on the stack) or puts it back.
bool clouds(bool drawn) {
    static uint8_t original[5];
    static bool taken = false;
    const uintptr_t render = g_mod->symbol("cube::GameController::render"), model_draw = g_mod->symbol("Model::draw");
    if (!render || !model_draw) return false;
    uint8_t* at = reinterpret_cast<uint8_t*>(render + kCloudCall);
    if (drawn != taken) return true;
    uint8_t bytes[5] = {0x90, 0x90, 0x90, 0x90, 0x90};
    if (!drawn) {
        int32_t rel = 0;
        std::memcpy(&rel, at + 1, 4);
        if (at[0] != 0xE8 || reinterpret_cast<uintptr_t>(at) + 5 + rel != model_draw) return false;
        std::memcpy(original, at, 5);
    } else {
        std::memcpy(bytes, original, 5);
    }
    DWORD old = 0;
    if (!VirtualProtect(at, 5, PAGE_EXECUTE_READWRITE, &old)) return false;
    std::memcpy(at, bytes, 5);
    VirtualProtect(at, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, 5);
    taken = !drawn;
    return true;
}

struct Vertex {
    float x, y, z;
    D3DCOLOR colour;
};

void square(IDirect3DDevice9* dev, const float c[3], float side, D3DCOLOR colour) {
    const float h = side / 2;
    const Vertex v[4] = {{c[0] - h, c[1] - h, c[2], colour}, {c[0] + h, c[1] - h, c[2], colour},
                         {c[0] - h, c[1] + h, c[2], colour}, {c[0] + h, c[1] + h, c[2], colour}};
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(Vertex));
}

void KYUBU_CALL draw(const KyubuDrawFrame* f, void*) {
    if (g_index < 0 || g_done) return;
    KyubuRenderData r = {};
    if (g_mod->api()->render_get(g_mod->handle(), &r) != KY_OK || !r.device) return;
    IDirect3DDevice9* dev = static_cast<IDirect3DDevice9*>(r.device);

    const float d = float(kDistances[g_index]);
    // World units and the origin are added as integers: a float cannot hold a world position.
    const float c[3] = {float(double(g_base[0] + f->origin[0]) / kUnits) + g_dir[0] * d,
                        float(double(g_base[1] + f->origin[1]) / kUnits) + g_dir[1] * d,
                        float(double(g_base[2]) / kUnits) + kUp};
    if (!g_logged) {
        g_logged = true;
        const float* p = f->projection;
        // A D3D perspective in row vectors: depth = p[10] * z + p[14] over w = p[11] * z.
        const double a = p[10] / p[11], b = p[14];
        const double znear = -b / a, zfar = b / (1.0 - a);
        const float view_depth = (c[0] - f->eye[0]) * f->forward[0] + (c[1] - f->eye[1]) * f->forward[1] + (c[2] - f->eye[2]) * f->forward[2];
        g_mod->info("far: at %d: projection p0 %.4f p5 %.4f p10 %.6f p11 %.1f p14 %.6f, near %.3f far %.1f, fov up %.1f, centre depth %.1f",
                    int(d), p[0], p[5], p[10], p[11], p[14], znear, zfar, 2.0 * std::atan(1.0 / p[5]) / kRadians, view_depth);
    }

    IDirect3DStateBlock9* saved = nullptr;
    if (FAILED(dev->CreateStateBlock(D3DSBT_ALL, &saved)) || !saved) return;
    dev->SetVertexShader(nullptr);
    dev->SetPixelShader(nullptr);
    dev->SetTexture(0, nullptr);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetRenderState(D3DRS_CLIPPING, TRUE);
    dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    dev->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);
    D3DMATRIX world = {};
    world._11 = world._22 = world._33 = world._44 = 1.0f;
    dev->SetTransform(D3DTS_WORLD, &world);
    dev->SetTransform(D3DTS_VIEW, reinterpret_cast<const D3DMATRIX*>(f->view));
    dev->SetTransform(D3DTS_PROJECTION, reinterpret_cast<const D3DMATRIX*>(f->projection));

    // The nearer (lower) square first: where the depth buffer cannot tell them apart, magenta shows through the cyan.
    const float low[3] = {c[0], c[1], c[2] - kGap};
    square(dev, low, kSide / 2, D3DCOLOR_XRGB(0, 230, 230));
    square(dev, c, kSide, D3DCOLOR_XRGB(230, 0, 230));
    saved->Apply();
    saved->Release();
    ++g_draws;
}

// The camera in the player's head, looking along g_yaw and up at the square's centre.
void aim(int distance) {
    uint8_t* gc = controller();
    if (!gc) return;
    const float up = std::atan2(kUp, float(distance)) / kRadians;
    float* target = reinterpret_cast<float*>(gc + kRotationTarget);
    target[0] = 90.0f - up;
    target[1] = 0.0f;
    target[2] = g_yaw;
    *reinterpret_cast<float*>(gc + kDistance) = 0.0f;
}

void step() {
    if (g_done) return;
    kyubu::Mod& m = *g_mod;
    if (!g_registered) {
        KyubuId id = 0;
        const KyubuResult res = m.render_draw_register_at(KY_DRAW_AFTER_WORLD, draw, nullptr, &id);
        g_registered = true;
        m.info("far: registered %d", int(res));
    }
    if (++g_steps < kStart) return;
    const int t = g_steps - kStart;
    if (t == 0) {
        KyubuCreature player = 0;
        KyubuCreatureInfo info = {};
        info.size = sizeof info;
        KyubuCamera camera = {};
        camera.size = sizeof camera;
        if (m.creature_player(player) != KY_OK || m.creature_get(player, info) != KY_OK || !controller() ||
            m.api()->camera_get(m.handle(), &camera) != KY_OK) {
            g_done = true;
            m.error("far: no player or camera");
            return;
        }
        for (int i = 0; i < 3; ++i) g_base[i] = info.pos[i];
        g_yaw = reinterpret_cast<float*>(controller() + kRotation)[2];
        const float flat = std::hypot(camera.forward[0], camera.forward[1]);
        if (flat > 0.01f) g_dir[0] = camera.forward[0] / flat, g_dir[1] = camera.forward[1] / flat;
        m.info("far: from %.1f %.1f %.1f, heading %.3f %.3f", info.pos[0] / kUnits, info.pos[1] / kUnits, info.pos[2] / kUnits, g_dir[0], g_dir[1]);
    }
    const int index = t / kHold;
    if (index >= kCount) {
        g_done = true;
        clouds(true);
        m.info("far: done, %d draws", g_draws);
        return;
    }
    if (index != g_index) {
        g_index = index;
        g_logged = false;
        clouds(true);
    }
    aim(kDistances[index]);
    if (t % kHold == kShotAt) m.info("far: shot %d", kDistances[index]);
    if (t % kHold == kStripAt && !clouds(false)) m.error("far: the cloud call is not where it was expected");
    if (t % kHold == kBareAt) m.info("far: bare %d", kDistances[index]);
}

}  // namespace

struct SkyFarProto {
    explicit SkyFarProto(kyubu::Mod& m) : mod(m) {
        g_mod = &m;
        m.on("sim.world_step", [](KyubuEvent&) { step(); });
    }
    kyubu::Mod& mod;
};

KYUBU_MOD("sky_far_proto", KY_SIDE_CLIENT, SkyFarProto)
