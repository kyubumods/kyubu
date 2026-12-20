// The render_draw primitive: per-frame callbacks for mods at the end of the plant pass and after
// the world (render_draw_register_at).
//
// cube::GameController::render draws the terrain chunks and their near plants in one loop, then resets the lights. plantPassEndSite
// is just after that, once a frame, with the shader already set up for the world: a model drawn there is lit and fogged as a plant is
// (probe plant-draw-site, mods-dev/plant_draw_proto). EDI is the GameController, ESP+0x79C the view matrix, +0x74C the projection, +0x73C the
// tint; the shader is at GameController+0x800580 and the ModelLoader at +0x300.
//
// After the world: the game clears the depth buffer once a frame, between the world and the interface, so a hook of the device's
// Clear (put on at the first plant pass that has such a callback) runs those with the plant pass's matrices.
#include "render_draw.h"

#include <d3d9.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

#include "call.h"
#include "game.h"
#include "guard.h"
#include "hooks.h"
#include "log.h"
#include "model_props.h"
#include "modmanager.h"
#include "registry.h"
#include "symbols.h"

namespace kyubu::game {

namespace {

constexpr const char* kEndSite = "cube::GameController::plantPassEndSite";
constexpr uint32_t kShaderAt = 0x800580, kLoaderAt = 0x300;
constexpr uint32_t kViewAt = 0x79C, kProjectionAt = 0x74C, kTintAt = 0x73C;
constexpr uint32_t kOriginAt = 0x1D8;   // GameController.render_origin: x and y, int64, minus the camera's focus
// What a model needs to be lit as the terrain round it (render and the shader's point-light setter at 0x448F10, 07-20 build).
constexpr uint32_t kShaderDeviceAt = 0x1C, kShaderShininessRegAt = 0x58, kShaderLightPosRegAt = 0x68, kShaderLightColourRegAt = 0x6C;
constexpr uint32_t kViewDistanceAt = 0x2DC, kChunksAt = 0x2E0;   // GameController: chunks per side, and the array of side * side chunks
constexpr uint32_t kChunkSize = 0x268, kChunkPosAt = 0x18, kChunkLightPosAt = 0x78, kChunkLightColourAt = 0x178;
constexpr uint32_t kFrameLightPosAt = 0x3A14, kFrameLightColourAt = 0x37D4;   // ESP at plantPassEndSite: the lights it has just set
constexpr uint32_t kMapOpenAt = 0x8006E4;   // GameController.map_open: render draws the world from above as the map
constexpr uint32_t kClearSlot = 43;         // IDirect3DDevice9::Clear in the device's vtable
constexpr int kShaderLights = 10;   // the shader's point lights, of the 16 a chunk keeps

using GetFn = void*(__fastcall*)(void* loader, void* edx, int32_t slot);
using SetColourFn = void(__fastcall*)(void* shader, void* edx, const float* colour);
using SetOpacityFn = void(__fastcall*)(void* shader, void* edx, float opacity);
using SetMatricesFn = void(__fastcall*)(void* shader, void* edx, const float* w, const float* v, const float* p);
using DrawFn = void(__fastcall*)(void* model, void* edx);

struct Callback {
    KyubuId id;
    Mod* mod;
    KyubuDrawFn fn;
    void* user;
    uint32_t stage;
};

std::mutex g_mu;
std::vector<Callback> g_callbacks;
KyubuId g_next_id = 1;
KyubuId g_hook = 0;

// The frame being drawn: render_model_draw is allowed only inside a callback and with this frame.
const KyubuDrawFrame* g_frame = nullptr;
uintptr_t g_gc = 0;
DrawFnsForTest g_test = {};
bool g_testing = false;

template <class T> T rd(uintptr_t a) { T v{}; std::memcpy(&v, reinterpret_cast<void*>(a), sizeof v); return v; }

// The plant pass's frame, kept for the callbacks after the world. Game thread.
struct Kept {
    bool on = false;
    KyubuDrawFrame frame;
    float view[16], projection[16], tint[4];
};
Kept g_kept;
bool g_after = false;   // the callbacks being run are those after the world

using ClearFn = HRESULT(WINAPI*)(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD);
ClearFn g_clear_next = nullptr;
KyubuId g_clear_hook = 0;

HRESULT WINAPI clear_hook(IDirect3DDevice9* dev, DWORD count, const D3DRECT* rects, DWORD flags, D3DCOLOR color, float z,
                          DWORD stencil) {
    // Once a frame: a later depth-only clear finds nothing kept, so nothing is drawn over the interface.
    if (g_kept.on && flags == D3DCLEAR_ZBUFFER && count == 0 && !rects) run_after_world_callbacks();
    return g_clear_next(dev, count, rects, flags, color, z, stencil);
}

void hook_clear(uintptr_t gc) {
    static bool failed = false;
    if (g_clear_hook || failed || !gc) return;
    const uintptr_t shader = rd<uint32_t>(gc + kShaderAt);
    IDirect3DDevice9* dev = shader ? rd<IDirect3DDevice9*>(shader + kShaderDeviceAt) : nullptr;
    if (!dev) return;
    std::string why;
    if (Hooks::get().hook_vtable("kyubu", dev, kClearSlot, reinterpret_cast<void*>(&clear_hook), kLoaderPriority,
                                 reinterpret_cast<void**>(&g_clear_next), &g_clear_hook, &why) != KY_OK) {
        g_clear_hook = 0;
        failed = true;
        KERROR("render_draw: nothing is drawn after the world: cannot hook the device's Clear: %s", why.c_str());
    }
}

bool mod_loaded(const Mod* m) { return m && m->state == ModState::Loaded; }

// What render_model_draw_look has changed in the shader this frame. Game thread, inside the callbacks.
constexpr int64_t kFrameLights = -1;
const float* g_frame_light_pos = nullptr;
const float* g_frame_light_colour = nullptr;
bool g_look_set = false;
float g_look_shininess = 0.0f;
int64_t g_look_lights = kFrameLights;   // the chunk whose lights are in the shader

void set_shininess(void* shader, float value) {
    if (value == g_look_shininess) return;
    g_look_shininess = value;
    if (g_testing) {
        if (g_test.set_shininess) g_test.set_shininess(value);
        return;
    }
    const uintptr_t s = reinterpret_cast<uintptr_t>(shader);
    const float v[4] = {value, 0.0f, 0.0f, 0.0f};
    rd<IDirect3DDevice9*>(s + kShaderDeviceAt)->SetPixelShaderConstantF(rd<uint32_t>(s + kShaderShininessRegAt), v, 1);
}

void set_lights(void* shader, const float* positions, const float* colours) {
    if (!positions || !colours) return;
    if (g_testing) {
        if (g_test.set_lights) g_test.set_lights(positions, colours);
        return;
    }
    const uintptr_t s = reinterpret_cast<uintptr_t>(shader);
    IDirect3DDevice9* dev = rd<IDirect3DDevice9*>(s + kShaderDeviceAt);
    float rgba[kShaderLights][4];   // the game keeps vec3 colours, the shader's registers are vec4
    for (int i = 0; i < kShaderLights; ++i) {
        for (int k = 0; k < 3; ++k) rgba[i][k] = colours[i * 3 + k];
        rgba[i][3] = 0.0f;
    }
    dev->SetVertexShaderConstantF(rd<uint32_t>(s + kShaderLightPosRegAt), positions, kShaderLights);
    dev->SetVertexShaderConstantF(rd<uint32_t>(s + kShaderLightColourRegAt), rgba[0], kShaderLights);
}

// The chunk holding a world block, or 0 when it is not the one loaded in its slot of the grid.
uintptr_t chunk_at(uintptr_t gc, int32_t x, int32_t y) {
    if (!gc || x < 0 || y < 0) return 0;
    const int32_t side = rd<int32_t>(gc + kViewDistanceAt);
    const uintptr_t chunks = rd<uintptr_t>(gc + kChunksAt);
    if (side <= 0 || !chunks) return 0;
    const int32_t cx = x >> 5, cy = y >> 5;
    const uintptr_t chunk = chunks + uintptr_t((cy % side) * side + cx % side) * kChunkSize;
    if (rd<int32_t>(chunk + kChunkPosAt) != cx || rd<int32_t>(chunk + kChunkPosAt + 4) != cy) return 0;
    return chunk;
}

// Back to what the game set for the frame: no shimmer, the frame's lights, full opacity, the frame's colour.
void look_restore(void* shader) {
    if (!g_look_set) return;
    g_look_set = false;
    set_shininess(shader, 0.0f);
    if (g_look_lights != kFrameLights) {
        set_lights(shader, g_frame_light_pos, g_frame_light_colour);
        g_look_lights = kFrameLights;
    }
    if (g_testing) {
        g_test.set_opacity(1.0f);
        g_test.set_colour(g_frame->tint);
        return;
    }
    const SetOpacityFn opac = reinterpret_cast<SetOpacityFn>(verified_symbol("cube::CubeShader::setOpacity"));
    const SetColourFn colour = reinterpret_cast<SetColourFn>(verified_symbol("cube::CubeShader::setColour"));
    if (opac) opac(shader, nullptr, 1.0f);
    if (colour) colour(shader, nullptr, g_frame->tint);
}

KyubuResult add_callback(GameCall& g, uint32_t stage, KyubuDrawFn fn, void* user, KyubuId* out_id) {
    if (!fn) return g.refuse(KY_E_INVALID_ARG, "fn is NULL");
    if (!out_id) return g.refuse(KY_E_INVALID_ARG, "out_id is NULL");
    std::lock_guard<std::mutex> lock(g_mu);
    if (g_callbacks.size() >= KY_DRAW_CALLBACK_MAX)
        return g.refuse(KY_E_REFUSED, fmt("%u draw callbacks are registered already", KY_DRAW_CALLBACK_MAX));
    Callback c{g_next_id++, g.mod(), fn, user, stage};
    if (g_next_id == 0) g_next_id = 1;
    g_callbacks.push_back(c);
    *out_id = c.id;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_register(KyubuModHandle self, KyubuDrawFn fn, void* user, KyubuId* out_id) {
    GameCall g(self, Prim::render_draw, "render_draw_register");   // client-only (kSideRules)
    if (!g) return g.result();
    return add_callback(g, KY_DRAW_AFTER_PLANTS, fn, user, out_id);
}

KyubuResult KYUBU_CALL k_register_at(KyubuModHandle self, uint32_t stage, KyubuDrawFn fn, void* user, KyubuId* out_id) {
    GameCall g(self, Prim::render_draw, "render_draw_register_at");
    if (!g) return g.result();
    if (stage > KY_DRAW_AFTER_WORLD) return g.refuse(KY_E_INVALID_ARG, fmt("stage is %u, above %u", stage, KY_DRAW_AFTER_WORLD));
    return add_callback(g, stage, fn, user, out_id);
}

KyubuResult KYUBU_CALL k_unregister(KyubuModHandle self, KyubuId id) {
    GameCall g(self, Prim::render_draw, "render_draw_unregister");
    if (!g) return g.result();
    std::lock_guard<std::mutex> lock(g_mu);
    const Mod* mod = g.mod();
    auto it = std::find_if(g_callbacks.begin(), g_callbacks.end(), [&](const Callback& c) { return c.id == id && c.mod == mod; });
    if (it == g_callbacks.end()) return g.refuse(KY_E_NOT_FOUND, fmt("no draw callback %u of this mod", id));
    g_callbacks.erase(it);
    return KY_OK;
}

KyubuResult KYUBU_CALL k_model_draw(KyubuModHandle self, const KyubuDrawFrame* frame, int32_t slot, const float* world, float opacity) {
    GameCall g(self, Prim::render_draw, "render_model_draw");
    if (!g) return g.result();
    if (!g_frame || frame != g_frame) return g.refuse(KY_E_PHASE, "not inside a draw callback with the frame it was given");
    if (g_after) return g.refuse(KY_E_PHASE, "the game's shader is not set up after the world: models are drawn after the plants");
    if (slot < 0 || slot >= KY_MODEL_SLOT_MAX) return g.refuse(KY_E_INVALID_ARG, fmt("model_slot is %d, outside 0 to %d", slot, KY_MODEL_SLOT_MAX - 1));
    if (!world) return g.refuse(KY_E_INVALID_ARG, "world is NULL");
    for (int i = 0; i < 16; ++i)
        if (!std::isfinite(world[i])) return g.refuse(KY_E_INVALID_ARG, fmt("world[%d] is not finite", i));
    if (!std::isfinite(opacity) || opacity < 0.0f || opacity > 1.0f) return g.refuse(KY_E_INVALID_ARG, fmt("opacity is %g, outside 0 to 1", opacity));

    if (g_testing) {
        void* model = g_test.model_get(slot);
        if (!model) return g.refuse(KY_E_NOT_FOUND, fmt("model slot %d holds no model", slot));
        look_restore(nullptr);
        g_test.set_opacity(opacity);
        g_test.set_colour(frame->tint);
        g_test.set_matrices(world, frame->view, frame->projection);
        g_test.draw(model);
        return KY_OK;
    }
    const GetFn get = reinterpret_cast<GetFn>(verified_symbol("ModelLoader::get"));
    const SetOpacityFn opac = reinterpret_cast<SetOpacityFn>(verified_symbol("cube::CubeShader::setOpacity"));
    const SetColourFn colour = reinterpret_cast<SetColourFn>(verified_symbol("cube::CubeShader::setColour"));
    const SetMatricesFn mats = reinterpret_cast<SetMatricesFn>(verified_symbol("cube::CubeShader::setMatrices"));
    const DrawFn draw = reinterpret_cast<DrawFn>(verified_symbol("Model::draw"));
    void* shader = reinterpret_cast<void*>(rd<uint32_t>(g_gc + kShaderAt));
    if (!get || !opac || !colour || !mats || !draw || !shader) return g.refuse(KY_E_UNAVAILABLE, "a draw function or the shader is missing");
    void* model = get(reinterpret_cast<void*>(g_gc + kLoaderAt), nullptr, slot);
    if (!model) return g.refuse(KY_E_NOT_FOUND, fmt("model slot %d holds no model", slot));
    look_restore(shader);
    opac(shader, nullptr, opacity);
    colour(shader, nullptr, frame->tint);
    mats(shader, nullptr, world, frame->view, frame->projection);
    draw(model, nullptr);
    return KY_OK;
}

bool in_unit(float v) { return std::isfinite(v) && v >= 0.0f && v <= 1.0f; }

// render_model_draw_look's draw, its arguments checked: inside the callbacks, with the frame being drawn.
KyubuResult draw_look(const KyubuDrawFrame* frame, int32_t slot, const float* world, const KyubuModelLook* look, std::string* why) {
    GetFn get = nullptr;
    SetOpacityFn opac = nullptr;
    SetColourFn colour = nullptr;
    SetMatricesFn mats = nullptr;
    DrawFn draw = nullptr;
    void* shader = nullptr;
    void* model = nullptr;
    if (g_testing) {
        model = g_test.model_get(slot);
    } else {
        get = reinterpret_cast<GetFn>(verified_symbol("ModelLoader::get"));
        opac = reinterpret_cast<SetOpacityFn>(verified_symbol("cube::CubeShader::setOpacity"));
        colour = reinterpret_cast<SetColourFn>(verified_symbol("cube::CubeShader::setColour"));
        mats = reinterpret_cast<SetMatricesFn>(verified_symbol("cube::CubeShader::setMatrices"));
        draw = reinterpret_cast<DrawFn>(verified_symbol("Model::draw"));
        shader = reinterpret_cast<void*>(rd<uint32_t>(g_gc + kShaderAt));
        if (!get || !opac || !colour || !mats || !draw || !shader) {
            *why = "a draw function or the shader is missing";
            return KY_E_UNAVAILABLE;
        }
        model = get(reinterpret_cast<void*>(g_gc + kLoaderAt), nullptr, slot);
    }
    if (!model) {
        *why = fmt("model slot %d holds no model", slot);
        return KY_E_NOT_FOUND;
    }

    // The shader scales the sun and ambient by the vertex alpha times this colour's alpha. A model's vertices have alpha 1, so the block's light goes here.
    const float lit[4] = {frame->tint[0], frame->tint[1], frame->tint[2], frame->tint[3] * look->block_light};
    int64_t lights = kFrameLights;
    const float* light_pos = g_frame_light_pos;
    const float* light_colour = g_frame_light_colour;
    if (look->flags & KY_MODEL_LOOK_CHUNK_LIGHTS) {
        if (const uintptr_t chunk = chunk_at(g_gc, look->light_block[0], look->light_block[1])) {
            lights = int64_t(chunk);
            light_pos = reinterpret_cast<const float*>(chunk + kChunkLightPosAt);
            light_colour = reinterpret_cast<const float*>(chunk + kChunkLightColourAt);
        }
    }
    g_look_set = true;
    set_shininess(shader, look->shininess);
    if (lights != g_look_lights) {
        set_lights(shader, light_pos, light_colour);
        g_look_lights = lights;
    }
    if (g_testing) {
        g_test.set_opacity(look->opacity);
        g_test.set_colour(lit);
        g_test.set_matrices(world, frame->view, frame->projection);
        g_test.draw(model);
        return KY_OK;
    }
    opac(shader, nullptr, look->opacity);
    colour(shader, nullptr, lit);
    mats(shader, nullptr, world, frame->view, frame->projection);
    draw(model, nullptr);
    return KY_OK;
}

KyubuResult KYUBU_CALL k_model_draw_look(KyubuModHandle self, const KyubuDrawFrame* frame, int32_t slot, const float* world, const KyubuModelLook* look) {
    GameCall g(self, Prim::render_draw, "render_model_draw_look");
    if (!g) return g.result();
    if (!g_frame || frame != g_frame) return g.refuse(KY_E_PHASE, "not inside a draw callback with the frame it was given");
    if (g_after) return g.refuse(KY_E_PHASE, "the game's shader is not set up after the world: models are drawn after the plants");
    if (slot < 0 || slot >= KY_MODEL_SLOT_MAX) return g.refuse(KY_E_INVALID_ARG, fmt("model_slot is %d, outside 0 to %d", slot, KY_MODEL_SLOT_MAX - 1));
    if (!world) return g.refuse(KY_E_INVALID_ARG, "world is NULL");
    for (int i = 0; i < 16; ++i)
        if (!std::isfinite(world[i])) return g.refuse(KY_E_INVALID_ARG, fmt("world[%d] is not finite", i));
    if (!look || look->size < sizeof(KyubuModelLook)) return g.refuse(KY_E_INVALID_ARG, "look is NULL or too small");
    if (look->flags & ~KY_MODEL_LOOK_CHUNK_LIGHTS) return g.refuse(KY_E_INVALID_ARG, "look has an unknown flag");
    if (!in_unit(look->opacity) || !in_unit(look->block_light) || !in_unit(look->shininess))
        return g.refuse(KY_E_INVALID_ARG, "look's opacity, block_light and shininess must be 0 to 1");

    std::string why;
    const KyubuResult r = draw_look(frame, slot, world, look, &why);
    return r == KY_OK ? r : g.refuse(r, why);
}

void on_end_site(KyubuCpuContext* ctx) {
    run_draw_callbacks(ctx->edi, reinterpret_cast<const float*>(ctx->esp + kViewAt), reinterpret_cast<const float*>(ctx->esp + kProjectionAt),
                       reinterpret_cast<const float*>(ctx->esp + kTintAt), reinterpret_cast<const float*>(ctx->esp + kFrameLightPosAt),
                       reinterpret_cast<const float*>(ctx->esp + kFrameLightColourAt));
}

}  // namespace

void* frame_model(int32_t slot) {
    if (!g_frame || g_after || slot < 0 || slot >= KY_MODEL_SLOT_MAX) return nullptr;
    if (g_testing) return g_test.model_get(slot);
    const GetFn get = reinterpret_cast<GetFn>(verified_symbol("ModelLoader::get"));
    return get && g_gc ? get(reinterpret_cast<void*>(g_gc + kLoaderAt), nullptr, slot) : nullptr;
}

KyubuResult frame_draw_look(int32_t slot, const float world[16], const KyubuModelLook& look, std::string* why) {
    std::string unused;
    if (!why) why = &unused;
    if (!g_frame || g_after) {
        *why = "outside the plant pass's draw";
        return KY_E_PHASE;
    }
    return draw_look(g_frame, slot, world, &look, why);
}

void fill_render_draw(KyubuApi& a) {
    a.render_draw_register = k_register;
    a.render_draw_register_at = k_register_at;
    a.render_draw_unregister = k_unregister;
    a.render_model_draw = k_model_draw;
    a.render_model_draw_look = k_model_draw_look;
}

void run_draw_callbacks(uintptr_t gc, const float* view, const float* proj, const float* tint, const float* light_positions,
                        const float* light_colours) {
    const bool props = model_props_any();   // the loader's own draw: every mod's model props, before the callbacks
    std::vector<Callback> run;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (g_callbacks.empty() && !props) return;
        g_callbacks.erase(std::remove_if(g_callbacks.begin(), g_callbacks.end(), [](const Callback& c) { return !mod_loaded(c.mod); }),
                          g_callbacks.end());
        run = g_callbacks;   // a callback may register or unregister: that takes effect next frame
    }
    const bool after = std::any_of(run.begin(), run.end(), [](const Callback& c) { return c.stage == KY_DRAW_AFTER_WORLD; });
    run.erase(std::remove_if(run.begin(), run.end(), [](const Callback& c) { return c.stage != KY_DRAW_AFTER_PLANTS; }), run.end());
    g_kept.on = false;
    if ((run.empty() && !after && !props) || !view || !proj || !tint) return;

    KyubuDrawFrame f{};
    f.size = sizeof f;
    f.view = view;
    f.projection = proj;
    f.tint = tint;
    for (int i = 0; i < 3; ++i)   // the eye: minus the translation row turned by the view's rotation
        f.eye[i] = -(view[12] * view[4 * i] + view[13] * view[4 * i + 1] + view[14] * view[4 * i + 2]);
    // the game's projection has [11] = +1 and looks along +z of the view (probe plant-draw-site); a -1 one looks along -z
    const float facing = proj[11] > 0.0f ? 1.0f : -1.0f;
    f.forward[0] = view[2] * facing;
    f.forward[1] = view[6] * facing;
    f.forward[2] = view[10] * facing;
    if (gc) {
        f.origin[0] = rd<int64_t>(gc + kOriginAt);
        f.origin[1] = rd<int64_t>(gc + kOriginAt + 8);
        uint8_t map = 0;
        if (safe_read(gc + kMapOpenAt, &map, 1) && map) f.flags |= KY_DRAW_FRAME_MAP;
    }
    if (after) {
        g_kept.on = true;
        g_kept.frame = f;
        std::memcpy(g_kept.view, view, sizeof g_kept.view);
        std::memcpy(g_kept.projection, proj, sizeof g_kept.projection);
        std::memcpy(g_kept.tint, tint, sizeof g_kept.tint);
        if (!g_testing) hook_clear(gc);
    }
    g_frame = &f;
    g_gc = gc;
    g_frame_light_pos = light_positions;
    g_frame_light_colour = light_colours;
    g_look_set = false;
    g_look_shininess = 0.0f;
    g_look_lights = kFrameLights;
    if (props) draw_model_props(f);
    for (const Callback& c : run) c.fn(&f, c.user);
    if (g_look_set) look_restore(g_testing ? nullptr : reinterpret_cast<void*>(rd<uint32_t>(gc + kShaderAt)));
    g_frame = nullptr;
}

void run_after_world_callbacks() {
    if (!g_kept.on) return;
    g_kept.on = false;
    std::vector<Callback> run;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        for (const Callback& c : g_callbacks)
            if (c.stage == KY_DRAW_AFTER_WORLD && mod_loaded(c.mod)) run.push_back(c);
    }
    KyubuDrawFrame f = g_kept.frame;
    f.view = g_kept.view;
    f.projection = g_kept.projection;
    f.tint = g_kept.tint;
    g_frame = &f;
    g_after = true;
    for (const Callback& c : run) c.fn(&f, c.user);
    g_after = false;
    g_frame = nullptr;
}

// render draws every item lying on the ground with the model ModelLoader::itemModel gives and reads that model without a test:
// an item whose kind has no model (a subtype the game does not have, left in a save) crashes the game. groundItemModelSite is
// just after that call: EAX the model, ESI the item, EDI the GameController.
constexpr const char* kGroundSite = "cube::GameController::groundItemModelSite";
constexpr int32_t kBagSlot = 2396;   // a vanilla model, when the registry has no missing-content one
KyubuId g_ground_hook = 0;
void* (__fastcall* g_ground_get)(void* loader, void* edx, int32_t slot) = nullptr;

void on_ground_item_model(KyubuCpuContext* ctx) {
    if (ctx->eax) return;
    void* loader = reinterpret_cast<void*>(static_cast<uintptr_t>(ctx->edi) + kLoaderAt);
    uint32_t slot = 0;
    void* model = nullptr;
    if (Registries::get().lookup("kyubu:models", "kyubu:missing", &slot) == KY_OK) model = g_ground_get(loader, nullptr, (int32_t)slot);
    if (!model) model = g_ground_get(loader, nullptr, kBagSlot);
    ctx->eax = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(model));
    static uint32_t last = ~0u;   // once per kind in a row: the site runs every frame
    const uint8_t* item = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(ctx->esi));
    const uint32_t kind = item[0] | (item[1] << 8);
    if (kind != last) {
        last = kind;
        KWARN("an item on the ground has no model (type %u, sub_type %u): drawn as missing content", item[0], item[1]);
    }
}

void install_ground_item_guard() {
    if (g_ground_hook) return;
    std::string why;
    g_ground_get = reinterpret_cast<decltype(g_ground_get)>(verified_symbol("ModelLoader::get", &why));
    const uintptr_t site = g_ground_get ? verified_symbol(kGroundSite, &why) : 0;
    if (!site || Hooks::get().hook_mid("kyubu", site, KY_SIDE_CLIENT, on_ground_item_model, &g_ground_hook, &why) != KY_OK) {
        g_ground_hook = 0;
        KINFO("ground items: the missing-model guard is off: %s", why.c_str());
        return;
    }
    KINFO("ground items: the missing-model guard is installed");
}

void install_render_draw_hook() {
    if (g_hook) return;
    std::string why;
    if (!available(Prim::render_draw, &why)) {
        KINFO("render_draw: the draw hook is off: %s", why.c_str());
        return;
    }
    const uintptr_t site = verified_symbol(kEndSite, &why);
    if (!site || Hooks::get().hook_mid("kyubu", site, KY_SIDE_CLIENT, on_end_site, &g_hook, &why) != KY_OK) {
        g_hook = 0;
        KERROR("render_draw: the draw hook is off: cannot hook %s: %s", kEndSite, why.c_str());
        return;
    }
    KINFO("render_draw: installed at %s", kEndSite);
}

void remove_render_draw_hook() {
    if (g_ground_hook) Hooks::get().remove("kyubu", g_ground_hook);
    g_ground_hook = 0;
    if (g_hook) Hooks::get().remove("kyubu", g_hook);
    if (g_clear_hook) Hooks::get().remove("kyubu", g_clear_hook);
    g_hook = g_clear_hook = 0;
    g_kept.on = false;
}

unsigned draw_callback_count_for_test() {
    std::lock_guard<std::mutex> lock(g_mu);
    return (unsigned)g_callbacks.size();
}

void set_draw_fns_for_test(const DrawFnsForTest* fns) {
    g_testing = fns != nullptr;
    g_test = fns ? *fns : DrawFnsForTest{};
}

}  // namespace kyubu::game
