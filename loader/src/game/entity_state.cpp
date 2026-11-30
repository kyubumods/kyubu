// The entity_state primitive: reading a creature's verified state.
#include <algorithm>
#include <cmath>
#include <cstddef>

#include "call.h"
#include "creature_flags.h"
#include "game.h"
#include "handles.h"
#include "log.h"
#include "pet.h"
#include "symbols.h"
#include "cubeworld/functions.h"

namespace kyubu::game {

namespace {

// The smallest KyubuCreatureInfo a caller can pass: `size` and `entity_type`.
constexpr uint32_t kInfoMinSize = offsetof(KyubuCreatureInfo, entity_type) + sizeof(uint32_t);

KyubuResult KYUBU_CALL k_creature_get(KyubuModHandle self, KyubuCreature c, KyubuCreatureInfo* out) {
    GameCall g(self, Prim::entity_state, "creature_get");
    if (!g) return g.result();
    if (!out || out->size < kInfoMinSize)
        return g.refuse(KY_E_INVALID_ARG, out ? fmt("out->size is %u, below %u", out->size, kInfoMinSize) : "out is NULL");
    const cube_Creature* cr = g.creature(c);
    if (!cr) return g.result();
    const cube_CreatureData& d = cr->data;
    KyubuCreatureInfo info = {};
    info.entity_type = d.entity_type;
    info.id = (int64_t)cr->id;
    info.pos[0] = d.pos.x;
    info.pos[1] = d.pos.y;
    info.pos[2] = d.pos.z;
    info.body_yaw = d.body_yaw;
    info.hp = d.hp;
    info.level = d.level;
    info.hostile_type = d.hostile_type;
    info.flags = creature_flags_of(cr->id);
    if (out->size > offsetof(KyubuCreatureInfo, max_hp) && available(Prim::creature_detail)) {
        const cw_cube_Creature_maxHp_fn max_hp = (cw_cube_Creature_maxHp_fn)verified_symbol(CW_SYM_cube_Creature_maxHp);
        if (max_hp) info.max_hp = max_hp(const_cast<cube_Creature*>(cr), nullptr);
        info.hp_multiplier = d.max_hp_multiplier;
        info.xp = d.current_xp;
        info.owner_id = (int64_t)d.parent_owner;
        info.pet_id = (int64_t)cr->pet_id;
    }
    // what fits in the caller's struct, after its own `size`
    const uint32_t n = std::min<uint32_t>(out->size, sizeof info);
    memcpy((char*)out + sizeof(uint32_t), (const char*)&info + sizeof(uint32_t), n - sizeof(uint32_t));
    return KY_OK;
}

KyubuResult KYUBU_CALL k_creature_player(KyubuModHandle self, KyubuCreature* out) {
    if (out) *out = 0;
    GameCall g(self, Prim::entity_state, "creature_player");   // client-only (kSideRules)
    if (!g) return g.result();
    if (!out) return g.refuse(KY_E_INVALID_ARG, "out is NULL");
    cube_Creature* player = g.world()->local_player;
    if (!player) return g.refuse(KY_E_PHASE, "no world is loaded (the World has no local player yet)");
    const KyubuCreature h = g.handle(player);
    if (!h) return g.result();
    *out = h;
    return KY_OK;
}

// The creature with a game id, as a handle on the calling side: how the server side reaches the player, which only the
// client side has a handle of.
KyubuResult KYUBU_CALL k_creature_find(KyubuModHandle self, int64_t id, KyubuCreature* out) {
    if (out) *out = 0;
    GameCall g(self, Prim::entity_state, "creature_find");
    if (!g) return g.result();
    if (!out) return g.refuse(KY_E_INVALID_ARG, "out is NULL");
    if (!g.need(Prim::handles)) return g.result();
    cube_Creature* c = creature_by_id(g.world(), (uint64_t)id);
    if (!c) return g.refuse(KY_E_NOT_FOUND, fmt("no creature with id %lld in this side's World", (long long)id));
    const KyubuCreature h = g.handle(c);
    if (!h) return g.result();
    *out = h;
    return KY_OK;
}

// The most a coordinate may be, in units: 2^47 (about 2.1e9 blocks), far beyond the world (about 1.7e7 blocks) and exact in a Lua number.
constexpr int64_t kTeleportLimit = int64_t(1) << 47;

KyubuResult KYUBU_CALL k_creature_teleport(KyubuModHandle self, KyubuCreature c, const int64_t* pos) {
    GameCall g(self, Prim::entity_state, "creature_teleport");
    if (!g) return g.result();
    if (!pos) return g.refuse(KY_E_INVALID_ARG, "pos is NULL");
    for (int i = 0; i < 3; ++i)
        if (pos[i] > kTeleportLimit || pos[i] < -kTeleportLimit)
            return g.refuse(KY_E_INVALID_ARG, fmt("pos[%d] is %lld, beyond 2^47 units", i, (long long)pos[i]));
    cube_Creature* cr = g.creature(c);
    if (!cr || !g.owns(cr)) return g.result();
    cr->data.pos.x = pos[0];
    cr->data.pos.y = pos[1];
    cr->data.pos.z = pos[2];
    cr->data.velocity.x = 0;
    cr->data.velocity.y = 0;
    cr->data.velocity.z = 0;
    return KY_OK;
}

// Sets a creature's body yaw (degrees, counter-clockwise from north). Only the yaw: the position is creature_teleport's.
KyubuResult KYUBU_CALL k_creature_set_yaw(KyubuModHandle self, KyubuCreature c, float yaw) {
    GameCall g(self, Prim::entity_state, "creature_set_yaw");
    if (!g) return g.result();
    if (!std::isfinite(yaw)) return g.refuse(KY_E_INVALID_ARG, "yaw is not a finite number");
    cube_Creature* cr = g.creature(c);
    if (!cr || !g.owns(cr)) return g.result();
    cr->data.body_yaw = yaw;
    return KY_OK;
}

// ---- creature_state_get / creature_state_set ----

// The 10.3 struct ended at `aim`; `box` (10.7) is filled only when the caller's `size` reaches it.
constexpr uint32_t kStateMinSize = offsetof(KyubuCreatureState, box);
constexpr uint32_t kStateBoxEnd = offsetof(KyubuCreatureState, box) + sizeof(KyubuCreatureState::box);
// A caller that writes or reads an appended member has all of them.
constexpr uint32_t kStateAppendedEnd = offsetof(KyubuCreatureState, body_roll) + sizeof(float);

void put3(float* out, const cube_FloatVector3& v) { out[0] = v.x; out[1] = v.y; out[2] = v.z; }
void get3(cube_FloatVector3& v, const float* in) { v.x = in[0]; v.y = in[1]; v.z = in[2]; }
bool finite3(const float* v) { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); }

KyubuResult KYUBU_CALL k_creature_state_get(KyubuModHandle self, KyubuCreature c, KyubuCreatureState* out) {
    GameCall g(self, Prim::creature_state, "creature_state_get");
    if (!g) return g.result();
    if (!out || out->size < kStateMinSize)
        return g.refuse(KY_E_INVALID_ARG, out ? fmt("out->size is %u, below %u", out->size, kStateMinSize) : "out is NULL");
    const cube_Creature* cr = g.creature(c);
    if (!cr) return g.result();
    const cube_CreatureData& d = cr->data;
    out->fields = KY_STATE_ALL;
    out->pos[0] = d.pos.x;
    out->pos[1] = d.pos.y;
    out->pos[2] = d.pos.z;
    put3(out->velocity, d.velocity);
    put3(out->knock, d.extra_vel);
    out->mode = d.current_mode;
    out->mode_ms = (int32_t)d.mode_start_time;
    out->stun_ms = d.stun_time;
    out->slowed_ms = (int32_t)d.slowed_time;
    out->charge = d.charged_mp;
    put3(out->aim, d.ray_hit);
    if (out->size >= kStateBoxEnd) put3(out->box, d.appearance.scale);
    if (out->size >= kStateAppendedEnd) {
        const bool have = available(Prim::creature_detail);
        out->reserved = 0;
        out->hp = have ? d.hp : 0.0f;
        for (int i = 0; i < 3; ++i) out->accel[i] = 0.0f;
        if (have) put3(out->accel, d.accel);
        out->mp = have ? d.mp : 0.0f;
        out->roll_ms = have ? (int32_t)d.roll_time : 0;
        out->riding_stamina = have ? cr->riding_stamina : 0.0f;
        // The toggles' bit 0 is the climb and bit 4 the glider; the physics flags' low bits are ground, water and wall.
        out->contact = have ? d.physics_flags & (KY_CONTACT_GROUND | KY_CONTACT_WATER | KY_CONTACT_WALL) : 0u;
        out->moves = !have ? 0u : ((d.flags & 1u) ? KY_MOVE_CLIMBING : 0u) | ((d.flags & 0x10u) ? KY_MOVE_GLIDING : 0u);
        out->hit_flash = have ? cr->hit_flash : 0.0f;
        out->stealth = have ? cr->stealth : 0.0f;
        out->body_roll = have ? d.body_roll : 0.0f;
    }
    return KY_OK;
}

KyubuResult KYUBU_CALL k_creature_state_set(KyubuModHandle self, KyubuCreature c, const KyubuCreatureState* in) {
    GameCall g(self, Prim::creature_state, "creature_state_set");
    if (!g) return g.result();
    if (!in || in->size < kStateMinSize)
        return g.refuse(KY_E_INVALID_ARG, in ? fmt("in->size is %u, below %u", in->size, kStateMinSize) : "in is NULL");
    const uint32_t f = in->fields;
    constexpr uint32_t kDefined = KY_STATE_ALL | KY_STATE_APPENDED;
    if (f & ~kDefined) return g.refuse(KY_E_INVALID_ARG, fmt("fields 0x%x has bits that are not defined (0x%x are)", f, (unsigned)kDefined));
    if (f & KY_STATE_APPENDED) {
        if (in->size < kStateAppendedEnd)
            return g.refuse(KY_E_INVALID_ARG, fmt("in->size is %u: the members fields 0x%x names end at %u", in->size, f, kStateAppendedEnd));
        if (!g.need(Prim::creature_detail)) return g.result();
        const auto bad = [](float v) { return !(std::isfinite(v) && v >= 0.0f); };
        if (((f & KY_STATE_HP) && bad(in->hp)) || ((f & KY_STATE_MP) && bad(in->mp)) ||
            ((f & KY_STATE_RIDING_STAMINA) && bad(in->riding_stamina)))
            return g.refuse(KY_E_INVALID_ARG, "hp, mp and riding_stamina are finite and at or above 0");
        const auto outside = [](float v) { return !(v >= 0.0f && v <= 1.0f); };   // also true for NaN
        if (((f & KY_STATE_HIT_FLASH) && outside(in->hit_flash)) || ((f & KY_STATE_STEALTH) && outside(in->stealth)))
            return g.refuse(KY_E_INVALID_ARG, "hit_flash and stealth are 0 to 1");
        if ((f & KY_STATE_BODY_ROLL) && !std::isfinite(in->body_roll)) return g.refuse(KY_E_INVALID_ARG, "body_roll is not a finite number");
        if ((f & KY_STATE_ACCEL) && !finite3(in->accel)) return g.refuse(KY_E_INVALID_ARG, "a float field is not a finite number");
        if ((f & KY_STATE_ROLL_MS) && in->roll_ms < 0) return g.refuse(KY_E_INVALID_ARG, "roll_ms is below 0");
    }
    if (f & KY_STATE_POS)
        for (int i = 0; i < 3; ++i)
            if (in->pos[i] > kTeleportLimit || in->pos[i] < -kTeleportLimit)
                return g.refuse(KY_E_INVALID_ARG, fmt("pos[%d] is %lld, beyond 2^47 units", i, (long long)in->pos[i]));
    if (((f & KY_STATE_VELOCITY) && !finite3(in->velocity)) || ((f & KY_STATE_KNOCK) && !finite3(in->knock)) ||
        ((f & KY_STATE_AIM) && !finite3(in->aim)) || ((f & KY_STATE_CHARGE) && !std::isfinite(in->charge)))
        return g.refuse(KY_E_INVALID_ARG, "a float field is not a finite number");
    if ((f & KY_STATE_MODE) && in->mode > 255) return g.refuse(KY_E_INVALID_ARG, fmt("mode %u is above 255", in->mode));
    cube_Creature* cr = g.creature(c);
    if (!cr || !g.owns(cr)) return g.result();
    cube_CreatureData& d = cr->data;
    if (f & KY_STATE_POS) {
        d.pos.x = in->pos[0];
        d.pos.y = in->pos[1];
        d.pos.z = in->pos[2];
    }
    if (f & KY_STATE_VELOCITY) get3(d.velocity, in->velocity);
    if (f & KY_STATE_KNOCK) get3(d.extra_vel, in->knock);
    if (f & KY_STATE_MODE) d.current_mode = (uint8_t)in->mode;
    if (f & KY_STATE_MODE_MS) d.mode_start_time = (uint32_t)in->mode_ms;
    if (f & KY_STATE_STUN) d.stun_time = in->stun_ms;
    if (f & KY_STATE_SLOWED) d.slowed_time = (uint32_t)in->slowed_ms;
    if (f & KY_STATE_CHARGE) d.charged_mp = in->charge;
    if (f & KY_STATE_AIM) get3(d.ray_hit, in->aim);
    if (f & KY_STATE_HP) d.hp = in->hp;
    if (f & KY_STATE_ACCEL) get3(d.accel, in->accel);
    if (f & KY_STATE_MP) d.mp = in->mp;
    if (f & KY_STATE_ROLL_MS) d.roll_time = (uint32_t)in->roll_ms;
    if (f & KY_STATE_RIDING_STAMINA) cr->riding_stamina = in->riding_stamina;
    if (f & KY_STATE_HIT_FLASH) cr->hit_flash = in->hit_flash;
    if (f & KY_STATE_STEALTH) cr->stealth = in->stealth;
    if (f & KY_STATE_BODY_ROLL) d.body_roll = in->body_roll;
    return KY_OK;
}

// creature_stamina_get / _set: the player's stamina, the HUD's stamina bar.
KyubuResult KYUBU_CALL k_creature_stamina_get(KyubuModHandle self, KyubuCreature c, float* out) {
    GameCall g(self, Prim::creature_stamina, "creature_stamina_get");
    if (!g) return g.result();
    if (!out) return g.refuse(KY_E_INVALID_ARG, "out is NULL");
    const cube_Creature* cr = g.creature(c);
    if (!cr) return g.result();
    *out = cr->stamina;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_creature_stamina_set(KyubuModHandle self, KyubuCreature c, float value) {
    GameCall g(self, Prim::creature_stamina, "creature_stamina_set");
    if (!g) return g.result();
    if (!(value >= 0.0f && value <= 1.0f)) return g.refuse(KY_E_INVALID_ARG, fmt("value is %g, outside 0 to 1", (double)value));
    cube_Creature* cr = g.creature(c);
    if (!cr || !g.owns(cr)) return g.result();
    cr->stamina = value;
    return KY_OK;
}

// creature_box_set: the hit box (`appearance.scale`, blocks), which creature_state_set never writes.
constexpr float kBoxMin = 0.05f, kBoxMax = 64.0f;

KyubuResult KYUBU_CALL k_creature_box_set(KyubuModHandle self, KyubuCreature c, const float* box) {
    GameCall g(self, Prim::creature_state, "creature_box_set");
    if (!g) return g.result();
    if (!box) return g.refuse(KY_E_INVALID_ARG, "box is NULL");
    for (int i = 0; i < 3; ++i)
        if (!(box[i] >= kBoxMin && box[i] <= kBoxMax))   // also refuses NaN
            return g.refuse(KY_E_INVALID_ARG, fmt("box[%d] is %g, outside %g to %g blocks", i, (double)box[i], (double)kBoxMin, (double)kBoxMax));
    cube_Creature* cr = g.creature(c);
    if (!cr || !g.owns(cr)) return g.result();
    get3(cr->data.appearance.scale, box);
    return KY_OK;
}

// ---- creature lists, threat, health factor and names (1.6) ----

// True when `a` is within `radius` blocks of `b`.
bool within(const cube_LongVector3& a, const int64_t* b, float radius) {
    const double dx = double(a.x - b[0]) / 65536.0, dy = double(a.y - b[1]) / 65536.0, dz = double(a.z - b[2]) / 65536.0;
    return dx * dx + dy * dy + dz * dz <= double(radius) * double(radius);
}

// The World's creatures by ascending game id.
std::vector<std::pair<uint64_t, cube_Creature*>> creatures_by_id(cube_World* w) {
    std::vector<std::pair<uint64_t, cube_Creature*>> all = world_creatures(w);
    std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return (int64_t)a.first < (int64_t)b.first; });
    return all;
}

KyubuResult KYUBU_CALL k_creature_list(KyubuModHandle self, const KyubuCreatureQuery* query, KyubuCreature* out, uint32_t cap,
                                       uint32_t* count) {
    if (count) *count = 0;
    GameCall g(self, Prim::entity_state, "creature_list");
    if (!g) return g.result();
    if (!count || (!out && cap)) return g.refuse(KY_E_INVALID_ARG, !count ? "count is NULL" : "out is NULL with cap above 0");
    if (query && query->size < sizeof *query)
        return g.refuse(KY_E_INVALID_ARG, fmt("query->size is %u, below %u", query->size, (unsigned)sizeof *query));
    if (query && !(std::isfinite(query->radius) && query->radius >= 0.0f))
        return g.refuse(KY_E_INVALID_ARG, "query->radius is a finite number, 0 or more");
    if (!g.need(Prim::handles)) return g.result();
    uint32_t n = 0;
    for (const auto& e : creatures_by_id(g.world())) {
        cube_Creature* cr = e.second;
        if (!cr) continue;
        if (query) {
            const uint32_t type = cr->data.hostile_type;
            if (query->hostile_mask && (type >= 32 || !(query->hostile_mask & (1u << type)))) continue;
            if (query->radius > 0.0f && !within(cr->data.pos, query->pos, query->radius)) continue;
        }
        if (n < cap) {
            out[n] = g.handle(cr);
            if (!out[n]) return g.result();
        }
        ++n;
    }
    *count = n;
    return KY_OK;
}

void put_threats(const std::vector<KyubuThreat>& from, KyubuThreat* out, uint32_t cap, uint32_t* count) {
    for (uint32_t i = 0; i < from.size() && i < cap; ++i) out[i] = from[i];
    *count = (uint32_t)from.size();
}

KyubuResult KYUBU_CALL k_creature_threat_list(KyubuModHandle self, KyubuCreature c, KyubuThreat* out, uint32_t cap, uint32_t* count) {
    if (count) *count = 0;
    GameCall g(self, Prim::creature_threat, "creature_threat_list");
    if (!g) return g.result();
    if (!count || (!out && cap)) return g.refuse(KY_E_INVALID_ARG, !count ? "count is NULL" : "out is NULL with cap above 0");
    const cube_Creature* cr = g.creature(c);
    if (!cr) return g.result();
    std::vector<PetMapEntry> map;
    if (!pet_map_read(cr->threat, &map)) return g.refuse(KY_E_INTERNAL, "the threat map is not a tree");
    std::vector<KyubuThreat> list;
    for (const PetMapEntry& e : map) list.push_back({(int64_t)e.key, e.value, 0});
    std::sort(list.begin(), list.end(), [](const KyubuThreat& a, const KyubuThreat& b) { return a.id < b.id; });
    put_threats(list, out, cap, count);
    return KY_OK;
}

KyubuResult KYUBU_CALL k_creature_threats_on(KyubuModHandle self, KyubuCreature target, float radius, KyubuThreat* out, uint32_t cap,
                                             uint32_t* count) {
    if (count) *count = 0;
    GameCall g(self, Prim::creature_threat, "creature_threats_on");
    if (!g) return g.result();
    if (!count || (!out && cap)) return g.refuse(KY_E_INVALID_ARG, !count ? "count is NULL" : "out is NULL with cap above 0");
    if (!(std::isfinite(radius) && radius >= 0.0f)) return g.refuse(KY_E_INVALID_ARG, "radius is a finite number, 0 or more");
    const cube_Creature* t = g.creature(target);
    if (!t) return g.result();
    const int64_t at[3] = {t->data.pos.x, t->data.pos.y, t->data.pos.z};
    std::vector<KyubuThreat> list;
    std::vector<PetMapEntry> map;
    for (const auto& e : creatures_by_id(g.world())) {
        const cube_Creature* cr = e.second;
        if (!cr || cr == t || (radius > 0.0f && !within(cr->data.pos, at, radius))) continue;
        if (!pet_map_read(cr->threat, &map)) return g.refuse(KY_E_INTERNAL, "a threat map is not a tree");
        for (const PetMapEntry& m : map)
            if (m.key == t->id) list.push_back({(int64_t)cr->id, m.value, 0});
    }
    put_threats(list, out, cap, count);
    return KY_OK;
}

KyubuResult KYUBU_CALL k_creature_threat_set(KyubuModHandle self, KyubuCreature c, int64_t id, float value) {
    GameCall g(self, Prim::creature_threat, "creature_threat_set");
    if (!g) return g.result();
    if (!std::isfinite(value)) return g.refuse(KY_E_INVALID_ARG, "value is not a finite number");
    cube_Creature* cr = g.creature(c);
    if (!cr || !g.owns(cr)) return g.result();
    const cw_creature_map_slot_fn slot = (cw_creature_map_slot_fn)verified_symbol(CW_SYM_creature_map_slot);
    if (!slot) return g.refuse(KY_E_UNAVAILABLE, "the game's map insert is not mapped for this build");
    const uint64_t key = (uint64_t)id;
    // the threat map has the creature map's node layout, with a float where that one has a pointer
    void* at = slot(&cr->threat, nullptr, &key);
    if (!at) return g.refuse(KY_E_INTERNAL, "the game gave no entry");
    std::memcpy(at, &value, sizeof value);
    return KY_OK;
}

// The node of the std::map<uint64, float> that holds `key` (the key at the node's end), or null.
std_tree_node* threat_node(const std_map& m, uint64_t key) {
    const std_tree_node* head = m.head;
    if (!head || !head->parent) return nullptr;
    const std_tree_node* node = head->parent;
    for (uint32_t i = 0; i <= m.size && node && !node->isnil; ++i) {
        uint64_t k = 0;
        std::memcpy(&k, (const uint8_t*)node + sizeof(std_tree_node), sizeof k);
        if (k == key) return const_cast<std_tree_node*>(node);
        node = key < k ? node->left : node->right;
    }
    return nullptr;
}

KyubuResult KYUBU_CALL k_creature_threat_erase(KyubuModHandle self, KyubuCreature c, int64_t id) {
    GameCall g(self, Prim::creature_threat, "creature_threat_erase");
    if (!g) return g.result();
    cube_Creature* cr = g.creature(c);
    if (!cr || !g.owns(cr)) return g.result();
    const cw_creature_map_erase_fn erase = (cw_creature_map_erase_fn)verified_symbol(CW_SYM_creature_map_erase);
    if (!erase) return g.refuse(KY_E_UNAVAILABLE, "the game's map erase is not mapped for this build");
    std_tree_node* node = threat_node(cr->threat, (uint64_t)id);
    if (!node) return g.refuse(KY_E_NOT_FOUND, fmt("the creature holds no threat for id %lld", (long long)id));
    void* next = nullptr;
    erase(&cr->threat, nullptr, &next, node);
    return KY_OK;
}

constexpr float kHpMultiplierMax = 1000000.0f;

KyubuResult KYUBU_CALL k_creature_hp_multiplier_set(KyubuModHandle self, KyubuCreature c, float multiplier) {
    GameCall g(self, Prim::creature_detail, "creature_hp_multiplier_set");
    if (!g) return g.result();
    if (!(multiplier > 0.0f && multiplier <= kHpMultiplierMax))   // also refuses NaN
        return g.refuse(KY_E_INVALID_ARG, fmt("multiplier is %g, not above 0 and at most %g", (double)multiplier, (double)kHpMultiplierMax));
    cube_Creature* cr = g.creature(c);
    if (!cr || !g.owns(cr)) return g.result();
    cr->data.max_hp_multiplier = multiplier;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_creature_name_get(KyubuModHandle self, KyubuCreature c, char* out, uint32_t cap) {
    if (out && cap) out[0] = 0;
    GameCall g(self, Prim::creature_name, "creature_name_get");
    if (!g) return g.result();
    if (!out || !cap) return g.refuse(KY_E_INVALID_ARG, "out is NULL or cap is 0");
    const cube_Creature* cr = g.creature(c);
    if (!cr) return g.result();
    const size_t len = strnlen(cr->data.name, sizeof cr->data.name);
    if (len >= cap) return g.refuse(KY_E_INVALID_ARG, fmt("cap is %u, the name needs %u", cap, (unsigned)len + 1));
    std::memcpy(out, cr->data.name, len);
    out[len] = 0;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_creature_name_set(KyubuModHandle self, KyubuCreature c, const char* name) {
    GameCall g(self, Prim::creature_name, "creature_name_set");
    if (!g) return g.result();
    cube_Creature* cr = g.creature(c);
    if (!cr) return g.result();
    constexpr size_t kMax = sizeof cr->data.name - 1;
    if (!name || strnlen(name, kMax + 1) > kMax) return g.refuse(KY_E_INVALID_ARG, "name is NULL or longer than 15 bytes");
    if (!g.owns(cr)) return g.result();
    std::memset(cr->data.name, 0, sizeof cr->data.name);
    std::memcpy(cr->data.name, name, strlen(name));
    return KY_OK;
}

}  // namespace

void fill_entity_state(KyubuApi& a) {
    a.creature_get = k_creature_get;
    a.creature_player = k_creature_player;
    a.creature_find = k_creature_find;
    a.creature_teleport = k_creature_teleport;
    a.creature_set_yaw = k_creature_set_yaw;
    a.creature_state_get = k_creature_state_get;
    a.creature_state_set = k_creature_state_set;
    a.creature_box_set = k_creature_box_set;
    a.creature_stamina_get = k_creature_stamina_get;
    a.creature_stamina_set = k_creature_stamina_set;
    a.creature_list = k_creature_list;
    a.creature_threat_list = k_creature_threat_list;
    a.creature_threats_on = k_creature_threats_on;
    a.creature_threat_set = k_creature_threat_set;
    a.creature_threat_erase = k_creature_threat_erase;
    a.creature_hp_multiplier_set = k_creature_hp_multiplier_set;
    a.creature_name_get = k_creature_name_get;
    a.creature_name_set = k_creature_name_set;
}

}  // namespace kyubu::game
