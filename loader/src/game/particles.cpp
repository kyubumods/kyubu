// The particles primitive: one of the game's own particle effects (docs/game-api.md, particle_spawn).
//
// The game spawns a particle effect by building a cube::ParticleData (0x48 bytes: cuwo's particle packet) and pushing it on the particle
// list of the World step's output (`step_out`, list at +0x10) with a std::list push. The controller then plays the output once per frame. A
// mod's effect is queued here and pushed by the cube::World::update detour once the step has run, so that it lands on the output the
// controller plays next and the push runs where the game's own pushes run: the game's thread, under the World's lock.
//
// The record cannot say how long its particles live or how they move after their start, so an effect with any of those (KyubuParticle's
// 1.6 members, the particle_steer primitive) is written into the live particles: the controller keeps them in a std::list of
// cube::Particle (GameController.particles), and each gets its record's exact size. Such a record's size is therefore moved by a few
// units in the last place to a bit pattern no other waiting record has; at each World step the new particles are known by it and then
// followed by their node's address.
#include "particles.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "call.h"
#include "cubeworld/functions.h"
#include "cubeworld/types.h"
#include "game.h"
#include "guard.h"
#include "log.h"
#include "symbols.h"

namespace kyubu::game {

namespace {

constexpr uint32_t kMaxQueued = 512;   // effects waiting for the next step
constexpr uint32_t kMinSize = offsetof(KyubuParticle, spreading) + sizeof(float);
constexpr float kMaxScale = 16.0f;
constexpr float kMaxSpreading = 64.0f;
constexpr float kMaxDrag = 64.0f;
constexpr float kMaxSteerValue = 256.0f;   // rise, seek_speed, seek_reach, seek_shrink
constexpr uint32_t kGameLifeMs = 4000;     // the life the game's constructor gives a particle
constexpr int kStepsToAppear = 3;          // World steps a pushed record's size is looked for among the new particles
constexpr uint32_t kMaxWalked = 6000;      // the game keeps 5000 particles at most: a guard against a corrupt list
constexpr uint32_t kMaxTagSteps = 8192;
constexpr double kUnit = 65536.0;

// What a record says beyond the game's own fields.
struct Steer {
    uint32_t flags = 0, life_ms = 0, life_jitter_ms = 0;
    float scale = 0, scale_end = 0, drag = 0, rise = 0;
    int64_t target[3] = {};
    float speed = 0, reach = 0, shrink = 0;
};

struct Queued {
    cube_ParticleData data;
    bool steered = false;
    Steer steer;
};

struct Pending {   // a pushed record whose particles have not been seen yet
    Steer steer;
    int steps_left = kStepsToAppear;
};

struct Live {      // one particle being followed
    Steer steer;
    uint32_t scale_bits = 0;   // the size as this file last wrote it
    int32_t age = 0;           // its age then: a node the game used again starts over
};

std::mutex g_mu;
std::vector<Queued> g_queue;
// Both are touched by the game thread only (flush_particles), but under g_mu for the tests.
std::unordered_map<uint32_t, Pending> g_pending;   // by the record's size bits
std::unordered_map<uintptr_t, Live> g_live;        // by list node
uint32_t g_tag_counter = 0;

bool finite3(const float* v) { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); }

uint32_t bits_of(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

float float_of(uint32_t u) {
    float f;
    memcpy(&f, &u, 4);
    return f;
}

bool in_range(float v, float max) { return std::isfinite(v) && v >= 0.0f && v <= max; }

// Why the 1.6 members of `p` are refused; empty when they are good.
std::string steer_problem(const KyubuParticle& p) {
    if (p.flags & ~(KY_PARTICLE_COLLIDE | KY_PARTICLE_SEEK)) return fmt("flags is 0x%x: unknown bits", p.flags);
    if (p.life_ms > KY_PARTICLE_LIFE_MAX) return fmt("life_ms is %u, above %u", p.life_ms, KY_PARTICLE_LIFE_MAX);
    const uint32_t life = p.life_ms ? p.life_ms : kGameLifeMs;
    if (p.life_jitter_ms > life) return fmt("life_jitter_ms is %u, above the life of %u", p.life_jitter_ms, life);
    if (!in_range(p.scale_end, kMaxScale)) return fmt("scale_end is outside 0 to %g", kMaxScale);
    if (!in_range(p.drag, kMaxDrag)) return fmt("drag is outside 0 to %g", kMaxDrag);
    if (!(std::isfinite(p.rise) && std::fabs(p.rise) <= kMaxSteerValue)) return fmt("rise is outside -%g to %g", kMaxSteerValue, kMaxSteerValue);
    if (p.flags & KY_PARTICLE_SEEK) {
        if (p.type == KY_PARTICLE_NO_ACCELERATION) return "type 3 particles do not move: they cannot seek";
        if (!(in_range(p.seek_speed, kMaxSteerValue) && p.seek_speed > 0.0f)) return fmt("seek_speed is outside above 0 to %g", kMaxSteerValue);
        if (!in_range(p.seek_reach, kMaxSteerValue)) return fmt("seek_reach is outside 0 to %g", kMaxSteerValue);
        if (!in_range(p.seek_shrink, kMaxSteerValue)) return fmt("seek_shrink is outside 0 to %g", kMaxSteerValue);
    }
    return std::string();
}

// A size as near `scale` as can be told apart from every waiting record's. Called with g_mu held.
float tagged_scale(float scale) {
    const uint32_t base = bits_of(scale);
    for (uint32_t i = 0; i < kMaxTagSteps; ++i) {
        const uint32_t tag = base - 1 - (g_tag_counter++ % kMaxTagSteps);   // downwards, so the largest size stays within bounds
        if (!g_pending.count(tag)) return float_of(tag);
    }
    return scale;
}

KyubuResult KYUBU_CALL k_particle_spawn(KyubuModHandle self, const KyubuParticle* p) {
    GameCall g(self, Prim::particles, "particle_spawn");   // client-only (kSideRules)
    if (!g) return g.result();
    if (!p || p->size < kMinSize)
        return g.refuse(KY_E_INVALID_ARG, p ? fmt("p->size is %u, below %u", p->size, kMinSize) : "p is NULL");
    if (p->type > KY_PARTICLE_NO_GRAVITY) return g.refuse(KY_E_INVALID_ARG, fmt("type is %u, above %u", p->type, KY_PARTICLE_NO_GRAVITY));
    if (p->count < 1 || p->count > KY_PARTICLE_COUNT_MAX)
        return g.refuse(KY_E_INVALID_ARG, fmt("count is %u, outside 1 to %u", p->count, KY_PARTICLE_COUNT_MAX));
    if (!finite3(p->accel) || !std::isfinite(p->scale) || !std::isfinite(p->spreading))
        return g.refuse(KY_E_INVALID_ARG, "accel, scale or spreading is not a finite number");
    if (!(p->scale > 0.0f && p->scale <= kMaxScale)) return g.refuse(KY_E_INVALID_ARG, fmt("scale is %g, outside above 0 to %g", p->scale, kMaxScale));
    if (!(p->spreading >= 0.0f && p->spreading <= kMaxSpreading))
        return g.refuse(KY_E_INVALID_ARG, fmt("spreading is %g, outside 0 to %g", p->spreading, kMaxSpreading));
    for (int i = 0; i < 4; ++i)
        if (!(p->color[i] >= 0.0f && p->color[i] <= 1.0f)) return g.refuse(KY_E_INVALID_ARG, fmt("color[%d] is outside 0 to 1", i));

    KyubuParticle full = {};   // a caller built before 1.6 stops at `spreading`: the rest reads as zero
    memcpy(&full, p, std::min<size_t>(p->size, sizeof full));
    const bool steered = full.flags || full.life_ms || full.life_jitter_ms || full.scale_end != 0.0f || full.drag != 0.0f || full.rise != 0.0f;
    if (steered) {
        const std::string why = steer_problem(full);
        if (!why.empty()) return g.refuse(KY_E_INVALID_ARG, why);
        if (!g.need(Prim::particle_steer)) return g.result();
    }

    Queued q;
    memset(&q.data, 0, sizeof q.data);
    q.data.pos.x = p->pos[0];
    q.data.pos.y = p->pos[1];
    q.data.pos.z = p->pos[2];
    for (int i = 0; i < 3; ++i) q.data.accel[i] = p->accel[i];
    for (int i = 0; i < 4; ++i) q.data.color[i] = p->color[i];
    q.data.scale = p->scale;
    q.data.count = p->count;
    q.data.particle_type = p->type;
    q.data.spreading = p->spreading;
    if (steered) {
        Steer& s = q.steer;
        q.steered = true;
        s.flags = full.flags;
        s.life_ms = full.life_ms;
        s.life_jitter_ms = full.life_jitter_ms;
        s.scale = full.scale;
        s.scale_end = full.scale_end;
        s.drag = full.drag;
        s.rise = full.rise;
        memcpy(s.target, full.target, sizeof s.target);
        s.speed = full.seek_speed;
        s.reach = full.seek_reach;
        s.shrink = full.seek_shrink;
    }

    std::lock_guard<std::mutex> lock(g_mu);
    if (g_queue.size() >= kMaxQueued)
        return g.refuse(KY_E_REFUSED, fmt("%u effects are waiting for the next World step already", kMaxQueued));
    g_queue.push_back(q);
    return KY_OK;
}

// What a particle gets when it is first seen.
void start_particle(cube_Particle& p, const Steer& s) {
    if (s.life_ms || s.life_jitter_ms) {
        int32_t life = s.life_ms ? (int32_t)s.life_ms : p.lifetime;
        if (s.life_jitter_ms) life -= (int32_t)((double)std::rand() / RAND_MAX * s.life_jitter_ms);
        p.lifetime = life;
    }
    if (s.flags & KY_PARTICLE_COLLIDE) p.collides_with_blocks = 1;
}

// One World step of `dt` seconds.
void steer_particle(cube_Particle& p, const Steer& s, float dt) {
    float* vel = p.velocity;
    if (s.drag != 0.0f) {
        const float k = std::exp(-s.drag * dt);
        for (int i = 0; i < 3; ++i) vel[i] *= k;
    }
    if (s.rise != 0.0f) vel[2] += s.rise * dt;
    bool sized_by_way = false;
    if (s.flags & KY_PARTICLE_SEEK) {
        const int64_t pos[3] = {p.position.x, p.position.y, p.position.z};
        double d[3], dist = 0;
        for (int i = 0; i < 3; ++i) {
            d[i] = (double)(s.target[i] - pos[i]) / kUnit;
            dist += d[i] * d[i];
        }
        dist = std::sqrt(dist);
        if (s.scale_end > 0.0f && s.shrink > 0.0f) {
            sized_by_way = true;
            if (dist < s.shrink) {
                const float want = s.scale_end + (s.scale - s.scale_end) * (float)(dist / s.shrink);
                p.size = s.scale_end < s.scale ? std::min(p.size, want) : std::max(p.size, want);
            }
        }
        if (dist <= s.reach || dist <= 0.001) {
            p.lifetime = 0;   // the game removes it at its next update
            vel[0] = vel[1] = vel[2] = 0.0f;
        } else {
            double speed = s.speed;
            if (dt > 0.0f && speed * dt > dist) speed = dist / dt;   // no overshoot
            for (int i = 0; i < 3; ++i) vel[i] = (float)(d[i] * speed / dist);
        }
    }
    if (s.scale_end > 0.0f && !sized_by_way && p.lifetime > 0) {
        const float t = std::min(1.0f, std::max(0.0f, (float)p.age / (float)p.lifetime));
        p.size = s.scale + (s.scale_end - s.scale) * t;
    }
}

struct ListNode {
    ListNode* next;
    ListNode* prev;
};
constexpr uint32_t kNodeValue = 8;   // a std::list node: next, prev, then the particle (8-byte aligned)

// The controller's live particles: the list's head node, or null.
ListNode* live_head() {
    const uintptr_t global = verified_symbol("cube::game_controller");
    uintptr_t controller = 0;
    std_list list = {};
    if (!global || !safe_read(global, &controller, 4) || !controller) return nullptr;
    if (!safe_read(controller + offsetof(cube_GameController, particles), &list, sizeof list)) return nullptr;
    return (ListNode*)list.head;
}

// One pass over the live particles. Called with g_mu held, on the game thread.
void steer_live(float dt) {
    if (g_pending.empty() && g_live.empty()) return;
    ListNode* head = live_head();
    std::unordered_map<uintptr_t, Live> seen;
    if (head) {
        uint32_t n = 0;
        for (ListNode* node = head->next; node && node != head && n < kMaxWalked; node = node->next, ++n) {
            cube_Particle& p = *(cube_Particle*)((char*)node + kNodeValue);
            const uint32_t bits = bits_of(p.size);
            auto live = g_live.find((uintptr_t)node);
            Live l;
            if (live != g_live.end() && live->second.scale_bits == bits && p.age >= live->second.age) {
                l = live->second;
            } else {
                auto pending = g_pending.find(bits);
                if (pending == g_pending.end()) continue;
                l.steer = pending->second.steer;
                l.steer.scale = p.size;
                start_particle(p, l.steer);
            }
            steer_particle(p, l.steer, dt);
            l.scale_bits = bits_of(p.size);
            l.age = p.age;
            seen.emplace((uintptr_t)node, l);
        }
    }
    g_live.swap(seen);
    for (auto it = g_pending.begin(); it != g_pending.end();)
        it = --it->second.steps_left <= 0 ? g_pending.erase(it) : std::next(it);
}

}  // namespace

void fill_particles(KyubuApi& a) { a.particle_spawn = k_particle_spawn; }

void flush_particles(void* step_out, int dt_ms) {
    std::vector<Queued> now;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        steer_live(dt_ms > 0 ? (float)dt_ms * 0.001f : 0.0f);   // the particles of earlier steps, before this step's are pushed
        if (!step_out || g_queue.empty()) return;
        now.swap(g_queue);
    }
    // The list is cube::StepOutput.particles; the push is the game's own, a thiscall on the list. Checked here, not at spawn: the loader
    // may have been asked before the first step.
    const cw_step_output_push_particle_fn push = (cw_step_output_push_particle_fn)verified_symbol(CW_SYM_step_output_push_particle);
    if (!push) return;
    void* list = (char*)step_out + offsetof(cube_StepOutput, particles);
    for (auto& q : now) {
        if (q.steered) {
            std::lock_guard<std::mutex> lock(g_mu);
            q.data.scale = tagged_scale(q.data.scale);
            g_pending[bits_of(q.data.scale)] = Pending{q.steer, kStepsToAppear};
        }
        push(list, nullptr, &q.data);
    }
}

unsigned queued_particles_for_test() {
    std::lock_guard<std::mutex> lock(g_mu);
    return (unsigned)g_queue.size();
}

unsigned followed_particles_for_test() {
    std::lock_guard<std::mutex> lock(g_mu);
    return (unsigned)g_live.size();
}

void clear_particles_for_test() {
    std::lock_guard<std::mutex> lock(g_mu);
    g_queue.clear();
    g_pending.clear();
    g_live.clear();
}

}  // namespace kyubu::game
