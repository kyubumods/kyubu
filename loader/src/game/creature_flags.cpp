// The creature_flags primitive: KY_CREATURE_UNSTOPPABLE and KY_CREATURE_INVULNERABLE (docs/game-api.md,
// creature_set_flags).
//
// The flags live in the loader, keyed by the creature's game id (a Cube.exe process has one World, so an id is one creature), and end
// with the creature or the world. The game's own code is changed only through mid hooks, which cannot skip code: each effect is
// neutralised by state, as the probe hit-skip-sites measured:
//  - hitPushSite stores the knockback from XMM5-7 into extra_vel: they are set to the current extra_vel;
//  - hitVelocityResetSite zeroes the velocity of a stunning hit: it is saved there and written back at hitVelocityResetEndSite;
//  - hitSlowSite and hitStunSite raise a timer with cmp/cmovg/mov through ECX: ECX is set to the timer's own value, so the store
//    writes back what was there (the stun is also held at or below 0);
//  - hitListSite (the Hit about to be copied into the output's hit list, which the damage number is read from) and hitDamageSite (where
//    hp falls) get the Hit's damage cut to 0 for an invulnerable target.
// KY_CREATURE_ROOTED has its own primitive, creature_root, mapped on both builds:
//  - aiTickSite (a computer creature's AI tick, server copy): the behaviour timer is set to 0, so the behaviour's update is skipped
//    this step, and the mode and its clock to 0, so the creature does not act; its behaviour stays in place;
//  - moveStepSite (every creature's move of the step, after the push of the others): the step is cut to a fall (no x, y, no rise),
//    and the acceleration, the x and y velocity and the knockback are zeroed, so nothing builds up for the next step.
// The rider flags (each its own primitive, since each needs mapping the others do not):
//  - KY_CREATURE_FLYING (creature_flying): gravityStartSite saves the creature's vertical velocity before the step's gravity and
//    gravityEndSite writes it back, so the velocity is the one the mod wrote; +0x13BC (the fall's start) follows the height, so a landing is
//    not a fall. The game's collision, which comes later in the step, is untouched;
//  - KY_CREATURE_DISARMED (creature_disarmed): attackInputSite sets the controller's build-mode byte when the local player is flagged, so the
//    attacks and skills block is skipped (the game skips it in build mode); attackBlockEndSite, where every path out of the block arrives,
//    puts the byte back;
//  - KY_CREATURE_UNSEEN (creature_unseen): targetScanSite gives a flagged candidate a huge squared distance, so the first-target scan never
//    picks it, and a pass at worldStepSite erases its entry from every hostile creature's threat map with the game's own map erase (a write
//    of -1 does not hold: the game floors a living target's entry; probe unseen-0720).
// KY_CREATURE_NO_DESPAWN (creature_no_despawn) has no hook: setting it raises the creature's despawn distance out of reach, and
// clearing it writes back the distance the creature had.
#include "creature_flags.h"

#include <atomic>
#include <cstddef>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "call.h"
#include "cubeworld/functions.h"
#include "game.h"
#include "handles.h"
#include "hooks.h"
#include "loader.h"
#include "log.h"
#include "symbols.h"

namespace kyubu::game {

namespace {

std::mutex g_mu;
std::unordered_map<uint64_t, uint32_t> g_flags;
std::atomic<unsigned> g_unseen{0};  // entries with KY_CREATURE_UNSEEN: the world step hook returns at once when 0
std::atomic<unsigned> g_count{0};   // entries in g_flags: the hooks return at once when 0 (nearly always)

constexpr uint32_t kHitBits = KY_CREATURE_UNSTOPPABLE | KY_CREATURE_INVULNERABLE;
constexpr uint32_t kKnown = kHitBits | KY_CREATURE_ROOTED | KY_CREATURE_FLYING | KY_CREATURE_DISARMED | KY_CREATURE_UNSEEN | KY_CREATURE_NO_DESPAWN;
constexpr float kNoDespawnDistance = 1.0e9f;        // blocks; the game compares its square, which still fits a float
std::unordered_map<uint64_t, float> g_despawn;      // the distance a KY_CREATURE_NO_DESPAWN creature had (under g_mu)
constexpr uint32_t kServerBits = KY_CREATURE_UNSEEN;   // set from the server side (the side that runs the monsters); every other bit from the owner's side
constexpr size_t kData = offsetof(cube_Creature, data);
constexpr size_t kExtraVel = kData + offsetof(cube_CreatureData, extra_vel);
constexpr size_t kVelocity = kData + offsetof(cube_CreatureData, velocity);
constexpr size_t kStun = kData + offsetof(cube_CreatureData, stun_time);
constexpr size_t kSlowed = kData + offsetof(cube_CreatureData, slowed_time);
constexpr uintptr_t kHitAtListSite = 0xC4;   // from ESP at hitListSite
constexpr size_t kAccel = kData + offsetof(cube_CreatureData, accel);
constexpr size_t kMode = kData + offsetof(cube_CreatureData, current_mode);
constexpr size_t kModeTime = kData + offsetof(cube_CreatureData, mode_start_time);
constexpr size_t kBehaviorTime = offsetof(cube_Creature, behavior_time);
constexpr uintptr_t kCreatureAtStep = 0x2B14;   // [EBP-0x2B14] the creature, at aiTickSite and moveStepSite
constexpr uintptr_t kMoveAtStep = 0x1C;         // EBP-0x1C the step (3 floats), at moveStepSite

template <class T> T rd(uintptr_t a) { T v{}; std::memcpy(&v, reinterpret_cast<const void*>(a), sizeof v); return v; }
template <class T> void wr(uintptr_t a, T v) { std::memcpy(reinterpret_cast<void*>(a), &v, sizeof v); }

uint32_t flags_of_creature(uint32_t creature_address) {
    if (!creature_address || g_count.load(std::memory_order_relaxed) == 0) return 0;
    return creature_flags_of(rd<uint64_t>(creature_address + offsetof(cube_Creature, id)));
}

struct SavedVelocity {
    bool valid = false;
    uint32_t creature = 0;
    float v[3] = {};
} g_saved;   // applyHit runs on the game thread, so one slot is enough

// The rider flags' per-step state; the hooks run on the game thread, so one slot each is enough.
struct SavedFlight {
    bool valid = false;
    uint32_t creature = 0;
    float vz = 0;
} g_flight;
struct SavedBuild {
    bool valid = false;
    uint32_t controller = 0;
    uint8_t value = 0;
} g_build;
constexpr size_t kVelocityZ = kVelocity + 8;
constexpr size_t kPosZ = kData + offsetof(cube_CreatureData, pos) + 16;
constexpr size_t kFallStart = offsetof(cube_Creature, fall_start_height);
constexpr size_t kThreat = offsetof(cube_Creature, threat);
constexpr size_t kHostileType = kData + offsetof(cube_CreatureData, hostile_type);
constexpr size_t kHp = kData + offsetof(cube_CreatureData, hp);
constexpr float kBlock = 65536.0f;                  // world units to the block
constexpr float kFarSquared = 1.0e30f;              // a squared distance no scan accepts
constexpr uint32_t kFrameWorldAtStep = 0x2B18;      // [EBP-0x2B18] the World at worldStepSite

KyubuId g_hooks[7] = {};
KyubuId g_root_hooks[2] = {};
KyubuId g_rider_hooks[6] = {};
const char* const kSiteNames[7] = {CW_SYM_cube_World_hitPushSite,  CW_SYM_cube_World_hitVelocityResetSite,
                                   CW_SYM_cube_World_hitVelocityResetEndSite, CW_SYM_cube_World_hitSlowSite,
                                   CW_SYM_cube_World_hitStunSite,  CW_SYM_cube_World_hitListSite,
                                   CW_SYM_cube_World_hitDamageSite};
void (*const kSiteFns[7])(KyubuCpuContext*) = {flags_on_push_site, flags_on_velocity_site, flags_on_velocity_end_site,
                                               flags_on_slow_site, flags_on_stun_site,     flags_on_list_site,
                                               flags_on_damage_site};

// Each bit needs its own primitive; the hit bits creature_flags (Cube.exe only), the root bit creature_root (both builds); 0 clears with
// whichever is there.
const struct { uint32_t bit; Prim prim; } kBitPrims[] = {{KY_CREATURE_UNSTOPPABLE, Prim::creature_flags}, {KY_CREATURE_INVULNERABLE, Prim::creature_flags},
                                                         {KY_CREATURE_ROOTED, Prim::creature_root},     {KY_CREATURE_FLYING, Prim::creature_flying},
                                                         {KY_CREATURE_DISARMED, Prim::creature_disarmed}, {KY_CREATURE_UNSEEN, Prim::creature_unseen},
                                                         {KY_CREATURE_NO_DESPAWN, Prim::creature_no_despawn}};

Prim prim_for(uint32_t flags) {
    for (const auto& b : kBitPrims)
        if (flags & b.bit) return b.prim;
    for (Prim p : {Prim::creature_root, Prim::creature_flags, Prim::creature_flying, Prim::creature_disarmed, Prim::creature_unseen,
                   Prim::creature_no_despawn})
        if (available(p, nullptr)) return p;
    return Prim::creature_root;
}

// Called with the creature's flags before they change from `old` to `now`.
void despawn_write(cube_Creature* cr, uint32_t old, uint32_t now) {
    if (!((old ^ now) & KY_CREATURE_NO_DESPAWN)) return;
    const uintptr_t at = reinterpret_cast<uintptr_t>(cr) + offsetof(cube_Creature, despawn_distance);
    std::lock_guard<std::mutex> lock(g_mu);
    if (now & KY_CREATURE_NO_DESPAWN) {
        g_despawn[cr->id] = rd<float>(at);
        wr<float>(at, kNoDespawnDistance);
        return;
    }
    const auto it = g_despawn.find(cr->id);
    if (it == g_despawn.end()) return;
    wr<float>(at, it->second);
    g_despawn.erase(it);
}

KyubuResult KYUBU_CALL k_creature_set_flags(KyubuModHandle self, KyubuCreature c, uint32_t flags) {
    GameCall g(self, prim_for(flags), "creature_set_flags");
    if (!g) return g.result();
    if (flags & ~kKnown) return g.refuse(KY_E_INVALID_ARG, fmt("flags 0x%x has bits that are not defined (0x%x are)", flags, kKnown));
    for (const auto& b : kBitPrims)
        if ((flags & b.bit) && !g.need(b.prim)) return g.result();
    const bool server_side = g.side() == KY_SIDE_SERVER;
    if ((flags & kServerBits) && !server_side) return g.refuse(KY_E_SIDE, "KY_CREATURE_UNSEEN is set from the server side: it is the side that runs the monsters");
    cube_Creature* cr = g.creature(c);
    if (!cr) return g.result();
    const uint32_t old = creature_flags_of(cr->id);
    if (owner_of(g.world(), cr) != g.side()) {
        // The client side's copy of a creature the server side runs: the damage number is made on this side, so the client side may hold its own
        // copy invulnerable (the server side holds the real one). Only that bit moves; any other bit asked for must be as it is, or it is refused.
        if (!server_side) {
            constexpr uint32_t kCopyBit = KY_CREATURE_INVULNERABLE;
            if ((flags & ~kCopyBit) != (old & ~kCopyBit)) {
                g.owns(cr);
                return g.result();
            }
            creature_flags_set(cr->id, (old & ~kCopyBit) | (flags & kCopyBit));
            return KY_OK;
        }
        // A creature of the other side (in single-player, the local player seen from the server side): only the server side's own bit may be
        // set or cleared on it, which is how a mod's server side hides a rider the client side owns.
        if (!server_side || (flags & ~kServerBits) || (!(flags & kServerBits) && !(old & kServerBits))) {
            g.owns(cr);
            return g.result();
        }
        creature_flags_set(cr->id, (old & ~kServerBits) | flags);
        return KY_OK;
    }
    // The creature's own side replaces all its flags at once; the client side leaves the server side's UNSEEN alone (a single-player game
    // shares this table between the two sides).
    const uint32_t now = server_side ? flags : (flags | (old & kServerBits));
    despawn_write(cr, old, now);
    creature_flags_set(cr->id, now);
    return KY_OK;
}

}  // namespace

uint32_t creature_flags_of(uint64_t id) {
    std::lock_guard<std::mutex> lock(g_mu);
    auto it = g_flags.find(id);
    return it == g_flags.end() ? 0 : it->second;
}

void creature_flags_set(uint64_t id, uint32_t flags) {
    std::lock_guard<std::mutex> lock(g_mu);
    if (flags) g_flags[id] = flags;
    else g_flags.erase(id);
    g_count = (unsigned)g_flags.size();
    unsigned unseen = 0;
    for (const auto& kv : g_flags) unseen += (kv.second & KY_CREATURE_UNSEEN) ? 1u : 0u;
    g_unseen = unseen;
}

void creature_flags_drop(uint64_t id) {
    if (g_count.load(std::memory_order_relaxed) == 0) return;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        g_despawn.erase(id);   // the creature is gone: nothing to write back
    }
    creature_flags_set(id, 0);
}

void creature_flags_world_exit() {
    std::lock_guard<std::mutex> lock(g_mu);
    g_flags.clear();
    g_despawn.clear();
    g_count = 0;
    g_unseen = 0;
    g_saved.valid = false;
    g_flight.valid = false;
    g_build.valid = false;
}

void flags_on_push_site(KyubuCpuContext* ctx) {
    if (!(flags_of_creature(ctx->esi) & KY_CREATURE_UNSTOPPABLE)) return;
    for (int i = 0; i < 3; ++i) ctx->xmm[5 + i].f32[0] = rd<float>(ctx->esi + kExtraVel + 4 * i);
}

void flags_on_velocity_site(KyubuCpuContext* ctx) {
    if (!(flags_of_creature(ctx->esi) & KY_CREATURE_UNSTOPPABLE)) return;
    g_saved.valid = true;
    g_saved.creature = ctx->esi;
    for (int i = 0; i < 3; ++i) g_saved.v[i] = rd<float>(ctx->esi + kVelocity + 4 * i);
}

void flags_on_velocity_end_site(KyubuCpuContext* ctx) {
    if (!g_saved.valid) return;
    g_saved.valid = false;
    if (g_saved.creature != ctx->esi) return;
    for (int i = 0; i < 3; ++i) wr<float>(ctx->esi + kVelocity + 4 * i, g_saved.v[i]);
}

void flags_on_slow_site(KyubuCpuContext* ctx) {
    if (flags_of_creature(ctx->esi) & KY_CREATURE_UNSTOPPABLE) ctx->ecx = rd<uint32_t>(ctx->esi + kSlowed);
}

void flags_on_stun_site(KyubuCpuContext* ctx) {
    if (!(flags_of_creature(ctx->esi) & KY_CREATURE_UNSTOPPABLE)) return;
    const int32_t stun = rd<int32_t>(ctx->esi + kStun);
    ctx->ecx = (uint32_t)(stun > 0 ? 0 : stun);   // the site stores ECX: a stun above 0 (from elsewhere) is ended
}

void flags_on_list_site(KyubuCpuContext* ctx) {
    if (g_count.load(std::memory_order_relaxed) == 0) return;
    cube_Hit* hit = reinterpret_cast<cube_Hit*>(ctx->esp + kHitAtListSite);
    if (hit->target_id && hit->damage > 0.0f && (creature_flags_of(hit->target_id) & KY_CREATURE_INVULNERABLE)) hit->damage = 0.0f;
}

void flags_on_damage_site(KyubuCpuContext* ctx) {
    if (!(flags_of_creature(ctx->esi) & KY_CREATURE_INVULNERABLE)) return;
    cube_Hit* hit = reinterpret_cast<cube_Hit*>(ctx->ebx);
    if (hit->damage > 0.0f) hit->damage = 0.0f;
}

uint32_t creature_at_step(const KyubuCpuContext* ctx) { return rd<uint32_t>(ctx->ebp - kCreatureAtStep); }

void root_on_ai_site(KyubuCpuContext* ctx) {
    const uint32_t c = creature_at_step(ctx);
    if (!(flags_of_creature(c) & KY_CREATURE_ROOTED)) return;
    wr<int32_t>(c + kBehaviorTime, 0);   // below 32: the behaviour's update is skipped
    wr<uint8_t>(c + kMode, 0);
    wr<uint32_t>(c + kModeTime, 0);
}

void root_on_move_site(KyubuCpuContext* ctx) {
    const uint32_t c = creature_at_step(ctx);
    if (!(flags_of_creature(c) & KY_CREATURE_ROOTED)) return;
    const uintptr_t step = ctx->ebp - kMoveAtStep;
    wr<float>(step, 0.0f);
    wr<float>(step + 4, 0.0f);
    if (rd<float>(step + 8) > 0.0f) wr<float>(step + 8, 0.0f);   // it may fall, not rise
    for (int i = 0; i < 3; ++i) {
        wr<float>(c + kAccel + 4 * i, 0.0f);
        wr<float>(c + kExtraVel + 4 * i, 0.0f);
    }
    wr<float>(c + kVelocity, 0.0f);
    wr<float>(c + kVelocity + 4, 0.0f);
    if (rd<float>(c + kVelocity + 8) > 0.0f) wr<float>(c + kVelocity + 8, 0.0f);
}

// KY_CREATURE_FLYING. gravityStartSite: [EBP-0x2B14] the creature (ESI is loaded by the instruction here), before every gravity path.
void flying_on_gravity_site(KyubuCpuContext* ctx) {
    const uint32_t c = creature_at_step(ctx);
    if (!(flags_of_creature(c) & KY_CREATURE_FLYING)) return;
    g_flight.valid = true;
    g_flight.creature = c;
    g_flight.vz = rd<float>(c + kVelocityZ);
}

// gravityEndSite: the gravity is done; the velocity is what the mod wrote, and the creature has not fallen from anywhere.
void flying_on_gravity_end_site(KyubuCpuContext* ctx) {
    if (!g_flight.valid) return;
    g_flight.valid = false;
    if (g_flight.creature != ctx->esi) return;
    wr<float>(ctx->esi + kVelocityZ, g_flight.vz);
    wr<float>(ctx->esi + kFallStart, (float)rd<int64_t>(ctx->esi + kPosZ) / kBlock);
}

// KY_CREATURE_DISARMED. attackInputSite: EDI the controller; the local player's flags decide. The build-mode byte makes the game skip the
// attacks and skills block, and attackBlockEndSite puts it back before anything else reads it.
void disarmed_on_attack_site(KyubuCpuContext* ctx) {
    if (!ctx->edi) return;
    const uint32_t player = rd<uint32_t>(ctx->edi + offsetof(cube_GameController, player));
    if (!(flags_of_creature(player) & KY_CREATURE_DISARMED)) return;
    const uintptr_t mode = ctx->edi + offsetof(cube_GameController, build_mode);
    g_build.valid = true;
    g_build.controller = ctx->edi;
    g_build.value = rd<uint8_t>(mode);
    wr<uint8_t>(mode, 1);
}

void disarmed_on_attack_end_site(KyubuCpuContext* ctx) {
    if (!g_build.valid) return;
    g_build.valid = false;
    if (g_build.controller != ctx->edi) return;
    wr<uint8_t>(ctx->edi + offsetof(cube_GameController, build_mode), g_build.value);
}

// KY_CREATURE_UNSEEN. targetScanSite: EBX the candidate, XMM2 its squared distance; XMM4 <= XMM2 skips it.
void unseen_on_scan_site(KyubuCpuContext* ctx) {
    if (flags_of_creature(ctx->ebx) & KY_CREATURE_UNSEEN) ctx->xmm[2].f32[0] = kFarSquared;
}

// The node of `id` in a std::map<uint64_t, float> (the key at the node's +0x10), or null.
const std_tree_node* unseen_find_node(const std_map& m, uint64_t id) {
    const std_tree_node* head = m.head;
    if (!head || m.size == 0 || !head->parent || head->parent->isnil) return nullptr;
    const std_tree_node* node = head->parent;
    for (uint32_t depth = 0; node && !node->isnil && depth <= m.size + 64; ++depth) {
        const uint64_t key = rd<uint64_t>((uintptr_t)node + sizeof(std_tree_node));
        if (key == id) return node;
        node = id < key ? node->left : node->right;
    }
    return nullptr;
}

unsigned unseen_erase_pass(cube_World* w, UnseenEraseFn erase) {
    if (!w || !erase || g_unseen.load(std::memory_order_relaxed) == 0) return 0;
    std::vector<uint64_t> ids;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        for (const auto& kv : g_flags)
            if (kv.second & KY_CREATURE_UNSEEN) ids.push_back(kv.first);
    }
    unsigned erased = 0;
    for (const auto& kv : world_creatures(w)) {
        cube_Creature* m = kv.second;
        if (!m || rd<uint8_t>((uintptr_t)m + kHostileType) != cube_HostileType_HOSTILE || !(rd<float>((uintptr_t)m + kHp) > 0.0f)) continue;
        for (uint64_t id : ids) {
            const std_tree_node* node = unseen_find_node(m->threat, id);
            if (!node) continue;
            void* next = nullptr;
            erase(reinterpret_cast<void*>((uintptr_t)m + kThreat), nullptr, &next, const_cast<std_tree_node*>(node));
            ++erased;
        }
    }
    return erased;
}

namespace {
UnseenEraseFn g_erase_fn = nullptr;   // the game's std::map erase, resolved at install; a test sets its own
}  // namespace

void unseen_set_erase_for_test(UnseenEraseFn fn) { g_erase_fn = fn; }

void unseen_on_step_site(KyubuCpuContext* ctx) {
    if (g_unseen.load(std::memory_order_relaxed) == 0) return;
    unseen_erase_pass(rd<cube_World*>(ctx->ebp - kFrameWorldAtStep), g_erase_fn);
}

void install_creature_root_hooks() {
    if (g_root_hooks[0]) return;
    std::string why;
    if (!available(Prim::creature_root, &why)) {
        KINFO("creature root: KY_CREATURE_ROOTED is off: %s", why.c_str());
        return;
    }
    const KyubuSide side = L().host.host == KY_HOST_SERVER ? KY_SIDE_SERVER : KY_SIDE_CLIENT;
    const char* const names[2] = {CW_SYM_cube_World_aiTickSite, CW_SYM_cube_World_moveStepSite};
    void (*const fns[2])(KyubuCpuContext*) = {root_on_ai_site, root_on_move_site};
    for (int i = 0; i < 2; ++i) {
        const uintptr_t site = verified_symbol(names[i], &why);
        if (!site || Hooks::get().hook_mid("kyubu", site, side, fns[i], &g_root_hooks[i], &why) != KY_OK) {
            KERROR("creature root: KY_CREATURE_ROOTED is off: %s: %s", names[i], why.c_str());
            remove_creature_root_hooks();
            return;
        }
    }
    KINFO("creature root: installed at 2 sites");
}

void remove_creature_root_hooks() {
    for (KyubuId& id : g_root_hooks) {
        if (id) Hooks::get().remove("kyubu", id);
        id = 0;
    }
}


// The rider flags' sites, per primitive: each primitive that is available gets its own hooks; a missing one only turns its flag off.
void install_rider_flag_hooks() {
    if (g_rider_hooks[0] || g_rider_hooks[2] || g_rider_hooks[4]) return;
    const KyubuSide side = L().host.host == KY_HOST_SERVER ? KY_SIDE_SERVER : KY_SIDE_CLIENT;
    struct Site {
        Prim prim;
        const char* name;
        void (*fn)(KyubuCpuContext*);
    };
    const Site sites[6] = {{Prim::creature_flying, CW_SYM_cube_World_gravityStartSite, flying_on_gravity_site},
                           {Prim::creature_flying, CW_SYM_cube_World_gravityEndSite, flying_on_gravity_end_site},
                           {Prim::creature_disarmed, CW_SYM_cube_GameController_attackInputSite, disarmed_on_attack_site},
                           {Prim::creature_disarmed, CW_SYM_cube_GameController_attackBlockEndSite, disarmed_on_attack_end_site},
                           {Prim::creature_unseen, CW_SYM_cube_CombatBehavior_targetScanSite, unseen_on_scan_site},
                           {Prim::creature_unseen, CW_SYM_cube_World_worldStepSite, unseen_on_step_site}};
    for (int i = 0; i < 6; i += 2) {
        std::string why;
        if (!available(sites[i].prim, &why)) {
            KINFO("creature flags: %s is off: %s", prim_name(sites[i].prim), why.c_str());
            continue;
        }
        const uintptr_t a = verified_symbol(sites[i].name, &why);
        const uintptr_t b = a ? verified_symbol(sites[i + 1].name, &why) : 0;
        if (!a || !b || Hooks::get().hook_mid("kyubu", a, side, sites[i].fn, &g_rider_hooks[i], &why) != KY_OK ||
            Hooks::get().hook_mid("kyubu", b, side, sites[i + 1].fn, &g_rider_hooks[i + 1], &why) != KY_OK) {
            KERROR("creature flags: %s is off: cannot hook %s and %s: %s", prim_name(sites[i].prim), sites[i].name, sites[i + 1].name, why.c_str());
            for (int j : {i, i + 1}) {
                if (g_rider_hooks[j]) Hooks::get().remove("kyubu", g_rider_hooks[j]);
                g_rider_hooks[j] = 0;
            }
            continue;
        }
        if (sites[i].prim == Prim::creature_unseen) g_erase_fn = (UnseenEraseFn)verified_symbol(CW_SYM_creature_map_erase, &why);
        KINFO("creature flags: %s installed at 2 sites", prim_name(sites[i].prim));
    }
}

void remove_rider_flag_hooks() {
    for (KyubuId& id : g_rider_hooks) {
        if (id) Hooks::get().remove("kyubu", id);
        id = 0;
    }
    g_flight.valid = false;
    g_build.valid = false;
}

void install_creature_flag_hooks() {
    install_creature_root_hooks();
    install_rider_flag_hooks();
    if (g_hooks[0]) return;
    std::string why;
    if (!available(Prim::creature_flags, &why)) {
        KINFO("creature flags: creature_set_flags is off: %s", why.c_str());
        return;
    }
    uintptr_t sites[7] = {};
    for (int i = 0; i < 7; ++i) {
        sites[i] = verified_symbol(kSiteNames[i], &why);
        if (!sites[i]) {
            KERROR("creature flags: creature_set_flags is off: no site %s: %s", kSiteNames[i], why.c_str());
            return;
        }
    }
    // applyHit runs in the World of whichever host this is: Cube.exe's in single-player, Server.exe's on a server.
    const KyubuSide side = L().host.host == KY_HOST_SERVER ? KY_SIDE_SERVER : KY_SIDE_CLIENT;
    for (int i = 0; i < 7; ++i) {
        if (Hooks::get().hook_mid("kyubu", sites[i], side, kSiteFns[i], &g_hooks[i], &why) != KY_OK) {
            KERROR("creature flags: cannot hook %s: %s", kSiteNames[i], why.c_str());
            remove_creature_flag_hooks();
            return;
        }
    }
    KINFO("creature flags: installed at 7 sites");
}

void remove_creature_flag_hooks() {
    remove_creature_root_hooks();
    remove_rider_flag_hooks();
    for (KyubuId& id : g_hooks) {
        if (id) Hooks::get().remove("kyubu", id);
        id = 0;
    }
}

void fill_creature_flags(KyubuApi& a) { a.creature_set_flags = k_creature_set_flags; }

}  // namespace kyubu::game
