// Creature visuals. cube::GameController::render draws each creature with one call of draw_creature(record, shader, matrix, arg3,
// ModelLoader, frame ms, colour, arg7, arg8, hide mask, arg10), and a stealthed one in a later pass:
//  - a tint: at the draw site the colour argument is pointed at a multiplied copy, so no other draw sees it;
//  - a copy: at the same site draw_creature is called again with the matrix moved and turned, a colour and opacity of its own and,
//    for another pose, the creature's mode and the record's time swapped for the call; the record is put back after it;
//  - a frozen pose: at draw_creature's join site the record's eased pose is saved once and written back at every draw;
//  - a marker: render draws a stunned creature's mark; the gate site is told the creature is stunned, the model site gives another
//    model and puts the stun time back, and the scale site caps the size;
//  - a part's transform: after a draw the record holds one matrix per part, in the space render draws in.
#include "creature_visuals.h"

#include <d3d9.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <map>
#include <mutex>
#include <vector>

#include "call.h"
#include "cubeworld/types.h"
#include "game.h"
#include "hooks.h"
#include "log.h"
#include "modmanager.h"
#include "symbols.h"

namespace kyubu::game {

namespace {

constexpr uintptr_t kRecord = 0x1498;             // the draw record inside the creature
constexpr uintptr_t kRecordTime = 4;              // its mode time, ms
constexpr uintptr_t kKeepFrom = 0x04, kKeepTo = 0x4EC;     // saved round a copy's draw: time, pose id, eased pose, matrices
constexpr uintptr_t kFreezeFrom = 0x10, kFreezeTo = 0x4EC; // what a frozen pose writes back
constexpr uintptr_t kMatrices = 0xEC, kMatrixBytes = 0x40; // one per part
constexpr uintptr_t kModelSize = 0x44;            // Model: three int32, voxels
constexpr uintptr_t kModelsAtMarkSite = 0x10C;    // from ESP at stun_mark_model_site: the ModelLoader
constexpr uintptr_t kShaderDeviceAt = 0x1C;
constexpr uint32_t kOriginAt = 0x1D8;             // GameController.render_origin
constexpr int kArgs = 10;                         // draw_creature's stack arguments, from [ESP] at a draw site
constexpr int kArgShader = 0, kArgMatrix = 1, kArgColour = 5;
constexpr int32_t kStunFloor = -3000;             // at or below it render draws no stun mark
constexpr float kStealthFade = 0.75f;             // render's later pass: opacity = 1 - this x stealth
constexpr float kStaleBlocks = 3.0f;              // a record whose root is farther from the creature was not drawn lately
constexpr double kUnit = 65536.0;

using DrawFn = void(__fastcall*)(void* record, void* edx, uint32_t, const float*, uint32_t, uint32_t, uint32_t, const float*, uint32_t,
                                 uint32_t, uint32_t, uint32_t);
using SetOpacityFn = void(__fastcall*)(void* shader, void* edx, float opacity);
using GetFn = void*(__fastcall*)(void* loader, void* edx, int32_t slot);

struct Tint {
    Mod* mod;
    float rgb[3];
};
struct Marker {
    Mod* mod;
    int32_t slot;
    float max_scale;
};
struct Copy {
    KyubuId id;
    Mod* mod;
    uint64_t source;
    KyubuCreatureCopy look;
};
struct Frozen {
    std::vector<Mod*> mods;
    std::vector<uint8_t> pose;   // empty until the first draw
};

std::mutex g_mu;
std::map<uint64_t, std::vector<Tint>> g_tints;     // by creature id
std::map<uint64_t, std::vector<Marker>> g_markers;
std::map<uint64_t, Frozen> g_frozen;
std::vector<Copy> g_copies;                        // in the order made
KyubuId g_next_copy = 1;
std::atomic<size_t> g_draw_hint{0}, g_mark_hint{0}, g_freeze_hint{0};

bool g_in_copy = false;          // render thread: a copy is being drawn
uintptr_t g_faked = 0;           // render thread: the creature whose stun time is 1 for this draw, and what it held
int32_t g_faked_stun = 0;
float g_colour[4];               // the tinted colour of the draw being made

VisualFnsForTest g_test = {};
bool g_testing = false;
KyubuId g_hooks[6] = {};

template <class T> T rd(uintptr_t a) { T v{}; std::memcpy(&v, reinterpret_cast<const void*>(a), sizeof v); return v; }
template <class T> void wr(uintptr_t a, T v) { std::memcpy(reinterpret_cast<void*>(a), &v, sizeof v); }

bool loaded(const Mod* m) { return m && m->state == ModState::Loaded; }

// Drops what unloaded mods left and counts what is left. Called with g_mu held.
void recount() {
    for (auto it = g_tints.begin(); it != g_tints.end();) it = it->second.empty() ? g_tints.erase(it) : std::next(it);
    for (auto it = g_markers.begin(); it != g_markers.end();) it = it->second.empty() ? g_markers.erase(it) : std::next(it);
    for (auto it = g_frozen.begin(); it != g_frozen.end();) it = it->second.mods.empty() ? g_frozen.erase(it) : std::next(it);
    g_draw_hint = g_tints.size() + g_copies.size();
    g_mark_hint = g_markers.size();
    g_freeze_hint = g_frozen.size();
}

template <class V> void drop_unloaded(V& v) {
    v.erase(std::remove_if(v.begin(), v.end(), [](const auto& e) { return !loaded(e.mod); }), v.end());
}

uintptr_t creature_address_id(uintptr_t creature) { return creature + offsetof(cube_Creature, id); }
uint64_t id_of(uintptr_t creature) { return rd<uint64_t>(creature_address_id(creature)); }
uintptr_t field(uintptr_t creature, size_t data_offset) { return creature + offsetof(cube_Creature, data) + data_offset; }

void set_opacity(uint32_t shader, float value) {
    if (g_testing) {
        g_test.set_opacity(reinterpret_cast<void*>(shader), value);
        return;
    }
    if (const SetOpacityFn fn = reinterpret_cast<SetOpacityFn>(verified_symbol("cube::CubeShader::setOpacity")))
        fn(reinterpret_cast<void*>(shader), nullptr, value);
}

void set_zwrite(uint32_t shader, bool on) {
    if (g_testing) {
        g_test.set_zwrite(on);
        return;
    }
    if (!shader) return;
    if (IDirect3DDevice9* dev = rd<IDirect3DDevice9*>(shader + kShaderDeviceAt)) dev->SetRenderState(D3DRS_ZWRITEENABLE, on ? TRUE : FALSE);
}

// The view matrix moved by (x, y, z) blocks in the world, before the view (as render moves the copies of a dash).
void move_matrix(float* m, float x, float y, float z) {
    for (int j = 0; j < 4; ++j) m[12 + j] += m[j] * x + m[4 + j] * y + m[8 + j] * z;
}

// The view matrix turned by `deg` (counter-clockwise from above) about the world point (cx, cy), before the view.
void turn_matrix(float* m, float deg, float cx, float cy) {
    if (deg == 0.0f) return;
    const float r = deg * 3.14159265f / 180.0f;
    const float c = std::cos(r), s = std::sin(r);
    const float tx = cx - (cx * c - cy * s), ty = cy - (cx * s + cy * c);
    for (int j = 0; j < 4; ++j) {
        const float a0 = m[j], a1 = m[4 + j];
        m[j] = c * a0 + s * a1;
        m[4 + j] = -s * a0 + c * a1;
        m[12 + j] += tx * a0 + ty * a1;
    }
}

void draw_copy(uintptr_t creature, const uint32_t* args, const KyubuCreatureCopy& look, bool later, const uint8_t* saved) {
    const uintptr_t record = creature + kRecord;
    float matrix[16];
    std::memcpy(matrix, reinterpret_cast<const void*>(args[kArgMatrix]), sizeof matrix);
    const cube_LongVector3 pos = rd<cube_LongVector3>(field(creature, offsetof(cube_CreatureData, pos)));
    move_matrix(matrix, (float)((double)(look.pos[0] - pos.x) / kUnit), (float)((double)(look.pos[1] - pos.y) / kUnit),
                (float)((double)(look.pos[2] - pos.z) / kUnit));
    // draw_creature takes no yaw: the matrix is turned about the root as the last draw left it, before the move.
    const float yaw = rd<float>(field(creature, offsetof(cube_CreatureData, body_yaw)));
    turn_matrix(matrix, look.yaw - yaw, rd<float>(record + kMatrices + 12 * sizeof(float)), rd<float>(record + kMatrices + 13 * sizeof(float)));

    const uintptr_t mode_at = field(creature, offsetof(cube_CreatureData, current_mode));
    const uint8_t mode = rd<uint8_t>(mode_at);
    if (look.mode >= 0) {
        wr<uint8_t>(mode_at, (uint8_t)look.mode);
        wr<uint32_t>(record + kRecordTime, look.mode_ms);
    }
    const float colour[4] = {look.color[0], look.color[1], look.color[2], 1.0f};
    const bool see_through = look.opacity < 1.0f;
    if (see_through || later) set_opacity(args[kArgShader], look.opacity);
    if (see_through) set_zwrite(args[kArgShader], false);

    uint32_t a[kArgs];
    std::memcpy(a, args, sizeof a);
    a[kArgMatrix] = reinterpret_cast<uint32_t>(matrix);
    a[kArgColour] = reinterpret_cast<uint32_t>(colour);
    g_in_copy = true;
    if (g_testing) {
        g_test.draw(reinterpret_cast<void*>(record), a);
    } else if (const DrawFn draw = reinterpret_cast<DrawFn>(verified_symbol("draw_creature"))) {
        draw(reinterpret_cast<void*>(record), nullptr, a[0], matrix, a[2], a[3], a[4], colour, a[6], a[7], a[8], a[9]);
    }
    g_in_copy = false;

    if (see_through) {
        if (!later) set_opacity(args[kArgShader], 1.0f);
        set_zwrite(args[kArgShader], true);
    }
    wr<uint8_t>(mode_at, mode);
    std::memcpy(reinterpret_cast<void*>(record + kKeepFrom), saved, kKeepTo - kKeepFrom);
}

// The copies and the tint of one creature at a draw site. `later`: render's pass for a stealthed creature, where the shader's
// opacity is that creature's, so every copy sets its own and the creature's is put back after them.
void at_draw_site(KyubuCpuContext* ctx, uintptr_t creature, bool later) {
    if (g_draw_hint == 0 || g_in_copy || !creature || !ctx->esp) return;
    uint32_t args[kArgs];
    std::memcpy(args, reinterpret_cast<const void*>(ctx->esp), sizeof args);
    if (!args[kArgMatrix] || !args[kArgColour]) return;
    const uint64_t id = id_of(creature);
    std::vector<KyubuCreatureCopy> copies;
    float tint[3] = {1.0f, 1.0f, 1.0f};
    bool tinted = false;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        drop_unloaded(g_copies);
        for (const Copy& c : g_copies)
            if (c.source == id) copies.push_back(c.look);
        auto t = g_tints.find(id);
        if (t != g_tints.end()) {
            drop_unloaded(t->second);
            for (const Tint& e : t->second) {
                for (int i = 0; i < 3; ++i) tint[i] *= e.rgb[i];
                tinted = true;
            }
        }
        recount();
    }
    if (!copies.empty()) {
        uint8_t saved[kKeepTo - kKeepFrom];
        std::memcpy(saved, reinterpret_cast<const void*>(creature + kRecord + kKeepFrom), sizeof saved);
        // the opaque ones first, then the see-through ones over them
        for (int pass = 0; pass < 2; ++pass)
            for (const KyubuCreatureCopy& c : copies)
                if ((c.opacity >= 1.0f) == (pass == 0)) draw_copy(creature, args, c, later, saved);
        if (later) set_opacity(args[kArgShader], 1.0f - kStealthFade * rd<float>(creature + offsetof(cube_Creature, stealth)));
    }
    if (tinted) {
        std::memcpy(g_colour, reinterpret_cast<const void*>(args[kArgColour]), sizeof g_colour);
        for (int i = 0; i < 3; ++i) g_colour[i] *= tint[i];
        wr<uint32_t>(ctx->esp + kArgColour * 4, reinterpret_cast<uint32_t>(g_colour));
    }
}

// The first marker of a creature, or null. Called with g_mu held.
const Marker* marker_of(uint64_t id) {
    auto it = g_markers.find(id);
    if (it == g_markers.end()) return nullptr;
    drop_unloaded(it->second);
    return it->second.empty() ? nullptr : &it->second.front();
}

bool marker_for(uintptr_t creature, Marker* out) {
    if (g_mark_hint == 0 || !creature) return false;
    std::lock_guard<std::mutex> lock(g_mu);
    const Marker* m = marker_of(id_of(creature));
    if (m) *out = *m;
    return m != nullptr;
}

// One entry per mod in a creature's list: `value` replaces this mod's, or goes at the end.
template <class V> void put(std::vector<V>& v, const V& value) {
    for (V& e : v)
        if (e.mod == value.mod) {
            e = value;
            return;
        }
    v.push_back(value);
}

template <class M> void take_out(M& map, uint64_t id, const Mod* mod) {
    auto it = map.find(id);
    if (it == map.end()) return;
    auto& v = it->second;
    v.erase(std::remove_if(v.begin(), v.end(), [&](const auto& e) { return e.mod == mod; }), v.end());
}

// ---- the calls ----------------------------------------------------------------------------------------------------------------

#define KY_VISUAL(prim, name)                          \
    GameCall g(self, prim, name);                      \
    if (!g) return g.result();                         \
    cube_Creature* cr = g.creature(creature);          \
    if (!cr) return g.result();

KyubuResult KYUBU_CALL k_set_tint(KyubuModHandle self, KyubuCreature creature, const float* rgb) {
    KY_VISUAL(Prim::creature_tint, "creature_set_tint")
    if (rgb)
        for (int i = 0; i < 3; ++i)
            if (!(std::isfinite(rgb[i]) && rgb[i] >= 0.0f && rgb[i] <= KY_TINT_MAX))
                return g.refuse(KY_E_INVALID_ARG, fmt("rgb[%d] is outside 0 to %g", i, KY_TINT_MAX));
    std::lock_guard<std::mutex> lock(g_mu);
    if (rgb)
        put(g_tints[cr->id], Tint{g.mod(), {rgb[0], rgb[1], rgb[2]}});
    else
        take_out(g_tints, cr->id, g.mod());
    recount();
    return KY_OK;
}

KyubuResult KYUBU_CALL k_marker_set(KyubuModHandle self, KyubuCreature creature, int32_t slot, float max_scale) {
    KY_VISUAL(Prim::creature_marker, "creature_marker_set")
    if (slot >= KY_MODEL_SLOT_MAX) return g.refuse(KY_E_INVALID_ARG, fmt("model_slot is %d, above %d", slot, KY_MODEL_SLOT_MAX - 1));
    if (!(std::isfinite(max_scale) && max_scale >= 0.0f)) return g.refuse(KY_E_INVALID_ARG, "max_scale is below 0 or not finite");
    std::lock_guard<std::mutex> lock(g_mu);
    if (slot >= 0)
        put(g_markers[cr->id], Marker{g.mod(), slot, max_scale});
    else
        take_out(g_markers, cr->id, g.mod());
    recount();
    return KY_OK;
}

KyubuResult KYUBU_CALL k_pose_freeze(KyubuModHandle self, KyubuCreature creature, int frozen) {
    KY_VISUAL(Prim::creature_pose_freeze, "creature_pose_freeze")
    std::lock_guard<std::mutex> lock(g_mu);
    if (frozen) {
        std::vector<Mod*>& mods = g_frozen[cr->id].mods;
        if (std::find(mods.begin(), mods.end(), g.mod()) == mods.end()) mods.push_back(g.mod());
    } else {
        auto it = g_frozen.find(cr->id);
        if (it != g_frozen.end()) {
            auto& mods = it->second.mods;
            mods.erase(std::remove(mods.begin(), mods.end(), g.mod()), mods.end());
        }
    }
    recount();
    return KY_OK;
}

std::string copy_problem(const KyubuCreatureCopy& c) {
    if (!std::isfinite(c.yaw)) return "yaw is not finite";
    for (int i = 0; i < 3; ++i)
        if (!(std::isfinite(c.color[i]) && c.color[i] >= 0.0f && c.color[i] <= KY_TINT_MAX)) return fmt("color[%d] is outside 0 to %g", i, KY_TINT_MAX);
    if (!(std::isfinite(c.opacity) && c.opacity >= 0.0f && c.opacity <= 1.0f)) return "opacity is outside 0 to 1";
    if (c.mode < -1 || c.mode > 255) return fmt("mode is %d, outside -1 to 255", c.mode);
    return std::string();
}

KyubuResult KYUBU_CALL k_copy_set(KyubuModHandle self, KyubuCreature creature, const KyubuCreatureCopy* look, KyubuId* id) {
    KY_VISUAL(Prim::creature_copy, "creature_copy_set")
    if (!look || look->size < sizeof(KyubuCreatureCopy)) return g.refuse(KY_E_INVALID_ARG, "copy is NULL or too small");
    if (!id) return g.refuse(KY_E_INVALID_ARG, "id is NULL");
    const std::string why = copy_problem(*look);
    if (!why.empty()) return g.refuse(KY_E_INVALID_ARG, why);
    std::lock_guard<std::mutex> lock(g_mu);
    drop_unloaded(g_copies);
    if (*id) {
        for (Copy& c : g_copies)
            if (c.id == *id && c.mod == g.mod()) {
                c.source = cr->id;
                c.look = *look;
                recount();
                return KY_OK;
            }
        return g.refuse(KY_E_NOT_FOUND, fmt("no copy %u of this mod", *id));
    }
    if (g_copies.size() >= KY_CREATURE_COPY_MAX) return g.refuse(KY_E_REFUSED, fmt("%u copies are drawn already", KY_CREATURE_COPY_MAX));
    *id = g_next_copy++;
    if (g_next_copy == 0) g_next_copy = 1;
    g_copies.push_back(Copy{*id, g.mod(), cr->id, *look});
    recount();
    return KY_OK;
}

KyubuResult KYUBU_CALL k_copy_remove(KyubuModHandle self, KyubuId id) {
    GameCall g(self, Prim::creature_copy, "creature_copy_remove");
    if (!g) return g.result();
    std::lock_guard<std::mutex> lock(g_mu);
    auto it = std::find_if(g_copies.begin(), g_copies.end(), [&](const Copy& c) { return c.id == id && c.mod == g.mod(); });
    if (it == g_copies.end()) return g.refuse(KY_E_NOT_FOUND, fmt("no copy %u of this mod", id));
    g_copies.erase(it);
    recount();
    return KY_OK;
}

// The offset in the draw record of the Model* a part is drawn with, or 0 where the record's place for it is not mapped.
uintptr_t part_model(uint32_t part) {
    switch (part) {
        case KY_PART_BODY: return 0xC4;
        case KY_PART_HEAD: return 0xBC;
        case KY_PART_HAND_A:
        case KY_PART_HAND_B: return 0xCC;
        case KY_PART_WEAPON: return 0xDC;
        default: return 0;
    }
}

KyubuResult KYUBU_CALL k_part_transform(KyubuModHandle self, KyubuCreature creature, uint32_t part, KyubuCreaturePart* out) {
    KY_VISUAL(Prim::creature_parts, "creature_part_transform")
    if (part >= KY_PART_COUNT) return g.refuse(KY_E_INVALID_ARG, fmt("part is %u, above %u", part, KY_PART_COUNT - 1));
    if (!out || out->size < sizeof(KyubuCreaturePart)) return g.refuse(KY_E_INVALID_ARG, "out is NULL or too small");
    const uintptr_t address = reinterpret_cast<uintptr_t>(cr);
    const uintptr_t record = address + kRecord;
    const uintptr_t global = verified_symbol("cube::game_controller");
    const uintptr_t gc = global ? rd<uintptr_t>(global) : 0;
    if (!gc) return KY_E_PHASE;
    if (rd<uint32_t>(record) != address) return KY_E_PHASE;   // never drawn
    const int64_t ox = rd<int64_t>(gc + kOriginAt), oy = rd<int64_t>(gc + kOriginAt + 8);
    const double origin[3] = {(double)ox, (double)oy, 0.0};
    const double at[3] = {(double)cr->data.pos.x, (double)cr->data.pos.y, (double)cr->data.pos.z};
    const float* root = reinterpret_cast<const float*>(record + kMatrices);
    for (int i = 0; i < 3; ++i)
        if (!(std::fabs((double)root[12 + i] * kUnit - origin[i] - at[i]) <= kStaleBlocks * kUnit)) return KY_E_PHASE;
    const float* m = reinterpret_cast<const float*>(record + kMatrices + part * kMatrixBytes);
    // a part the creature does not draw keeps a zero matrix
    if (m[0] == 0.0f && m[1] == 0.0f && m[2] == 0.0f) return KY_E_NOT_FOUND;
    std::memcpy(out->matrix, m, sizeof out->matrix);
    for (int i = 0; i < 3; ++i) out->pos[i] = (int64_t)((double)m[12 + i] * kUnit - origin[i]);
    std::memset(out->model_size, 0, sizeof out->model_size);
    if (const uintptr_t slot = part_model(part))
        if (const uint32_t model = rd<uint32_t>(record + slot)) std::memcpy(out->model_size, reinterpret_cast<const void*>(model + kModelSize), sizeof out->model_size);
    out->hand_scale = cr->data.appearance.hand_scale;
    out->weapon_scale = cr->data.appearance.weapon_scale;
    out->look_pitch = cr->data.look_pitch;
    return KY_OK;
}

}  // namespace

void visual_on_draw_site(KyubuCpuContext* ctx) { at_draw_site(ctx, ctx->esi, false); }
void visual_on_draw_site_c(KyubuCpuContext* ctx) { at_draw_site(ctx, ctx->ecx, true); }

void visual_on_join_site(KyubuCpuContext* ctx) {
    if (g_freeze_hint == 0 || g_in_copy) return;
    const uintptr_t record = ctx->edi;
    const uintptr_t creature = record ? rd<uint32_t>(record) : 0;
    if (!creature || record - creature != kRecord) return;
    std::lock_guard<std::mutex> lock(g_mu);
    auto it = g_frozen.find(id_of(creature));
    if (it == g_frozen.end()) return;
    auto& mods = it->second.mods;
    mods.erase(std::remove_if(mods.begin(), mods.end(), [](const Mod* m) { return !loaded(m); }), mods.end());
    if (mods.empty()) {
        recount();
        return;
    }
    std::vector<uint8_t>& pose = it->second.pose;
    void* const at = reinterpret_cast<void*>(record + kFreezeFrom);
    if (pose.empty()) {
        pose.resize(kFreezeTo - kFreezeFrom);
        std::memcpy(pose.data(), at, pose.size());
    } else {
        std::memcpy(at, pose.data(), pose.size());
    }
}

void visual_on_mark_gate(KyubuCpuContext* ctx) {
    Marker m;
    const uintptr_t creature = ctx->esi;
    if (!marker_for(creature, &m)) return;
    const uintptr_t stun = field(creature, offsetof(cube_CreatureData, stun_time));
    if (rd<int32_t>(stun) > kStunFloor) return;   // the game draws its own mark: the model site swaps it
    g_faked = creature;
    g_faked_stun = rd<int32_t>(stun);
    wr<int32_t>(stun, 1);
}

void visual_on_mark_model(KyubuCpuContext* ctx) {
    if (g_faked) {
        wr<int32_t>(field(g_faked, offsetof(cube_CreatureData, stun_time)), g_faked_stun);
        g_faked = 0;
    }
    Marker m;
    if (!marker_for(ctx->esi, &m)) return;
    void* model = nullptr;
    if (g_testing) {
        model = g_test.model_get(m.slot);
    } else {
        const GetFn get = reinterpret_cast<GetFn>(verified_symbol("ModelLoader::get"));
        const uint32_t models = rd<uint32_t>(ctx->esp + kModelsAtMarkSite);
        if (get && models) model = get(reinterpret_cast<void*>(models), nullptr, m.slot);
    }
    if (model) ctx->eax = reinterpret_cast<uint32_t>(model);
}

void visual_on_mark_scale(KyubuCpuContext* ctx) {
    Marker m;
    if (!marker_for(ctx->esi, &m) || m.max_scale <= 0.0f) return;
    if (ctx->xmm[0].f32[0] > m.max_scale) ctx->xmm[0].f32[0] = m.max_scale;
}

void creature_visuals_drop(uint64_t id) {
    if (g_draw_hint == 0 && g_mark_hint == 0 && g_freeze_hint == 0) return;
    std::lock_guard<std::mutex> lock(g_mu);
    g_tints.erase(id);
    g_markers.erase(id);
    g_frozen.erase(id);
    g_copies.erase(std::remove_if(g_copies.begin(), g_copies.end(), [&](const Copy& c) { return c.source == id; }), g_copies.end());
    recount();
}

void creature_visuals_world_exit() {
    std::lock_guard<std::mutex> lock(g_mu);
    g_tints.clear();
    g_markers.clear();
    g_frozen.clear();
    g_copies.clear();
    g_faked = 0;
    recount();
}

void set_visual_fns_for_test(const VisualFnsForTest* fns) {
    g_testing = fns != nullptr;
    g_test = fns ? *fns : VisualFnsForTest{};
}

void install_creature_visual_hooks() {
    if (g_hooks[0] || g_hooks[2] || g_hooks[3]) return;
    std::string why;
    int n = 0;
    // `optional`: a candidate site, hooked when it resolves
    auto mid = [&](const char* site, void (*fn)(KyubuCpuContext*), KyubuId* id, bool optional) {
        const uintptr_t a = optional ? SymbolTable::get().addr(site) : verified_symbol(site, &why);
        if (a && Hooks::get().hook_mid("kyubu", a, KY_SIDE_CLIENT, fn, id, &why) == KY_OK) {
            ++n;
            return true;
        }
        *id = 0;
        if (!optional) KERROR("creature visuals: cannot hook %s: %s", site, why.c_str());
        return false;
    };
    if (available(Prim::creature_tint, &why) || available(Prim::creature_copy, &why)) {
        mid("creature_draw_site", visual_on_draw_site, &g_hooks[0], false);
        mid("creature_draw_site_c", visual_on_draw_site_c, &g_hooks[1], true);
    } else {
        KINFO("creature visuals: tints and copies are off: %s", why.c_str());
    }
    if (available(Prim::creature_pose_freeze, &why))
        mid("draw_creature_join_site", visual_on_join_site, &g_hooks[2], false);
    else
        KINFO("creature visuals: frozen poses are off: %s", why.c_str());
    if (available(Prim::creature_marker, &why)) {
        // the model site first: the gate fakes a stun that only the model site puts back
        if (mid("stun_mark_model_site", visual_on_mark_model, &g_hooks[3], false))
            mid("stun_mark_gate_site", visual_on_mark_gate, &g_hooks[4], false);
        mid("stun_mark_scale_site", visual_on_mark_scale, &g_hooks[5], true);
    } else {
        KINFO("creature visuals: markers are off: %s", why.c_str());
    }
    KINFO("creature visuals: installed at %d sites", n);
}

void remove_creature_visual_hooks() {
    for (KyubuId& id : g_hooks) {
        if (id) Hooks::get().remove("kyubu", id);
        id = 0;
    }
}

void fill_creature_visuals(KyubuApi& a) {
    a.creature_set_tint = k_set_tint;
    a.creature_marker_set = k_marker_set;
    a.creature_pose_freeze = k_pose_freeze;
    a.creature_copy_set = k_copy_set;
    a.creature_copy_remove = k_copy_remove;
    a.creature_part_transform = k_part_transform;
}

}  // namespace kyubu::game
