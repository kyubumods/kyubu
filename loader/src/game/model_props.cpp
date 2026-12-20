// The model_props primitive (docs/game-api.md, "Model props"): groups of the mods' own models, kept by the loader and drawn from
// its own place in the render_draw hook (run_draw_callbacks), so that all mods together take none of the KY_DRAW_CALLBACK_MAX slots.
//
// Each frame, for each prop: the draw origin split (whole units first: a float cannot hold a world position), a distance and a
// behind-the-camera cull, the game's row-vector matrix, the light of the open blocks over its footprint (read a few props a frame in
// turn, under the World's lock), and render_model_draw_look's draw. A model id is looked up in kyubu:models every frame, so a world's
// id map that renumbers the slots (registry.remapped) needs nothing more.
#include "model_props.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <mutex>

#include "call.h"
#include "game.h"
#include "log.h"
#include "modmanager.h"
#include "registry.h"
#include "render_draw.h"
#include "terrain.h"
#include "world.h"

namespace kyubu::game {

namespace {

constexpr uint32_t kMinSize = offsetof(KyubuModelProp, shininess) + sizeof(float);
constexpr uint32_t kFlags = KY_PROP_XF | KY_PROP_GLOW | KY_PROP_BLOCK_LIGHT | KY_PROP_PIVOT;
constexpr float kCullDefault = 200.0f, kCullMax = 400.0f;   // blocks
constexpr float kBoundsDefault = 3.0f, kBoundsMax = 64.0f;  // blocks
constexpr float kNear2 = 16.0f;            // within 4 blocks of the camera, a prop behind it is drawn all the same
constexpr int kDarkLight = 5;              // the game's least light of an open block
constexpr size_t kLightReads = 24;         // props of a group whose light is read each frame (Draconix's number)
constexpr int kFootprintMax = 4;           // blocks a side of the footprint read for a prop's light
constexpr int kCostFrames = 300;
constexpr uintptr_t kModelSizeAt = 0x44;   // Model: three int32, voxels (as creature_part_transform reads it)

struct Prop {
    KyubuModelProp p;   // `model` is null: the id is the group's models[model]
    uint32_t model;
    float light;        // the block light last read, 0 to 1
};

struct Group {
    Mod* mod;            // the owner: its groups go when it is no longer loaded
    bool structure;      // the structures' key space (model_props_set_structure), apart from the mod's own
    uint64_t key;
    float cull, bounds;
    std::vector<std::string> models;
    std::vector<uint8_t> missing_logged;   // per model: "not in kyubu:models" said once
    std::vector<Prop> props;
    size_t light_next = 0;
};

std::mutex g_mu;
std::vector<Group> g_groups;   // under g_mu; the game thread draws them, prop_group_set and the zone thread set them
size_t g_total = 0;            // props in all groups (under g_mu)

// The cost, measured once a session over the first frames that drew any prop (game thread).
bool g_cost_logged = false;
int g_cost_frames = 0;
int64_t g_cost_props = 0;
double g_cost_ms = 0.0;

bool mod_loaded(const Mod* m) { return m && m->state == ModState::Loaded; }
bool finite(float v) { return std::isfinite(v); }
bool in_unit(float v) { return std::isfinite(v) && v >= 0.0f && v <= 1.0f; }

// The model's axes in blocks: row i is the image of the model's axis i.
void linear(const KyubuModelProp& p, float l[3][3]) {
    if (p.flags & KY_PROP_XF) {
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) l[i][j] = p.xf[i * 3 + j];
        return;
    }
    const float c = std::cos(p.yaw) * p.scale, s = std::sin(p.yaw) * p.scale;
    const float r[3][3] = {{c, s, 0.0f}, {-s, c, 0.0f}, {0.0f, 0.0f, p.scale}};
    std::memcpy(l, r, sizeof r);
}

void pivot_of(const KyubuModelProp& p, const int32_t size[3], float out[3]) {
    if (p.flags & KY_PROP_PIVOT) {
        for (int i = 0; i < 3; ++i) out[i] = p.pivot[i];
        return;
    }
    out[0] = float(size[0]) * 0.5f;
    out[1] = float(size[1]) * 0.5f;
    out[2] = 0.0f;
}

// "" when prop i is good.
std::string check_prop(const KyubuModelProp& p, uint32_t i) {
    if (p.size < kMinSize) return fmt("prop %u: size is %u, below %u", i, p.size, kMinSize);
    if (p.flags & ~kFlags) return fmt("prop %u: flags has unknown bits 0x%X", i, p.flags & ~kFlags);
    if (!p.model || !p.model[0]) return fmt("prop %u: model is NULL or empty", i);
    if (!finite(p.yaw)) return fmt("prop %u: yaw is not finite", i);
    if (p.flags & KY_PROP_XF) {
        for (int k = 0; k < 9; ++k)
            if (!finite(p.xf[k])) return fmt("prop %u: xf[%d] is not finite", i, k);
    } else if (!finite(p.scale) || !(p.scale > 0.0f)) {
        return fmt("prop %u: scale is %g", i, p.scale);
    }
    if (p.flags & KY_PROP_PIVOT)
        for (int k = 0; k < 3; ++k)
            if (!finite(p.pivot[k])) return fmt("prop %u: pivot[%d] is not finite", i, k);
    if (!in_unit(p.opacity)) return fmt("prop %u: opacity is %g, outside 0 to 1", i, p.opacity);
    if (!in_unit(p.shininess)) return fmt("prop %u: shininess is %g, outside 0 to 1", i, p.shininess);
    return "";
}

Group* find(const Mod* mod, bool structure, uint64_t key) {
    for (Group& g : g_groups)
        if (g.mod == mod && g.structure == structure && g.key == key) return &g;
    return nullptr;
}

void erase(const Mod* mod, bool structure, uint64_t key) {
    auto it = std::find_if(g_groups.begin(), g_groups.end(),
                           [&](const Group& g) { return g.mod == mod && g.structure == structure && g.key == key; });
    if (it == g_groups.end()) return;
    g_total -= it->props.size();
    g_groups.erase(it);
}

// Builds the group (the props copied, the model ids interned). Under g_mu.
void store(Mod* mod, bool structure, uint64_t key, const KyubuModelProp* props, uint32_t count, float cull, float bounds) {
    erase(mod, structure, key);
    if (count == 0) return;
    Group g{mod, structure, key, cull, bounds, {}, {}, {}, 0};
    g.props.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        Prop n{};
        std::memcpy(&n.p, &props[i], std::min<size_t>(props[i].size, sizeof n.p));
        n.p.size = sizeof n.p;
        n.p.model = nullptr;
        const std::string id = props[i].model;
        auto at = std::find(g.models.begin(), g.models.end(), id);
        n.model = uint32_t(at - g.models.begin());
        if (at == g.models.end()) g.models.push_back(id);
        n.light = float(kDarkLight) / 255.0f;
        g.props.push_back(n);
    }
    g.missing_logged.assign(g.models.size(), 0);
    g_total += g.props.size();
    g_groups.push_back(std::move(g));
}

KyubuResult KYUBU_CALL k_prop_group_set(KyubuModHandle self, uint64_t key, const KyubuModelProp* props, uint32_t count,
                                        const KyubuPropGroup* group) {
    GameCall g(self, Prim::model_props, "prop_group_set");   // client-only (kSideRules), game thread, a world loaded
    if (!g) return g.result();
    if (!props && count) return g.refuse(KY_E_INVALID_ARG, fmt("props is NULL with count %u", count));
    float cull = kCullDefault, bounds = kBoundsDefault;
    if (group) {
        if (group->size < sizeof(KyubuPropGroup)) return g.refuse(KY_E_INVALID_ARG, fmt("group->size is %u, below %u", group->size, (unsigned)sizeof(KyubuPropGroup)));
        if (!finite(group->cull) || group->cull < 0.0f || group->cull > kCullMax)
            return g.refuse(KY_E_INVALID_ARG, fmt("group->cull is %g, outside 0 to %g", group->cull, kCullMax));
        if (!finite(group->bounds) || group->bounds < 0.0f || group->bounds > kBoundsMax)
            return g.refuse(KY_E_INVALID_ARG, fmt("group->bounds is %g, outside 0 to %g", group->bounds, kBoundsMax));
        if (group->cull > 0.0f) cull = group->cull;
        if (group->bounds > 0.0f) bounds = group->bounds;
    }
    if (count > KY_PROP_GROUP_MAX) return g.refuse(KY_E_REFUSED, fmt("%u props, at most %u in a group", count, KY_PROP_GROUP_MAX));
    Mod* mod = g.mod();
    const std::string ns = mod->id + ":";
    for (uint32_t i = 0; i < count; ++i) {
        const std::string why = check_prop(props[i], i);
        if (!why.empty()) return g.refuse(KY_E_INVALID_ARG, why);
        // the mod's own models and the game's (cubeworld:), never another mod's
        if (std::strncmp(props[i].model, ns.c_str(), ns.size()) != 0 && std::strncmp(props[i].model, "cubeworld:", 10) != 0)
            return g.refuse(KY_E_NAMESPACE, fmt("prop %u: model \"%s\" is another mod's: only \"%s\" and \"cubeworld:\" models", i,
                                                props[i].model, ns.c_str()));
    }
    std::lock_guard<std::mutex> lock(g_mu);
    const Group* old = find(mod, false, key);
    const size_t after = g_total - (old ? old->props.size() : 0) + count;
    if (after > KY_PROP_MAX)
        return g.refuse(KY_E_REFUSED, fmt("%u props would be alive with these, at most %u in all", (unsigned)after, KY_PROP_MAX));
    store(mod, false, key, props, count, cull, bounds);
    return KY_OK;
}

KyubuResult KYUBU_CALL k_prop_group_remove(KyubuModHandle self, uint64_t key) {
    GameCall g(self, Prim::model_props, "prop_group_remove");
    if (!g) return g.result();
    std::lock_guard<std::mutex> lock(g_mu);
    if (!find(g.mod(), false, key))
        return g.refuse(KY_E_NOT_FOUND, fmt("no group %llu of this mod", (unsigned long long)key));
    erase(g.mod(), false, key);
    return KY_OK;
}

// A model of a group, looked up for this frame.
struct FrameModel {
    int32_t slot = -1;
    int32_t size[3] = {0, 0, 0};
};

// The light of the open blocks whose middles lie in the prop's footprint (the block of its pivot when none does), at the height
// of its bottom: as the terrain's faces there are shaded. False, the light kept, when none is open or loaded.
bool read_light(const cube_World* w, const KyubuModelProp& p, const int32_t size[3], float* out) {
    float l[3][3], pv[3];
    linear(p, l);
    pivot_of(p, size, pv);
    const double pos[3] = {double(p.pos[0]) / 65536.0, double(p.pos[1]) / 65536.0, double(p.pos[2]) / 65536.0};
    double lo[3] = {1e30, 1e30, 1e30}, hi[3] = {-1e30, -1e30, -1e30};
    for (int c = 0; c < 4; ++c) {   // the bottom's four corners, voxels -> blocks
        const float v[3] = {(c & 1) ? float(size[0]) : 0.0f, (c & 2) ? float(size[1]) : 0.0f, 0.0f};
        for (int j = 0; j < 3; ++j) {
            const double x = pos[j] + (v[0] - pv[0]) * l[0][j] + (v[1] - pv[1]) * l[1][j] + (v[2] - pv[2]) * l[2][j];
            lo[j] = std::min(lo[j], x);
            hi[j] = std::max(hi[j], x);
        }
    }
    int64_t from[2], to[2];
    for (int j = 0; j < 2; ++j) {
        from[j] = int64_t(std::ceil(lo[j] - 0.5));
        to[j] = int64_t(std::floor(hi[j] - 0.5));
        if (to[j] < from[j]) from[j] = to[j] = int64_t(std::floor(pos[j]));
        if (to[j] - from[j] >= kFootprintMax) {   // a wide model: the blocks round its middle
            const int64_t mid = (from[j] + to[j]) / 2;
            from[j] = mid - kFootprintMax / 2 + 1;
            to[j] = from[j] + kFootprintMax - 1;
        }
    }
    const int32_t z = int32_t(std::floor(lo[2] + 0.5));
    int sum = 0, open = 0;
    for (int64_t y = from[1]; y <= to[1]; ++y)
        for (int64_t x = from[0]; x <= to[0]; ++x) {
            KyubuBlock b{};
            if (terrain_block(w, int32_t(x), int32_t(y), z, &b) != KY_OK) continue;
            const uint32_t kind = b.type & KY_BLOCK_KIND_MASK;
            if (kind != KY_BLOCK_AIR && kind != KY_BLOCK_WATER) continue;
            sum += std::max<int>(b.color[0], kDarkLight);
            ++open;
        }
    if (!open) return false;
    *out = float(sum / open) / 255.0f;
    return true;
}

void log_missing(Group& g, uint32_t m) {
    if (g.missing_logged[m]) return;
    g.missing_logged[m] = 1;
    KWARN("model props: %s's %s %llu names model \"%s\", which kyubu:models does not hold: its props are not drawn",
          g.mod ? g.mod->id.c_str() : "?", g.structure ? "structure group" : "group", (unsigned long long)g.key, g.models[m].c_str());
}

}  // namespace

void fill_model_props(KyubuApi& a) {
    a.prop_group_set = k_prop_group_set;
    a.prop_group_remove = k_prop_group_remove;
}

void prop_matrix(const KyubuModelProp& p, const int32_t size[3], const int64_t origin[2], float out[16]) {
    float l[3][3], pv[3];
    linear(p, l);
    pivot_of(p, size, pv);
    // whole units first: a float cannot hold a world position
    const float at[3] = {float(double(p.pos[0] + origin[0]) / 65536.0), float(double(p.pos[1] + origin[1]) / 65536.0),
                         float(double(p.pos[2]) / 65536.0)};
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) out[i * 4 + j] = l[i][j];
        out[i * 4 + 3] = 0.0f;
    }
    for (int j = 0; j < 3; ++j) out[12 + j] = at[j] - (pv[0] * l[0][j] + pv[1] * l[1][j] + pv[2] * l[2][j]);
    out[15] = 1.0f;
}

bool model_props_any() {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_total > 0;
}

void draw_model_props(const KyubuDrawFrame& f) {
    if (f.size < offsetof(KyubuDrawFrame, origin) + sizeof f.origin) return;
    // the World's lock before g_mu, the order prop_group_set takes them in; the light reads need it
    WorldAccess world(Prim::terrain, KY_SIDE_CLIENT);
    std::lock_guard<std::mutex> lock(g_mu);
    for (auto it = g_groups.begin(); it != g_groups.end();) {
        if (mod_loaded(it->mod)) {
            ++it;
            continue;
        }
        g_total -= it->props.size();
        it = g_groups.erase(it);
    }
    if (g_groups.empty()) return;
    const auto started = g_cost_logged ? std::chrono::steady_clock::time_point{} : std::chrono::steady_clock::now();
    int drawn = 0;
    KyubuResult failed = KY_OK;
    std::string failed_why;
    std::vector<FrameModel> models;
    for (Group& g : g_groups) {
        models.assign(g.models.size(), FrameModel{});
        for (size_t m = 0; m < g.models.size(); ++m) {
            uint32_t slot = 0;
            if (Registries::get().lookup("kyubu:models", g.models[m], &slot) != KY_OK) {
                log_missing(g, uint32_t(m));
                continue;
            }
            const void* model = frame_model(int32_t(slot));
            if (!model) continue;   // the slot holds nothing (yet): skipped without a log, as a remapped slot
            models[m].slot = int32_t(slot);
            std::memcpy(models[m].size, static_cast<const char*>(model) + kModelSizeAt, sizeof models[m].size);
        }
        if (world) {   // a zone can load after its group is set, so the lights are read again in turn
            for (size_t i = 0, n = std::min(kLightReads, g.props.size()); i < n; ++i) {
                Prop& p = g.props[g.light_next];
                g.light_next = (g.light_next + 1) % g.props.size();
                if (!(p.p.flags & KY_PROP_BLOCK_LIGHT) || (p.p.flags & KY_PROP_GLOW) || models[p.model].slot < 0) continue;
                read_light(world.world(), p.p, models[p.model].size, &p.light);
            }
        }
        const float cull2 = g.cull * g.cull;
        for (const Prop& p : g.props) {
            const FrameModel& m = models[p.model];
            if (m.slot < 0) continue;
            const float dx = float(double(p.p.pos[0] + f.origin[0]) / 65536.0) - f.eye[0];
            const float dy = float(double(p.p.pos[1] + f.origin[1]) / 65536.0) - f.eye[1];
            const float dz = float(double(p.p.pos[2]) / 65536.0) - f.eye[2];
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 > cull2) continue;
            if (d2 > kNear2 && dx * f.forward[0] + dy * f.forward[1] + dz * f.forward[2] < -g.bounds) continue;
            float mat[16];
            prop_matrix(p.p, m.size, f.origin, mat);
            KyubuModelLook look{};
            look.size = sizeof look;
            look.flags = KY_MODEL_LOOK_CHUNK_LIGHTS;
            look.opacity = p.p.opacity;
            look.block_light = (p.p.flags & KY_PROP_GLOW) || !(p.p.flags & KY_PROP_BLOCK_LIGHT) ? 1.0f : p.light;
            look.shininess = p.p.shininess;
            look.light_block[0] = int32_t(p.p.pos[0] >> 16);
            look.light_block[1] = int32_t(p.p.pos[1] >> 16);
            std::string why;
            const KyubuResult r = frame_draw_look(m.slot, mat, look, &why);
            if (r == KY_OK) {
                ++drawn;
            } else {
                failed = r;
                failed_why = why;
            }
        }
    }
    if (!g_cost_logged && (drawn > 0 || failed != KY_OK)) {
        g_cost_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        g_cost_props += drawn;
        if (++g_cost_frames == kCostFrames || failed != KY_OK) {
            g_cost_logged = true;
            KINFO("model props: %.0f props a frame took %.2f ms a frame over %d frames (%u props in %u groups%s%s)",
                  double(g_cost_props) / g_cost_frames, g_cost_ms / g_cost_frames, g_cost_frames, (unsigned)g_total,
                  (unsigned)g_groups.size(), failed != KY_OK ? "; a draw failed: " : "", failed != KY_OK ? failed_why.c_str() : "");
        }
    }
}

void model_props_world_exit() {
    std::lock_guard<std::mutex> lock(g_mu);
    if (g_total) KINFO("model props: the world was left; %u prop(s) in %u group(s) ended", (unsigned)g_total, (unsigned)g_groups.size());
    g_groups.clear();
    g_total = 0;
}

void model_props_drop_mod(const std::string& mod_id) {
    std::lock_guard<std::mutex> lock(g_mu);
    for (auto it = g_groups.begin(); it != g_groups.end();) {
        if (!it->mod || it->mod->id != mod_id) {
            ++it;
            continue;
        }
        g_total -= it->props.size();
        it = g_groups.erase(it);
    }
}

void model_props_set_structure(Mod* owner, uint64_t key, const std::vector<KyubuModelProp>& props) {
    std::lock_guard<std::mutex> lock(g_mu);
    const Group* old = find(owner, true, key);
    const size_t after = g_total - (old ? old->props.size() : 0) + props.size();
    if (props.size() > KY_PROP_GROUP_MAX || after > KY_PROP_MAX) {
        KWARN("model props: a structure of %s has %u model props in one zone: refused (at most %u in a group, %u in all)",
              owner ? owner->id.c_str() : "?", (unsigned)props.size(), KY_PROP_GROUP_MAX, KY_PROP_MAX);
        return;
    }
    store(owner, true, key, props.data(), uint32_t(props.size()), kCullDefault, kBoundsDefault);
}

unsigned model_prop_count_for_test() {
    std::lock_guard<std::mutex> lock(g_mu);
    return (unsigned)g_total;
}

float model_prop_light_for_test(const std::string& mod_id, uint64_t key, uint32_t index) {
    std::lock_guard<std::mutex> lock(g_mu);
    for (const Group& g : g_groups)
        if (g.mod && g.mod->id == mod_id && !g.structure && g.key == key) return index < g.props.size() ? g.props[index].light : -1.0f;
    return -1.0f;
}

void model_props_reset_log_for_test() {
    g_cost_logged = false;
    g_cost_frames = 0;
    g_cost_props = 0;
    g_cost_ms = 0.0;
}

}  // namespace kyubu::game
