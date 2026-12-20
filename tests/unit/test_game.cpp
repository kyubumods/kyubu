#include "doctest.h"

#include "creature_kinds.h"

#include "abilities.h"
#include "ability_bar.h"
#include "ability_rank_bind.h"
#include "ability_step.h"
#include "api.h"
#include "call.h"
#include "cubeworld/layout.h"
#include "events.h"
#include "game_hooks.h"
#include "game.h"
#include "handles.h"
#include "loader.h"
#include "log.h"
#include "luart.h"
#include "modmanager.h"
#include "combat_events.h"
#include "creature_flags.h"
#include "lights.h"
#include "model_props.h"
#include "mod_items.h"
#include "render_draw.h"
#include "terrain.h"
#include "game/creature_visuals.h"
#include "game/draw_events.h"
#include "game/particles.h"   // not "particles.h": tools/animator has one too, and comes first on the include path
#include "game/creature_calls.h"
#include "registry.h"
#include "symbols.h"
#include "world.h"
#include "pet.h"
#include "progression.h"
#include "riding.h"
#include "world_step.h"
#include "worldgen.h"
#include "shots.h"
#include "server_hits.h"
#include "structure_props.h"
#include "structures.h"
#include "structgen/stamp.h"
#include "structgen/grow.h"

#include <d3d9.h>
#include <limits>
#include <array>
#include <cmath>
#include <functional>
#include <filesystem>
#include <thread>

using namespace kyubu;

#ifdef _MSC_VER
#define NOINLINE __declspec(noinline)
#else
#define NOINLINE __attribute__((noinline))
#endif

// Stand-ins for the game functions the base detours, and for Cube.exe's controller global. The World step has
// cube::World::update's ABI (__thiscall, three stack arguments) and runs g_inside_step as the step's own work.
static void (*volatile g_inside_step)() = nullptr;
extern "C" NOINLINE void __fastcall game_test_world_update(cube_World* self, void*, int32_t dt, void* out, void* in) {
    volatile int x = dt;
    (void)x; (void)self; (void)out; (void)in;
    if (g_inside_step) g_inside_step();
}
static void (*volatile g_dtor_ran)(cube_Creature*) = nullptr;
extern "C" NOINLINE void __fastcall game_test_creature_dtor(cube_Creature* self, void*) {
    if (g_dtor_ran) g_dtor_ran(self);
}
static cube_GameController* game_test_controller = nullptr;

// Stand-ins for the spawn recipe's five game functions (primitives.md, Spawn), with the game's ABIs. Each writes its
// call to g_recipe (when set), so a test sees the order, the arguments, and whether the insert ran inside a step. The
// allocator keeps what it gave out in g_allocated; the map's operator[] hands out slots of g_slots and remembers the
// map it was called on.
static std::vector<std::string>* g_recipe = nullptr;
static std::vector<void*> g_allocated;
static cube_Creature* g_slots[256] = {};
static int g_slot_count = 0;
static std_map* g_slot_map = nullptr;
extern "C" NOINLINE void* __cdecl game_test_operator_new(uint32_t size) {
    if (g_recipe) g_recipe->push_back(fmt("new 0x%X", size));
    void* p = VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (size < 0x100) memset(p, 0xCD, size);   // a behaviour object: the game's allocator does not clear it either
    g_allocated.push_back(p);
    return p;
}
extern "C" NOINLINE cube_Creature* __fastcall game_test_creature_ctor(cube_Creature* self, void*, const uint64_t* id) {
    self->id = *id;
    if (g_recipe) g_recipe->push_back(fmt("construct %lld", (long long)*id));
    return self;
}
extern "C" NOINLINE float __fastcall game_test_max_hp(cube_Creature* self, void*) {
    if (g_recipe) g_recipe->push_back(fmt("max hp: type %u, level %d", self->data.entity_type, self->data.level));
    return 100.0f + (float)self->data.level;
}
extern "C" NOINLINE void __cdecl game_test_appearance(uint32_t* type, cube_AppearanceData* look, const void* style) {
    if (g_recipe) g_recipe->push_back(fmt("look %u%s", *type, style ? ", with a style" : ""));
    *(uint8_t*)look = 0xA5;
}
static std_map* g_erased_map = nullptr;
static void* g_erased_node = nullptr;
extern "C" NOINLINE void* __fastcall game_test_map_erase(std_map* self, void*, void** out_next, void* node) {
    g_erased_map = self;
    g_erased_node = node;
    *out_next = nullptr;
    return out_next;
}
extern "C" NOINLINE cube_Creature** __fastcall game_test_map_slot(std_map* self, void*, const uint64_t* id) {
    g_slot_map = self;
    if (g_recipe) g_recipe->push_back(fmt("insert %lld, in a step: %d", (long long)*id, kyubu::game::in_step() ? 1 : 0));
    return &g_slots[g_slot_count++ % 256];
}

// Stand-ins for the behaviour recipe's six functions (primitives.md, Behavior): the constructors log their call, and
// the append logs which allocation it appends to which (by the order of the allocator's blocks: 0 is the creature).
static int alloc_index(const void* p) {
    for (size_t i = 0; i < g_allocated.size(); ++i)
        if (g_allocated[i] == p) return (int)i;
    return -1;
}
extern "C" NOINLINE cube_SequentialBehavior* __fastcall game_test_sequence_ctor(cube_SequentialBehavior* self, void*) {
    if (g_recipe) g_recipe->push_back(fmt("sequence %d", alloc_index(self)));
    return self;
}
extern "C" NOINLINE cube_CombatBehavior* __fastcall game_test_combat_ctor(cube_CombatBehavior* self, void*, float value) {
    if (g_recipe) g_recipe->push_back(fmt("combat %d, value %.1f", alloc_index(self), value));
    return self;
}
extern "C" NOINLINE cube_LookAtPlayerBehavior* __fastcall game_test_look_at_ctor(cube_LookAtPlayerBehavior* self, void*) {
    if (g_recipe) g_recipe->push_back(fmt("look at player %d", alloc_index(self)));
    return self;
}
extern "C" NOINLINE cube_RandomWalkBehavior* __fastcall game_test_walk_ctor(cube_RandomWalkBehavior* self, void*) {
    if (g_recipe) g_recipe->push_back(fmt("random walk %d", alloc_index(self)));
    return self;
}
extern "C" NOINLINE cube_CompanionBehavior* __fastcall game_test_companion_ctor(cube_CompanionBehavior* self, void*) {
    if (g_recipe) g_recipe->push_back(fmt("companion %d, +4 %08X", alloc_index(self), *(const uint32_t*)((const uint8_t*)self + 4)));
    return self;
}
extern "C" NOINLINE cube_WalkPathBehavior* __fastcall game_test_path_ctor(cube_WalkPathBehavior* self, void*, float value) {
    if (g_recipe)
        g_recipe->push_back(fmt("walk path %d, value %.1f, +0x14 %08X", alloc_index(self), value,
                                *(const uint32_t*)((const uint8_t*)self + 0x14)));
    return self;
}
extern "C" NOINLINE void __fastcall game_test_waypoint(void* vec, void*, const cube_LongVector3* v) {
    if (g_recipe)
        g_recipe->push_back(fmt("waypoint to %d: %lld, %lld, %lld", alloc_index((uint8_t*)vec - 4), (long long)v->x,
                                (long long)v->y, (long long)v->z));
}
extern "C" NOINLINE void __fastcall game_test_push_back(void* list, void*, void** value) {
    if (!g_recipe) return;
    const int seq = alloc_index((uint8_t*)list - 4);
    g_recipe->push_back(fmt("append %d to the list of %d", alloc_index(*value), seq));
}

// Stand-in for the game's list push of the World step output's particle list (primitives.md, Particles): thiscall(list, particle).
struct ParticlePush {
    void* list;
    cube_ParticleData data;
};
static std::vector<ParticlePush>* g_particle_pushes = nullptr;
extern "C" NOINLINE void __fastcall game_test_push_particle(void* list, void*, const cube_ParticleData* p) {
    if (g_particle_pushes) g_particle_pushes->push_back({list, *p});
}

// Stand-in for std::list<cube::Projectile>::push_back (primitives.md, Player shots): thiscall(list, projectile).
struct ProjectilePush {
    void* list;
    cube_Projectile p;
};
static std::vector<ProjectilePush>* g_projectile_pushes = nullptr;
extern "C" NOINLINE void __fastcall game_test_push_projectile(void* list, void*, const cube_Projectile* p) {
    if (g_projectile_pushes) g_projectile_pushes->push_back({list, *p});
}

// Stand-in for the push_back of the frame's light vector (primitives.md, Lights): thiscall(vector, light).
struct LightPush {
    void* vector;
    cube_Light light;
};
static std::vector<LightPush>* g_light_pushes = nullptr;
extern "C" NOINLINE void __fastcall game_test_push_light(void* vector, void*, const cube_Light* l) {
    if (g_light_pushes) g_light_pushes->push_back({vector, *l});
}

// Stand-ins for the sound engine's load and play (thiscall) and the game's play_sound (primitives.md, Sound): what they were asked.
struct SoundCalls {
    std::vector<std::string> loaded;
    int32_t handle = 0;
    float volume = 0, pitch = 0;
    int plays = 0;
    int32_t game_id = -1;
    cube_LongVector3 game_pos = {};
};
static SoundCalls* g_sound_calls = nullptr;
extern "C" NOINLINE int32_t __fastcall game_test_load_sound(void*, void*, const std_string* name) {
    if (!g_sound_calls) return 0;
    const char* text = name->capacity >= sizeof name->bx.buf ? name->bx.ptr : name->bx.buf;
    g_sound_calls->loaded.emplace_back(text, name->size);
    return std::string(text, name->size) == "missing.wav" ? 0 : 7;
}
extern "C" NOINLINE void __fastcall game_test_play_handle(void*, void*, int32_t handle, float volume, float, float pitch, int32_t) {
    if (!g_sound_calls) return;
    ++g_sound_calls->plays;
    g_sound_calls->handle = handle;
    g_sound_calls->volume = volume;
    g_sound_calls->pitch = pitch;
}
extern "C" NOINLINE void __fastcall game_test_play_sound(cube_GameController*, void*, int32_t id, const cube_LongVector3* pos,
                                                         float volume, float pitch) {
    if (!g_sound_calls) return;
    ++g_sound_calls->plays;
    g_sound_calls->game_id = id;
    g_sound_calls->game_pos = *pos;
    g_sound_calls->volume = volume;
    g_sound_calls->pitch = pitch;
}

// Stand-in for cube::World::hitCreature (primitives.md, World step): records its fourteen arguments and, as the game's normal path
// does, passes hitListSite with its cube::Hit at ESP+0xC4 (a stun chance that came up already in it), then returns g_hit_result.
struct HitCall {
    cube_World* world;
    cube_Creature* target;
    cube_Creature* attacker;
    float damage, chance;
    int32_t critical, powered, magic, ability, allow_block;
    const cube_LongVector3* position;
    cube_FloatVector3 direction;
    void* out;
    void* zones;
    void* projectile;
    cube_Hit hit;   // the Hit as the list site left it
};
static std::vector<HitCall>* g_hit_calls = nullptr;
static bool g_hit_result = true;
static std::function<void(cube_Creature*)> g_hit_inside;   // run while the fake hitCreature is on the stack, with its target
extern "C" NOINLINE bool __fastcall game_test_hit_creature(cube_World* self, void*, cube_Creature* target, cube_Creature* attacker,
                                                          float damage, int32_t critical, int32_t powered, float chance,
                                                          const cube_LongVector3* position, const cube_FloatVector3* direction,
                                                          void* out, void* zones, int32_t magic, int32_t ability, void* projectile,
                                                          int32_t allow_block) {
    alignas(8) uint8_t stack[0xC4 + sizeof(cube_Hit)] = {};
    cube_Hit* hit = (cube_Hit*)(stack + 0xC4);
    hit->stun_duration = 1234;   // what a stun chance that came up leaves: the target's maximum, and z 10
    hit->hit_dir.z = 10.0f;
    hit->damage = damage;
    KyubuCpuContext ctx = {};
    ctx.esp = (uint32_t)(uintptr_t)stack;
    kyubu::game::step_on_list_site(&ctx);
    if (g_hit_inside) g_hit_inside(target);
    if (g_hit_calls)
        g_hit_calls->push_back({self, target, attacker, damage, chance, critical, powered, magic, ability, allow_block, position,
                                *direction, out, zones, projectile, *hit});
    return g_hit_result;
}

// Stand-ins for cube::World::dropItem and cube::World::getZone (primitives.md, World drop): the drop records its arguments, the zone
// lookup answers for the zones in g_loaded_zones (a non-null pointer) and null for the rest.
struct DropCall {
    cube_World* world;
    cube_ItemData item;
    int64_t pos[3];
    float rotation, scale;
    void* zones;
};
static std::vector<DropCall>* g_drop_calls = nullptr;
static std::vector<std::pair<int32_t, int32_t>> g_loaded_zones;
extern "C" NOINLINE void __fastcall game_test_drop_item(cube_World* self, void*, void* item, int64_t* position, float rotation, float scale,
                                                       void* zones) {
    if (g_drop_calls)
        g_drop_calls->push_back({self, *(cube_ItemData*)item, {position[0], position[1], position[2]}, rotation, scale, zones});
}
extern "C" NOINLINE cube_Zone* __fastcall game_test_get_zone(cube_World*, void*, int32_t zx, int32_t zy) {
    for (auto& z : g_loaded_zones)
        if (z.first == zx && z.second == zy) return (cube_Zone*)0x1000;
    return nullptr;
}

// A stand-in for inventory_add (primitives.md, Items): records the inventory, a copy of the item as it was at the call, and the tab.
struct InvAddCall {
    cube_Inventory* inventory;
    cube_ItemData item;
    int32_t tab;
};
static std::vector<InvAddCall>* g_inv_calls = nullptr;
extern "C" NOINLINE void __fastcall game_test_inventory_add(cube_Inventory* self, void*, cube_ItemData* item, int32_t tab) {
    if (g_inv_calls) g_inv_calls->push_back({self, *item, tab});
}

namespace {

std::string code_bytes(const void* f, int n = 24) {
    std::string s;
    for (int i = 0; i < n; ++i) s += fmt("%02X ", ((const uint8_t*)f)[i]);
    return s;
}

// Stand-ins for the creature calls (section 4): numbers that tell the functions apart.
float __fastcall game_test_creature_damage(cube_Creature* c) { return 10.0f + (float)c->data.level; }
float __fastcall game_test_armor(cube_Creature* c, void*) { return 20.0f + (float)c->data.level; }
float __fastcall game_test_resistance(cube_Creature* c, void*) { return 30.0f + (float)c->data.level; }
bool __stdcall game_test_enemies(cube_Creature* a, cube_Creature* b) { return a != b; }
void __fastcall game_test_level_up(cube_Creature* c, void*, cube_World*) {
    while (c->data.current_xp >= 100) { c->data.current_xp -= 100; ++c->data.level; }
}
float __cdecl game_test_riding_speed(int32_t points) { return (float)points; }

// A symbol map of the test build with the base's two functions, Cube.exe's controller global and the spawn recipe's
// five functions.
void load_base_map(const char* update_status, bool with_controller = true, const char* dtor_status = "verified",
                   const char* spawn_status = "verified", const char* behavior_status = "verified",
                   const char* extra_status = "verified") {
    auto& t = SymbolTable::get();
    uintptr_t base = (uintptr_t)GetModuleHandleW(nullptr);
    t.clear();
    t.set_image(base, base);
    auto rva = [&](const void* p) { return (uint32_t)((uintptr_t)p - base); };
    std::string text = fmt(R"(build = "test-build"
[[symbol]]
name = "cube::World::update"
rva = %u
signature = "%s"
convention = "thiscall"
status = "%s"

[[symbol]]
name = "cube::Creature::~Creature"
rva = %u
signature = "%s"
convention = "thiscall"
status = "%s"
)", rva((const void*)&game_test_world_update), code_bytes((const void*)&game_test_world_update).c_str(), update_status,
                           rva((const void*)&game_test_creature_dtor), code_bytes((const void*)&game_test_creature_dtor).c_str(),
                           dtor_status);
    if (with_controller)
        text += fmt("\n[[global]]\nname = \"cube::game_controller\"\nrva = %u\nstatus = \"verified\"\n", rva(&game_test_controller));
    const struct { const char* name; const void* fn; const char* convention; } recipe[] = {
        {"operator_new", (const void*)&game_test_operator_new, "cdecl"},
        {"cube::Creature::Creature", (const void*)&game_test_creature_ctor, "thiscall"},
        {"cube::Creature::maxHp", (const void*)&game_test_max_hp, "thiscall"},
        {"creature_appearance_for_type", (const void*)&game_test_appearance, "cdecl"},
        {"creature_map_slot", (const void*)&game_test_map_slot, "thiscall"},
        {"creature_map_erase", (const void*)&game_test_map_erase, "thiscall"},
        {"creature_damage", (const void*)&game_test_creature_damage, "fastcall"},
        {"cube::Creature::armor", (const void*)&game_test_armor, "thiscall"},
        {"cube::Creature::resistance", (const void*)&game_test_resistance, "thiscall"},
        {"creatures_are_enemies", (const void*)&game_test_enemies, "stdcall"},
        {"creature_level_up", (const void*)&game_test_level_up, "thiscall"},
        {"riding_speed", (const void*)&game_test_riding_speed, "cdecl"},
    };
    for (auto& f : recipe)
        text += fmt("\n[[symbol]]\nname = \"%s\"\nrva = %u\nsignature = \"%s\"\nconvention = \"%s\"\nstatus = \"%s\"\n",
                    f.name, rva(f.fn), code_bytes(f.fn).c_str(), f.convention, spawn_status);
    const struct { const char* name; const void* fn; } behavior[] = {
        {"cube::SequentialBehavior::SequentialBehavior", (const void*)&game_test_sequence_ctor},
        {"cube::CombatBehavior::CombatBehavior", (const void*)&game_test_combat_ctor},
        {"cube::LookAtPlayerBehavior::LookAtPlayerBehavior", (const void*)&game_test_look_at_ctor},
        {"cube::RandomWalkBehavior::RandomWalkBehavior", (const void*)&game_test_walk_ctor},
        {"std::list::push_back", (const void*)&game_test_push_back},
    };
    for (auto& f : behavior)
        text += fmt("\n[[symbol]]\nname = \"%s\"\nrva = %u\nsignature = \"%s\"\nconvention = \"thiscall\"\nstatus = \"%s\"\n",
                    f.name, rva(f.fn), code_bytes(f.fn).c_str(), behavior_status);
    // the companion and walk-path classes (their own primitives, behavior_companion and behavior_path)
    const struct { const char* name; const void* fn; } extras[] = {
        {"cube::CompanionBehavior::CompanionBehavior", (const void*)&game_test_companion_ctor},
        {"cube::WalkPathBehavior::WalkPathBehavior", (const void*)&game_test_path_ctor},
        {"WaypointVector::push_back", (const void*)&game_test_waypoint},
        {"step_output_push_particle", (const void*)&game_test_push_particle},
        {"light_vector_push", (const void*)&game_test_push_light},
        {"cube::World::hitCreature", (const void*)&game_test_hit_creature},
        {"cube::World::dropItem", (const void*)&game_test_drop_item},
        {"cube::World::getZone", (const void*)&game_test_get_zone},
        {"inventory_add", (const void*)&game_test_inventory_add},
        {"std_list_projectile_push_back", (const void*)&game_test_push_projectile},
        {"cube::XAudio2Engine::loadSound", (const void*)&game_test_load_sound},
        {"cube::XAudio2Engine::play", (const void*)&game_test_play_handle},
        {"play_sound", (const void*)&game_test_play_sound},
    };
    for (auto& f : extras)
        text += fmt("\n[[symbol]]\nname = \"%s\"\nrva = %u\nsignature = \"%s\"\nconvention = \"thiscall\"\nstatus = \"%s\"\n",
                    f.name, rva(f.fn), code_bytes(f.fn).c_str(), extra_status);
    std::vector<std::string> errors;
    t.load_text(text, "game-test.toml", "test-build", "kyubu", errors);
    REQUIRE(errors.empty());
}

bool contains(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

}  // namespace

TEST_CASE("game-api: entry not verified on this build") {
    Loader& l = L();
    const HostInfo saved = l.host;
    l.host.host = KY_HOST_CLIENT;
    l.host.build_id = "test-build";
    const KyubuApi* api = api_table();
    char why[256] = {};

    load_base_map("candidate");
    const std::string before = code_bytes((const void*)&game_test_world_update);
    const uint64_t seq = Log::get().sequence();
    game::boot();
    CHECK(api->game_available("world", why, sizeof why) == KY_E_UNAVAILABLE);
    CHECK_MESSAGE(contains(why, "cube::World::update: candidate, not verified (test-build)"), why);
    CHECK(api->game_available("handles", why, sizeof why) == KY_E_UNAVAILABLE);   // every primitive needs world
    CHECK_MESSAGE(contains(why, "needs world"), why);
    CHECK(api->game_available("world", nullptr, 0) == KY_E_UNAVAILABLE);
    CHECK(api->game_available("no_such_primitive", why, sizeof why) == KY_E_NOT_FOUND);
    CHECK(api->game_available(nullptr, why, sizeof why) == KY_E_INVALID_ARG);
    // the log names the primitive and the entry once
    int named = 0;
    for (auto& line : Log::get().since(seq))
        if (contains(line.text, "game API: world is unavailable") && contains(line.text, "cube::World::update")) ++named;
    CHECK(named == 1);
    // the game's memory is unchanged: nothing hooked the unverified function
    CHECK(code_bytes((const void*)&game_test_world_update) == before);

    // every entry verified: both primitives are available
    load_base_map("verified");
    game::check_entries();
    CHECK_MESSAGE(api->game_available("world", why, sizeof why) == KY_OK, why);
    CHECK(api->game_available("handles", why, sizeof why) == KY_OK);

    // Cube.exe's entries only block Cube.exe: without the controller global, Server.exe still has a World
    load_base_map("verified", false);
    game::check_entries();
    CHECK(api->game_available("world", why, sizeof why) == KY_E_UNAVAILABLE);
    CHECK_MESSAGE(contains(why, "cube::game_controller: not in the symbol map"), why);
    l.host.host = KY_HOST_SERVER;
    game::check_entries();
    CHECK(api->game_available("world", why, sizeof why) == KY_OK);

    SymbolTable::get().clear();
    l.host = saved;
    game::check_entries();
}

TEST_CASE("game-api: primitive limited to some builds") {
    Loader& l = L();
    const HostInfo saved = l.host;
    l.host.build_id = "test-build";
    const KyubuApi* api = api_table();
    char why[256] = {};
    load_base_map("verified", false);
    game::limit_builds_for_test(game::Prim::handles, 1u << KY_HOST_CLIENT);

    l.host.host = KY_HOST_SERVER;
    const uint64_t seq = Log::get().sequence();
    game::check_entries();
    CHECK(api->game_available("handles", why, sizeof why) == KY_E_UNAVAILABLE);
    CHECK_MESSAGE(std::string(why) == "not mapped for Server.exe yet", why);
    CHECK(api->game_available("world", why, sizeof why) == KY_OK);   // the other primitives are not limited
    int named = 0;
    for (auto& line : Log::get().since(seq))
        if (contains(line.text, "game API: handles is unavailable") && contains(line.text, "not mapped for Server.exe")) ++named;
    CHECK(named == 1);

    // on its own build it is available again; a limit to Server.exe blocks Cube.exe
    load_base_map("verified");
    l.host.host = KY_HOST_CLIENT;
    game::check_entries();
    CHECK_MESSAGE(api->game_available("handles", why, sizeof why) == KY_OK, why);
    game::limit_builds_for_test(game::Prim::handles, 1u << KY_HOST_SERVER);
    game::check_entries();
    CHECK(api->game_available("handles", why, sizeof why) == KY_E_UNAVAILABLE);
    CHECK_MESSAGE(std::string(why) == "not mapped for Cube.exe yet", why);

    // taking the limit back restores entries.inc's own rule (handles has no GAME_BUILDS line)
    game::limit_builds_for_test(game::Prim::handles, 0);
    game::check_entries();
    CHECK(api->game_available("handles", why, sizeof why) == KY_OK);

    SymbolTable::get().clear();
    l.host = saved;
    game::check_entries();
}

TEST_CASE("game-api: type entries and the loader's layouts") {
    // Whatever the mapping says today, each compiled enum and struct is judged by its own status.
    int verified = 0, candidate = 0;
    for (auto& en : cw_layout_enums) {
        if (!*en.name) continue;
        const std::string p = game::type_problem(en.name);
        if (en.verified) { CHECK_MESSAGE(p.empty(), en.name); ++verified; }
        else { CHECK_MESSAGE(p == "candidate in the loader's layouts", en.name); ++candidate; }
    }
    CHECK(verified + candidate == CW_LAYOUT_ENUM_COUNT);
    for (auto& t : cw_layout_types)
        if (*t.name) CHECK_MESSAGE(game::type_problem(t.name).empty() == (t.verified != 0), t.name);
    CHECK(game::type_problem("cube::NoSuchType") == "not in the loader's layouts");
}

TEST_CASE("game-api: a field entry is judged by the field's own status, not its struct's") {
    // cube::AppearanceData is a candidate struct with a verified `scale` (creature_state's box, 10.7) and candidate fields
    CHECK(game::type_problem("cube::AppearanceData") == "candidate in the loader's layouts");
    CHECK(game::field_problem("cube::AppearanceData.scale").empty());
    CHECK(game::field_problem("cube::AppearanceData.hair_red") == "candidate in the loader's layouts");
    CHECK(game::field_problem("cube::AppearanceData.no_such_field") == "not in the loader's layouts");
    CHECK(game::field_problem("cube::CreatureData.ray_hit").empty());
}

namespace {

const CwLayoutEnum* compiled_enum(const char* name) {
    for (auto& en : cw_layout_enums)
        if (std::string(en.name) == name) return &en;
    return nullptr;
}

using EnumValues = std::vector<std::pair<int64_t, std::string>>;

// Every value game_enum hands out for an enum, in its order.
EnumValues enum_values(const char* name) {
    EnumValues out;
    char buf[128];
    int64_t v = 0;
    for (uint32_t i = 0; api_table()->game_enum(name, i, &v, buf, sizeof buf) == KY_OK; ++i) out.push_back({v, buf});
    return out;
}

// The same enum's values from the loader's layouts, in value order.
EnumValues layout_values(const CwLayoutEnum& en) {
    EnumValues out;
    for (uint32_t i = 0; i < en.value_count; ++i) out.push_back({en.values[i].value, en.values[i].name});
    std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    return out;
}

// A fresh folder under %TEMP% for one test.
std::string temp_dir(const char* name) {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    std::filesystem::path p = std::filesystem::path(tmp) / (std::string("kyubu-game-") + name + "-" + std::to_string(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(p, ec);
    std::filesystem::create_directories(p);
    return narrow(p.wstring());
}

}  // namespace

TEST_CASE("game-api: entity types") {
    const CwLayoutEnum* types = compiled_enum("cube::EntityType");
    REQUIRE(types);
    REQUIRE(types->verified);   // raised by the mapping
    const EnumValues got = enum_values("cube::EntityType");
    CHECK(got.size() == types->value_count);
    CHECK(got == layout_values(*types));   // every value with its name
    for (size_t i = 1; i < got.size(); ++i) CHECK(got[i - 1].first <= got[i].first);   // in value order
    // any thread, any phase: no world is loaded here, and another thread gets the same list
    EnumValues other;
    std::thread t([&] { other = enum_values("cube::EntityType"); });
    t.join();
    CHECK(other == got);

    const KyubuApi* api = api_table();
    char buf[64] = "x";
    int64_t v = -1;
    CHECK(api->game_enum("cube::EntityType", types->value_count, &v, buf, sizeof buf) == KY_E_NOT_FOUND);   // past the last
    CHECK(std::string(buf).empty());
    CHECK(api->game_enum("cube::EntityType", 0, nullptr, buf, sizeof buf) == KY_OK);   // the value may be NULL
    CHECK(std::string(buf) == got[0].second);
    CHECK(api->game_enum("cube::EntityType", 0, &v, buf, 2) == KY_E_BUFFER);   // the name does not fit
    CHECK(api->game_enum("cube::EntityType", 0, &v, nullptr, 0) == KY_E_BUFFER);
    CHECK(api->game_enum("cube::NoSuchEnum", 0, &v, buf, sizeof buf) == KY_E_NOT_FOUND);
    CHECK_MESSAGE(std::string(buf) == "no enum 'cube::NoSuchEnum' in the loader's layouts", buf);
    CHECK(api->game_enum("", 0, &v, buf, sizeof buf) == KY_E_NOT_FOUND);
    CHECK(api->game_enum(nullptr, 0, &v, buf, sizeof buf) == KY_E_INVALID_ARG);
}

TEST_CASE("game-api: candidate enum") {
    // when this was written); a verified one lists exactly its values.
    const KyubuApi* api = api_table();
    int candidates = 0;
    for (auto& en : cw_layout_enums) {
        if (!*en.name) continue;
        if (en.verified) {
            CHECK_MESSAGE(enum_values(en.name) == layout_values(en), en.name);
            continue;
        }
        ++candidates;
        char why[256] = {};
        int64_t v = 12345;
        CHECK(api->game_enum(en.name, 0, &v, why, sizeof why) == KY_E_UNAVAILABLE);
        CHECK_MESSAGE(std::string(why) == std::string(en.name) + " is candidate in the loader's layouts, not verified", why);
        CHECK(v == 12345);   // no value handed out
        CHECK(api->game_enum(en.name, 0, &v, nullptr, 0) == KY_E_UNAVAILABLE);
    }
    WARN_MESSAGE(candidates > 0, "no candidate enum is left in the layouts: only verified ones were checked");
}

TEST_CASE("game-api: kyubu.game.enum in Lua") {
    const CwLayoutEnum* types = compiled_enum("cube::EntityType");
    REQUIRE(types);
    const EnumValues expected = layout_values(*types);
    REQUIRE(!expected.empty());
    const CwLayoutEnum* candidate = nullptr;
    for (auto& en : cw_layout_enums)
        if (*en.name && !en.verified && !candidate) candidate = &en;

    Loader& l = L();
    const std::string saved_kyubu = l.kyubu_dir, saved_mods = l.mods_dir;
    const auto saved_host = l.host.host;
    const auto saved_mode = l.mode;
    const auto saved_phase = l.phase.load();
    const std::string game_dir = temp_dir("lua-enum");
    l.kyubu_dir = game_dir + "/kyubu";
    l.mods_dir = game_dir + "/mods";
    l.host.host = KY_HOST_CLIENT;
    l.mode = KY_MODE_MENU_OR_SINGLEPLAYER;
    l.phase = KY_PHASE_PREINIT;
    const std::string mod = l.mods_dir + "/fx_game_enum";
    REQUIRE(make_dirs(mod + "/scripts"));
    REQUIRE(write_text(mod + "/mod.toml", "id = \"fx_game_enum\"\nname = \"Game API: enums from Lua\"\n"
                                          "version = \"1.0.0\"\nkyubu = \"^1.0\"\nsides = [\"client\"]\ntrust = \"full\"\n"
                                          "description = \"Unit test: kyubu.game.enum.\"\n\n[scripts]\nclient = \"scripts/client.lua\"\n"));
    REQUIRE(write_text(mod + "/scripts/client.lua", std::string(R"(
local r = {}
local types, why = kyubu.game.enum("cube::EntityType")
if types then
  local ordered = true
  for i = 2, #types do ordered = ordered and types[i - 1].value <= types[i].value end
  r[#r + 1] = "types=" .. #types .. " ordered=" .. tostring(ordered) .. " first=" .. types[1].value .. "=" .. types[1].name
    .. " last=" .. types[#types].value .. "=" .. types[#types].name
else
  r[#r + 1] = "types=nil/" .. tostring(why)
end
local none, none_why = kyubu.game.enum("cube::NoSuchEnum")
r[#r + 1] = "unknown=" .. tostring(none) .. "/" .. tostring(none_why)
local candidate = ")") + (candidate ? candidate->name : "") + R"("
if candidate ~= "" then
  local c, c_why = kyubu.game.enum(candidate)
  r[#r + 1] = "candidate=" .. tostring(c) .. "/" .. tostring(c_why)
end
kyubu.info("fx_game_enum: " .. table.concat(r, " | "))
)"));

    const uint64_t seq = Log::get().sequence();
    auto& mm = ModManager::get();
    mm.discover_and_resolve();
    mm.load_native();
    LuaRuntime::get().load_all();
    std::string line;
    for (auto& entry : Log::get().since(seq))
        if (contains(entry.text, "fx_game_enum: ")) line = entry.text;
    Mod* m = mm.find("fx_game_enum");
    REQUIRE(m);
    CHECK(m->state == ModState::Loaded);
    std::string want = fmt("fx_game_enum: types=%u ordered=true first=%lld=%s last=%lld=%s | unknown=nil/no enum "
                           "'cube::NoSuchEnum' in the loader's layouts", (unsigned)expected.size(),
                           (long long)expected.front().first, expected.front().second.c_str(),
                           (long long)expected.back().first, expected.back().second.c_str());
    if (candidate) want += fmt(" | candidate=nil/%s is candidate in the loader's layouts, not verified", candidate->name);
    CHECK_MESSAGE(contains(line, want.c_str()), line);

    // leave no mods behind for other tests
    l.mods_dir = temp_dir("lua-enum-empty");
    mm.discover_and_resolve();
    l.kyubu_dir = saved_kyubu;
    l.mods_dir = saved_mods;
    l.host.host = saved_host;
    l.mode = saved_mode;
    l.phase = saved_phase;
}

namespace {

// One World step, the way the game makes one: through the (detoured) cube::World::update.
void step(cube_World* w) {
    auto volatile update = &game_test_world_update;
    update(w, nullptr, 20, nullptr, nullptr);
}

// A game-API function for the tests: sets the World's `joined` through the checks every function makes.
KyubuResult test_set_joined(KyubuSide side, std::string* why = nullptr) {
    game::WorldAccess w(game::Prim::world, side);
    if (!w) {
        if (why) *why = w.why();
        return w.result();
    }
    w.world()->joined = true;
    return KY_OK;
}

template <typename T>
T* alloc_zeroed() { return (T*)VirtualAlloc(nullptr, sizeof(T), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); }

// A World's lock set up, and a creature map of two nodes under its head (the root, id 1, and its left child, id 2),
// each with the creature it maps to (the key at the node's +0x10, the value after it). Creature 1 is the local player.
struct FakeWorld {
    struct Node {
        std_tree_node n;
        uint64_t key;
        cube_Creature* value;
    };
    Node nodes[3] = {};
    cube_Creature* creatures[2] = {};
    void init(cube_World* w) {
        InitializeCriticalSection((CRITICAL_SECTION*)&w->lock);
        std_tree_node *head = &nodes[0].n, *root = &nodes[1].n, *left = &nodes[2].n;
        head->isnil = 1;
        head->parent = root; head->left = left; head->right = root;
        root->parent = head; root->left = left; root->right = head;
        left->parent = root; left->left = head; left->right = head;
        for (int i = 0; i < 2; ++i) {
            creatures[i] = alloc_zeroed<cube_Creature>();
            creatures[i]->id = i + 1;
            nodes[i + 1].key = i + 1;
            nodes[i + 1].value = creatures[i];
        }
        w->creatures.head = head;
        w->creatures.size = 2;
        w->local_player = creatures[0];
    }
    ~FakeWorld() {
        for (auto* c : creatures)
            if (c) VirtualFree(c, 0, MEM_RELEASE);
    }
};

// Cube.exe (single-player) with every entry verified and the World detoured; puts the loader back afterwards.
struct ClientGame {
    HostInfo saved_host = L().host;
    KyubuHostMode saved_mode = L().mode;
    cube_GameController* gc = alloc_zeroed<cube_GameController>();
    FakeWorld fake;
    ClientGame() {
        L().host.host = KY_HOST_CLIENT;
        L().host.build_id = "test-build";
        L().mode = KY_MODE_MENU_OR_SINGLEPLAYER;
        fake.init(&gc->world);
        game_test_controller = gc;
        load_base_map("verified");
        game::boot();
    }
    ~ClientGame() {
        game::remove_world_hooks();
        game::remove_handle_hooks();
        g_dtor_ran = nullptr;
        g_inside_step = nullptr;
        game_test_controller = nullptr;
        DeleteCriticalSection((CRITICAL_SECTION*)&gc->world.lock);
        VirtualFree(gc, 0, MEM_RELEASE);
        SymbolTable::get().clear();
        L().host = saved_host;
        L().mode = saved_mode;
        game::check_entries();
    }
};

std::vector<std::string>* g_order = nullptr;

}  // namespace

TEST_CASE("game-api: main menu") {
    ClientGame g;
    std::string why;
    CHECK(test_set_joined(KY_SIDE_CLIENT, &why) == KY_E_PHASE);
    CHECK_MESSAGE(contains(why, "no world is loaded"), why);
    CHECK(test_set_joined(KY_SIDE_SERVER, &why) == KY_E_PHASE);
    CHECK_FALSE(g.gc->world.joined);   // the game's memory is unchanged

    // a world is entered: still refused until the World has stepped once (the game thread is not known)
    game::on_world_enter();
    CHECK(test_set_joined(KY_SIDE_CLIENT, &why) == KY_E_PHASE);
    CHECK_FALSE(g.gc->world.joined);
    step(&g.gc->world);
    CHECK(game::game_thread() == GetCurrentThreadId());
    CHECK(test_set_joined(KY_SIDE_CLIENT, &why) == KY_OK);
    CHECK(g.gc->world.joined);

    // single-player: both sides use the controller's World; the report counts the map's two creatures
    CHECK(game::side_world(KY_SIDE_CLIENT) == &g.gc->world);
    CHECK(game::side_world(KY_SIDE_SERVER) == &g.gc->world);
    std::string all;
    for (auto& line : game::report()) all += line + "\n";
    CHECK_MESSAGE(contains(all, "2 creature(s) (map size 2)"), all);
    CHECK_MESSAGE(contains(all, "server side: the same World"), all);
    CHECK_MESSAGE(contains(all, "World lock: free"), all);

    // a joined client has no server side
    L().mode = KY_MODE_REMOTE_CLIENT;
    CHECK(test_set_joined(KY_SIDE_SERVER, &why) == KY_E_SIDE);
    CHECK(test_set_joined(KY_SIDE_CLIENT) == KY_OK);
    L().mode = KY_MODE_MENU_OR_SINGLEPLAYER;

    // back at the menu
    g.gc->world.joined = false;
    game::on_world_exit();
    CHECK(test_set_joined(KY_SIDE_CLIENT, &why) == KY_E_PHASE);
    CHECK_FALSE(g.gc->world.joined);
}

TEST_CASE("game-api: network thread") {
    ClientGame g;
    game::on_world_enter();
    step(&g.gc->world);
    KyubuResult r = KY_OK;
    std::string why;
    std::thread net([&] { r = test_set_joined(KY_SIDE_CLIENT, &why); });
    net.join();
    CHECK(r == KY_E_UNSAFE);
    CHECK_MESSAGE(contains(why, "not on the game thread"), why);
    CHECK_FALSE(g.gc->world.joined);   // refused without touching the World
    // a call holds the World's lock, so another thread can't take it meanwhile
    {
        game::WorldAccess w(game::Prim::world, KY_SIDE_CLIENT);
        REQUIRE(w);
        bool entered = true;
        std::thread other([&] { entered = TryEnterCriticalSection((CRITICAL_SECTION*)&g.gc->world.lock) != 0; });
        other.join();
        CHECK_FALSE(entered);
    }
}

TEST_CASE("worldgen: the zone event and its phase") {
    ClientGame g;
    game::on_world_enter();
    step(&g.gc->world);
    g.gc->world.seed = 1234567;
    cube_Zone zone{};
    zone.zone_x = 32800;
    zone.zone_y = 32811;
    int calls = 0;
    KyubuResult inside = KY_OK;
    std::string why;
    KyubuWorldgenZoneData seen{};
    const KyubuSide side = game::worldgen_side();
    const KyubuId id = Events::get().subscribe_internal("worldgen.zone", side, 0, [&](KyubuEvent* ev) {
        ++calls;
        REQUIRE(ev->data_size == sizeof(KyubuWorldgenZoneData));
        seen = *(KyubuWorldgenZoneData*)ev->data;
        CHECK(game::in_worldgen());
        REQUIRE(game::worldgen_zone());
        CHECK(game::worldgen_zone()->zone == &zone);
        inside = test_set_joined(KY_SIDE_CLIENT, &why);   // any other game call, on whatever thread
    });
    game::worldgen_raise(&g.gc->world, &zone);
    Events::get().unsubscribe(nullptr, id);
    CHECK(calls == 1);
    CHECK(seen.zone_x == 32800);
    CHECK(seen.zone_y == 32811);
    CHECK(seen.seed == 1234567);
    CHECK(seen.zone == &zone);
    CHECK(seen.world == &g.gc->world);
    CHECK(inside == KY_E_PHASE);
    CHECK_MESSAGE(contains(why, "worldgen.zone"), why);
    CHECK_FALSE(g.gc->world.joined);   // refused without touching the World
    // after the event the mark is gone, and the same call passes on the game thread
    CHECK_FALSE(game::in_worldgen());
    CHECK(test_set_joined(KY_SIDE_CLIENT) == KY_OK);
    // the mark is per thread: another thread inside the event does not refuse the game thread's calls
    g.gc->world.joined = false;
    game::worldgen_scope_for_test(&g.gc->world, &zone, [&] {
        CHECK(game::in_worldgen());
        bool other = true;
        std::thread t([&] { other = game::in_worldgen(); });
        t.join();
        CHECK_FALSE(other);
    });
    // single-player Cube.exe raises it on the server side only, so a mod's handler runs once per zone
    CHECK(side == KY_SIDE_SERVER);
}

TEST_CASE("game-api: change during a step") {
    ClientGame g;
    game::on_world_enter();
    std::vector<std::string> seen;
    g_order = &seen;
    game::before_step([] { g_order->push_back(fmt("before, in a step: %d", game::in_step() ? 1 : 0)); });
    g_inside_step = [] {
        g_order->push_back(fmt("step, in a step: %d", game::in_step() ? 1 : 0));
        game::after_step([] { g_order->push_back(fmt("change, in a step: %d", game::in_step() ? 1 : 0)); });
    };
    step(&g.gc->world);
    CHECK(seen == std::vector<std::string>{"before, in a step: 0", "step, in a step: 1", "change, in a step: 0"});
    // each queued task runs once
    g_inside_step = nullptr;
    step(&g.gc->world);
    CHECK(seen.size() == 3);
    // a task still queued when the world is left is dropped with it
    game::after_step([] { g_order->push_back("stale"); });
    game::on_world_exit();
    game::on_world_enter();
    step(&g.gc->world);
    CHECK(seen.size() == 3);
    g_order = nullptr;
}

TEST_CASE("game-api: Server.exe's World is the one its main loop steps") {
    Loader& l = L();
    const HostInfo saved = l.host;
    l.host.host = KY_HOST_SERVER;
    l.host.build_id = "test-build";
    cube_World* w = alloc_zeroed<cube_World>();
    FakeWorld fake;
    fake.init(w);
    load_base_map("verified", false);   // Server.exe has no controller global
    game::boot();
    KyubuResult r = KY_OK;
    std::string why;
    CHECK(game::side_world(KY_SIDE_SERVER, &r, &why) == nullptr);
    CHECK(r == KY_E_PHASE);
    CHECK(test_set_joined(KY_SIDE_SERVER, &why) == KY_E_PHASE);

    const uint64_t seq = Log::get().sequence();
    step(w);
    CHECK(game::side_world(KY_SIDE_SERVER) == w);
    CHECK(game::side_world(KY_SIDE_CLIENT, &r, &why) == nullptr);
    CHECK(r == KY_E_SIDE);
    CHECK(test_set_joined(KY_SIDE_SERVER) == KY_OK);
    // the log shows the World it captured, and the report
    const std::string captured = fmt("the server side uses the World at 0x%08X", (unsigned)(uintptr_t)w);
    int shown = 0;
    for (auto& line : Log::get().since(seq))
        if (contains(line.text, captured.c_str()) ||
            (contains(line.text, "game: server side: World") && contains(line.text, "2 creature(s)")))
            ++shown;
    CHECK(shown == 2);

    game::remove_world_hooks();
    game::remove_handle_hooks();
    DeleteCriticalSection((CRITICAL_SECTION*)&w->lock);
    VirtualFree(w, 0, MEM_RELEASE);
    SymbolTable::get().clear();
    l.host = saved;
    game::check_entries();
}

TEST_CASE("game-events: tick on a dedicated server") {
    std::vector<KyubuFrameData> ticks;
    int inside = 0;
    const KyubuId id = Events::get().subscribe_internal("sim.tick", KY_SIDE_SERVER, 0, [&](KyubuEvent* ev) {
        ticks.push_back(*(const KyubuFrameData*)ev->data);
        if (game::in_step()) ++inside;
    });

    // Server.exe: one sim.tick per World step, after it, with the step's milliseconds
    Loader& l = L();
    const HostInfo saved = l.host;
    const KyubuHostMode saved_mode = l.mode;
    l.host.host = KY_HOST_SERVER;
    l.host.build_id = "test-build";
    l.mode = KY_MODE_DEDICATED;
    cube_World* w = alloc_zeroed<cube_World>();
    FakeWorld fake;
    fake.init(w);
    load_base_map("verified", false);
    game::boot();
    for (int i = 0; i < 3; ++i) step(w);
    REQUIRE(ticks.size() == 3);
    CHECK(inside == 0);   // after the step returned
    for (size_t i = 0; i < ticks.size(); ++i) {
        CHECK(ticks[i].dt == 20.0);
        CHECK(ticks[i].frame == ticks[0].frame + i);   // the tick numbers increase by one each call
    }
    game::remove_world_hooks();
    game::remove_handle_hooks();
    DeleteCriticalSection((CRITICAL_SECTION*)&w->lock);
    VirtualFree(w, 0, MEM_RELEASE);
    l.host = saved;
    l.mode = saved_mode;

    // single-player Cube.exe: the World step emits nothing (GameController::update's hook does)
    {
        ClientGame g;
        step(&g.gc->world);
    }
    CHECK(ticks.size() == 3);
    Events::get().unsubscribe(nullptr, id);
}

namespace {

// The game destroying a creature, through the (detoured) cube::Creature::~Creature.
void destroy(cube_Creature* c) {
    auto volatile dtor = &game_test_creature_dtor;
    dtor(c, nullptr);
}

// A mod with a handle on each side.
struct TestMod {
    Mod mod;
    TestMod() {
        mod.id = "game-test";
        mod.state = ModState::Loaded;
        mod.manifest.sides = KY_SIDE_BOTH;
        for (int s = 1; s <= 2; ++s) { mod.ctx[s].mod = &mod; mod.ctx[s].side = (KyubuSide)s; }
    }
    KyubuModHandle on(KyubuSide side) { return mod.handle(side); }
};

// Game-API functions for the tests: each starts with GameCall, as the checklist says.
KyubuResult test_hand_out(KyubuModHandle self, cube_Creature* c, KyubuCreature* out) {
    game::GameCall g(self, game::Prim::handles, "test_hand_out");
    if (!g) return g.result();
    *out = g.handle(c);
    return KY_OK;
}

KyubuResult test_read_id(KyubuModHandle self, KyubuCreature h, uint64_t* id) {
    game::GameCall g(self, game::Prim::handles, "test_read_id");
    if (!g) return g.result();
    cube_Creature* c = g.creature(h);
    if (!c) return g.result();
    *id = c->id;
    return KY_OK;
}

// A change: only the creature's owner may make it.
KyubuResult test_set_hp(KyubuModHandle self, KyubuCreature h, float hp) {
    game::GameCall g(self, game::Prim::handles, "test_set_hp");
    if (!g) return g.result();
    cube_Creature* c = g.creature(h);
    if (!c) return g.result();
    if (!g.owns(c)) return g.result();
    c->data.hp = hp;
    return KY_OK;
}

// A function that only runs its guard, under a name of the test's choosing (a real function's row is looked up by name).
KyubuResult test_guard_only(KyubuModHandle self, const char* fn) {
    game::GameCall g(self, game::Prim::handles, fn);
    return g.result();
}

std::string report_text() {
    std::string all;
    for (auto& line : game::report()) all += line + "\n";
    return all;
}

int logged_lines(uint64_t since, const char* a, const char* b) {
    int n = 0;
    for (auto& line : Log::get().since(since))
        if (contains(line.text, a) && contains(line.text, b)) ++n;
    return n;
}

}  // namespace

TEST_CASE("game-api: destroyed creature") {
    ClientGame g;
    TestMod m;
    game::on_world_enter();
    step(&g.gc->world);
    cube_Creature* c = g.fake.creatures[1];
    KyubuCreature h1 = 0, h2 = 0, other = 0;
    uint64_t id = 0;
    REQUIRE(test_hand_out(m.on(KY_SIDE_CLIENT), c, &h1) == KY_OK);
    CHECK(h1 != 0);
    // the same creature keeps its handle while it lives, and a handle works
    REQUIRE(test_hand_out(m.on(KY_SIDE_CLIENT), c, &h2) == KY_OK);
    CHECK(h1 == h2);
    CHECK(test_read_id(m.on(KY_SIDE_CLIENT), h1, &id) == KY_OK);
    CHECK(id == 2);
    REQUIRE(test_hand_out(m.on(KY_SIDE_CLIENT), g.fake.creatures[0], &other) == KY_OK);
    CHECK(other != h1);

    // the game destroys the creature: its handle is gone, the other one stays valid
    destroy(c);
    CHECK(test_read_id(m.on(KY_SIDE_CLIENT), h1, &id) == KY_E_GONE);
    CHECK(test_read_id(m.on(KY_SIDE_CLIENT), other, &id) == KY_OK);
    CHECK(game::handle_stats().live[KY_SIDE_CLIENT] == 1);

    // a creature made in its place (the same memory, as the game may rebuild it) gets a new handle: the old one
    // stays gone
    REQUIRE(test_hand_out(m.on(KY_SIDE_CLIENT), c, &h2) == KY_OK);
    CHECK(h2 != h1);
    CHECK(test_read_id(m.on(KY_SIDE_CLIENT), h1, &id) == KY_E_GONE);
    CHECK(test_read_id(m.on(KY_SIDE_CLIENT), h2, &id) == KY_OK);

    // `game hold` keeps a handle, and the report says whether it is live
    CHECK(contains(game::hold_creature(1), "holding creature 1"));
    CHECK(contains(game::hold_creature(77), "no creature with id 77"));
    CHECK(contains(game::hold_creature(0, true), "holding 2 creature(s)"));
    CHECK_MESSAGE(contains(report_text(), "handle 0x"), report_text());
    CHECK_MESSAGE(contains(report_text(), "is live"), report_text());
    destroy(g.fake.creatures[0]);
    const std::string after = report_text();
    CHECK_MESSAGE(contains(after, "not live (the creature no longer exists)"), after);

    // leaving the world invalidates every handle
    game::on_world_exit();
    CHECK(game::handle_stats().live[KY_SIDE_CLIENT] == 0);
    CHECK(test_read_id(m.on(KY_SIDE_CLIENT), other, &id) == KY_E_PHASE);
    game::on_world_enter();
    CHECK(test_read_id(m.on(KY_SIDE_CLIENT), other, &id) == KY_E_GONE);
    CHECK(test_read_id(m.on(KY_SIDE_CLIENT), h2, &id) == KY_E_GONE);
}

TEST_CASE("game-api: handle from the other side") {
    ClientGame g;
    TestMod m;
    game::on_world_enter();
    step(&g.gc->world);
    KyubuCreature client_h = 0, server_h = 0;
    uint64_t id = 0;
    REQUIRE(test_hand_out(m.on(KY_SIDE_CLIENT), g.fake.creatures[1], &client_h) == KY_OK);
    REQUIRE(test_hand_out(m.on(KY_SIDE_SERVER), g.fake.creatures[1], &server_h) == KY_OK);
    CHECK(client_h != server_h);   // one handle per side
    const uint64_t seq = Log::get().sequence();
    CHECK(test_read_id(m.on(KY_SIDE_SERVER), client_h, &id) == KY_E_SIDE);
    CHECK(test_read_id(m.on(KY_SIDE_SERVER), client_h, &id) == KY_E_SIDE);
    CHECK(test_read_id(m.on(KY_SIDE_CLIENT), server_h, &id) == KY_E_SIDE);
    CHECK(test_read_id(m.on(KY_SIDE_CLIENT), client_h, &id) == KY_OK);
    CHECK(test_read_id(m.on(KY_SIDE_SERVER), server_h, &id) == KY_OK);
    CHECK(test_read_id(m.on(KY_SIDE_CLIENT), 0, &id) == KY_E_INVALID_ARG);
    // the refusal is logged once per mod, function and reason
    CHECK(logged_lines(seq, "test_read_id refused", "issued on the client side") == 1);
    // a destroyed creature's handles are gone on both sides
    destroy(g.fake.creatures[1]);
    CHECK(test_read_id(m.on(KY_SIDE_CLIENT), client_h, &id) == KY_E_GONE);
    CHECK(test_read_id(m.on(KY_SIDE_SERVER), server_h, &id) == KY_E_GONE);
}

TEST_CASE("game-api: changing the player from the server side") {
    ClientGame g;
    TestMod m;
    game::on_world_enter();
    step(&g.gc->world);
    cube_Creature* player = g.fake.creatures[0];   // the local player
    cube_Creature* monster = g.fake.creatures[1];
    KyubuCreature ph_client = 0, ph_server = 0, mh_client = 0, mh_server = 0;
    REQUIRE(test_hand_out(m.on(KY_SIDE_CLIENT), player, &ph_client) == KY_OK);
    REQUIRE(test_hand_out(m.on(KY_SIDE_SERVER), player, &ph_server) == KY_OK);
    REQUIRE(test_hand_out(m.on(KY_SIDE_CLIENT), monster, &mh_client) == KY_OK);
    REQUIRE(test_hand_out(m.on(KY_SIDE_SERVER), monster, &mh_server) == KY_OK);

    // single-player: the client side owns the player, the server side every other creature
    CHECK(game::owner_of(&g.gc->world, player) == KY_SIDE_CLIENT);
    CHECK(game::owner_of(&g.gc->world, monster) == KY_SIDE_SERVER);
    const uint64_t seq = Log::get().sequence();
    CHECK(test_set_hp(m.on(KY_SIDE_SERVER), ph_server, 5.0f) == KY_E_SIDE);
    CHECK(player->data.hp == 0.0f);   // the game's memory is unchanged
    CHECK(logged_lines(seq, "test_set_hp refused", "the client side owns this creature") == 1);
    CHECK(test_set_hp(m.on(KY_SIDE_CLIENT), ph_client, 5.0f) == KY_OK);
    CHECK(player->data.hp == 5.0f);
    CHECK(test_set_hp(m.on(KY_SIDE_CLIENT), mh_client, 7.0f) == KY_E_SIDE);
    CHECK(monster->data.hp == 0.0f);
    CHECK(test_set_hp(m.on(KY_SIDE_SERVER), mh_server, 7.0f) == KY_OK);
    CHECK(monster->data.hp == 7.0f);

    // a faulted mod is refused, and so is a call from another thread or with a bad mod handle
    m.mod.state = ModState::Faulted;
    CHECK(test_set_hp(m.on(KY_SIDE_CLIENT), ph_client, 9.0f) == KY_E_FAULTED);
    m.mod.state = ModState::Loaded;
    KyubuResult r = KY_OK;
    std::thread net([&] { r = test_set_hp(m.on(KY_SIDE_CLIENT), ph_client, 9.0f); });
    net.join();
    CHECK(r == KY_E_UNSAFE);
    CHECK(player->data.hp == 5.0f);
    CHECK(test_set_hp(nullptr, ph_client, 9.0f) == KY_E_INVALID_ARG);
}

TEST_CASE("game-api: Server.exe owns every creature") {
    Loader& l = L();
    const HostInfo saved = l.host;
    l.host.host = KY_HOST_SERVER;
    l.host.build_id = "test-build";
    cube_World* w = alloc_zeroed<cube_World>();
    FakeWorld fake;
    fake.init(w);
    load_base_map("verified", false);
    game::boot();
    TestMod m;
    step(w);
    KyubuCreature h = 0;
    REQUIRE(test_hand_out(m.on(KY_SIDE_SERVER), fake.creatures[0], &h) == KY_OK);
    CHECK(test_set_hp(m.on(KY_SIDE_SERVER), h, 3.0f) == KY_OK);   // no player is told apart from a monster yet
    CHECK(fake.creatures[0]->data.hp == 3.0f);
    CHECK(test_hand_out(m.on(KY_SIDE_CLIENT), fake.creatures[0], &h) == KY_E_SIDE);   // Server.exe has no client side

    game::remove_world_hooks();
    game::remove_handle_hooks();
    DeleteCriticalSection((CRITICAL_SECTION*)&w->lock);
    VirtualFree(w, 0, MEM_RELEASE);
    SymbolTable::get().clear();
    l.host = saved;
    game::check_entries();
}

TEST_CASE("game-api: a one-side function refuses the other side") {
    ClientGame g;
    TestMod m;
    game::on_world_enter();
    step(&g.gc->world);
    // single-player: "ui_begin" is client-only in kSideRules, "game_available" is for both sides
    const uint64_t seq = Log::get().sequence();
    CHECK(test_guard_only(m.on(KY_SIDE_SERVER), "ui_begin") == KY_E_SIDE);
    CHECK(test_guard_only(m.on(KY_SIDE_SERVER), "ui_begin") == KY_E_SIDE);
    CHECK(logged_lines(seq, "ui_begin refused", "client-only and was called from the server side") == 1);
    CHECK(test_guard_only(m.on(KY_SIDE_CLIENT), "ui_begin") == KY_OK);
    CHECK(test_guard_only(m.on(KY_SIDE_CLIENT), "game_available") == KY_OK);
    CHECK(test_guard_only(m.on(KY_SIDE_SERVER), "game_available") == KY_OK);
    CHECK(logged_lines(seq, "refused", "-only") == 1);
    // a name with no row passes this check (the other tests rely on it)
    CHECK(test_guard_only(m.on(KY_SIDE_SERVER), "test_no_row") == KY_OK);
}

namespace {

KyubuCreatureInfo read_info(KyubuModHandle self, KyubuCreature h, KyubuResult* r) {
    KyubuCreatureInfo info = {};
    info.size = (uint32_t)offsetof(KyubuCreatureInfo, max_hp);   // a 1.5 caller: the appended members call the game's maxHp
    *r = api_table()->creature_get(self, h, &info);
    return info;
}

// The player's state for the tests: far from the origin (z above 2^32 units), facing west, and an id below zero, like
// a creature made at run time.
void set_player_state(cube_Creature* p) {
    p->id = (uint64_t)-5;
    p->data.pos.x = 65536LL * 100 + 5;
    p->data.pos.y = -3 * 65536LL;
    p->data.pos.z = (1LL << 39) + 7;
    p->data.body_yaw = 90.0f;
    p->data.hp = 123.5f;
    p->data.level = 7;
    p->data.entity_type = 2;
    p->data.hostile_type = 0;
}

}  // namespace

TEST_CASE("game-api: the player and its state") {
    // replay)
    ClientGame g;
    TestMod m;
    game::on_world_exit();   // the start menu, whatever an earlier test left
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT), server = m.on(KY_SIDE_SERVER);
    KyubuCreature h = 77;
    const uint64_t seq = Log::get().sequence();
    CHECK(api->creature_player(client, &h) == KY_E_PHASE);
    CHECK(h == 0);
    CHECK(game::last_refusal() == "no world is loaded");
    CHECK(logged_lines(seq, "creature_player refused", "no world is loaded") == 1);
    game::on_world_enter();
    CHECK(api->creature_player(client, &h) == KY_E_PHASE);   // the World has not stepped yet
    step(&g.gc->world);

    // the player: the same handle each time, on the client side only
    REQUIRE(api->creature_player(client, &h) == KY_OK);
    CHECK(h != 0);
    KyubuCreature again = 0;
    REQUIRE(api->creature_player(client, &again) == KY_OK);
    CHECK(again == h);
    CHECK(api->creature_player(server, &again) == KY_E_SIDE);
    CHECK(again == 0);
    CHECK(game::last_refusal() == "creature_player is client-only and was called from the server side");
    CHECK(api->creature_player(client, nullptr) == KY_E_INVALID_ARG);

    // its state, from the verified fields
    cube_Creature* p = g.fake.creatures[0];
    set_player_state(p);
    KyubuResult r = KY_OK;
    KyubuCreatureInfo info = read_info(client, h, &r);
    REQUIRE(r == KY_OK);
    CHECK(info.size == offsetof(KyubuCreatureInfo, max_hp));   // read_info asks for the 1.5 members
    CHECK(info.entity_type == 2);
    CHECK(info.id == -5);
    CHECK(info.pos[0] == 65536LL * 100 + 5);
    CHECK(info.pos[1] == -3 * 65536LL);
    CHECK(info.pos[2] == (1LL << 39) + 7);
    CHECK(info.body_yaw == 90.0f);
    CHECK(info.hp == 123.5f);
    CHECK(info.level == 7);
    CHECK(info.hostile_type == 0);
    CHECK((info.reserved[0] | info.reserved[1] | info.reserved[2]) == 0);
    // the player walks: the next read follows
    p->data.pos.x += 65536;
    CHECK(read_info(client, h, &r).pos[0] == 65536LL * 101 + 5);

    // an older, smaller struct gets only what fits; a size that holds nothing is refused
    KyubuCreatureInfo small;
    memset(&small, 0xAB, sizeof small);
    small.size = offsetof(KyubuCreatureInfo, pos);
    REQUIRE(api->creature_get(client, h, &small) == KY_OK);
    CHECK(small.size == offsetof(KyubuCreatureInfo, pos));
    CHECK(small.entity_type == 2);
    CHECK(small.id == -5);
    CHECK(small.pos[0] == (int64_t)0xABABABABABABABABull);   // untouched
    small.size = 4;
    CHECK(api->creature_get(client, h, &small) == KY_E_INVALID_ARG);
    CHECK_MESSAGE(game::last_refusal() == "out->size is 4, below 8", game::last_refusal());
    CHECK(api->creature_get(client, h, nullptr) == KY_E_INVALID_ARG);
    CHECK(api->creature_get(client, 0, &info) == KY_E_INVALID_ARG);

    // reading works on both sides, each with its own handle
    CHECK(api->creature_get(server, h, &info) == KY_E_SIDE);
    KyubuCreature sh = 0;
    REQUIRE(test_hand_out(server, p, &sh) == KY_OK);
    CHECK(read_info(server, sh, &r).id == -5);
    CHECK(r == KY_OK);

    // the game destroys the player: both handles report it gone
    destroy(p);
    read_info(client, h, &r);
    CHECK(r == KY_E_GONE);
    read_info(server, sh, &r);
    CHECK(r == KY_E_GONE);

    // a World without its local player
    g.gc->world.local_player = nullptr;
    CHECK(api->creature_player(client, &h) == KY_E_PHASE);
    g.gc->world.local_player = p;
    game::on_world_exit();
}

TEST_CASE("game-api: creature_find gives either side a handle by game id") {
    ClientGame g;
    TestMod m;
    game::on_world_exit();
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT), server = m.on(KY_SIDE_SERVER);
    KyubuCreature h = 77;
    CHECK(api->creature_find(server, 1, &h) == KY_E_PHASE);   // no world yet
    CHECK(h == 0);
    game::on_world_enter();
    step(&g.gc->world);

    // creature 1 is the player: the server side gets its own handle for it, the client side the one creature_player gave
    KyubuCreature player = 0, found = 0;
    REQUIRE(api->creature_player(client, &player) == KY_OK);
    REQUIRE(api->creature_find(server, 1, &found) == KY_OK);
    CHECK(found != 0);
    CHECK(found != player);   // handles are per side
    KyubuResult r = KY_OK;
    CHECK(read_info(server, found, &r).id == 1);
    CHECK(r == KY_OK);
    KyubuCreature again = 0;
    REQUIRE(api->creature_find(server, 1, &again) == KY_OK);
    CHECK(again == found);   // the same creature keeps its handle
    KyubuCreature on_client = 0;
    REQUIRE(api->creature_find(client, 1, &on_client) == KY_OK);
    CHECK(on_client == player);
    REQUIRE(api->creature_find(server, 2, &found) == KY_OK);
    CHECK(read_info(server, found, &r).id == 2);

    // an id the World does not have, and a null out
    CHECK(api->creature_find(server, 99, &found) == KY_E_NOT_FOUND);
    CHECK(found == 0);
    CHECK_MESSAGE(game::last_refusal() == "no creature with id 99 in this side's World", game::last_refusal());
    CHECK(api->creature_find(server, 1, nullptr) == KY_E_INVALID_ARG);

    // the game destroys the creature: the handle is gone, and the id is not found any more
    REQUIRE(api->creature_find(server, 2, &found) == KY_OK);
    cube_Creature* second = g.fake.creatures[1];
    destroy(second);
    read_info(server, found, &r);
    CHECK(r == KY_E_GONE);
    game::on_world_exit();
}

TEST_CASE("game-api: creature functions need handles") {
    ClientGame g;
    TestMod m;
    game::on_world_enter();
    step(&g.gc->world);
    load_base_map("verified", true, "candidate");   // the destructor detour is not verified: handles are unavailable
    game::check_entries();
    REQUIRE(game::available(game::Prim::entity_state));
    REQUIRE_FALSE(game::available(game::Prim::handles));
    KyubuCreature h = 1;
    CHECK(api_table()->creature_player(m.on(KY_SIDE_CLIENT), &h) == KY_E_UNAVAILABLE);
    CHECK(h == 0);
    CHECK_MESSAGE(contains(game::last_refusal(), "handles is unavailable: cube::Creature::~Creature"), game::last_refusal());
    game::on_world_exit();
}

namespace {

// A spawn request for the tests: a level-5 hostile green slime (type 37), facing south.
KyubuSpawn slime() {
    KyubuSpawn s = {};
    s.size = sizeof s;
    s.entity_type = 37;
    s.hostile_type = 1;
    s.level = 5;
    s.pos[0] = 65536LL * 100 + 5;
    s.pos[1] = 65536LL * 102;
    s.pos[2] = (1LL << 39) + 7;
    s.body_yaw = 180.0f;
    return s;
}

// Records the spawn recipe's calls for one test, and frees what the stand-in allocator gave out. Declare it after
// ClientGame, so it goes first (the handle tables go with ClientGame and never read a creature).
struct RecipeLog {
    std::vector<std::string> calls;
    RecipeLog() {
        g_recipe = &calls;
        g_slot_count = 0;
        g_slot_map = nullptr;
        memset(g_slots, 0, sizeof g_slots);
    }
    ~RecipeLog() {
        g_recipe = nullptr;
        for (void* p : g_allocated) VirtualFree(p, 0, MEM_RELEASE);
        g_allocated.clear();
        memset(g_slots, 0, sizeof g_slots);
        g_slot_count = 0;
    }
};

// Makes creature_kinds available for one test, with one registered kind: "t:snake", type 200.
struct SnakeKind {
    SnakeKind() {
        game::force_primitive_for_test(game::Prim::creature_kinds, 1);
        game::CreatureKind k;
        k.id = "t:snake";
        k.mod = "t";
        k.name = "Great Serpent";
        k.number = 200;
        k.size[0] = 2, k.size[1] = 3, k.size[2] = 4;
        game::creature_kind_add_for_test(k);
    }
    ~SnakeKind() {
        game::creature_kinds_clear();
        game::force_primitive_for_test(game::Prim::creature_kinds, -1);
    }
};

std::vector<std::string> recipe_calls(int64_t id, uint32_t type = 37, int level = 5) {
    return {"new 0x1E60", fmt("construct %lld", (long long)id), fmt("max hp: type %u, level %d", type, level),
            fmt("look %u", type)};
}

}  // namespace

TEST_CASE("game-api: spawning a creature") {
    // (creature_spawn accepts each value game_enum lists), and the recipe behind game-api/Spawn in single-player (its
    // in-game check is probe creature-spawn)
    ClientGame g;
    TestMod m;
    RecipeLog rec;
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT), server = m.on(KY_SIDE_SERVER);
    game::on_world_enter();
    step(&g.gc->world);
    REQUIRE(game::available(game::Prim::spawn));
    const KyubuSpawn s = slime();
    KyubuCreature h = 77;

    // the client side is refused, and nothing is built
    const uint64_t seq = Log::get().sequence();
    CHECK(api->creature_spawn(client, &s, &h) == KY_E_SIDE);
    CHECK(h == 0);
    CHECK(game::last_refusal() == "creature_spawn is server-only and was called from the client side");
    CHECK(logged_lines(seq, "creature_spawn refused", "server-only") == 1);

    // a value out of range is refused naming its field, before anything is built
    struct Bad {
        void (*change)(KyubuSpawn&);
        const char* why;
    };
    const Bad bad[] = {
        {[](KyubuSpawn& b) { b.entity_type = 9999; }, "entity_type is 9999, not a value of cube::EntityType (game_enum lists them)"},
        {[](KyubuSpawn& b) { b.hostile_type = 0; }, "hostile_type is 0 (a player); a spawn takes another cube::HostileType value"},
        {[](KyubuSpawn& b) { b.hostile_type = 4; }, "hostile_type is 4, not a value of cube::HostileType"},
        {[](KyubuSpawn& b) { b.level = 0; }, "level is 0, must be 1 or more"},
        {[](KyubuSpawn& b) { b.behavior = 6; }, "behavior is 6; this loader knows KY_SPAWN_STILL (0) to KY_SPAWN_DEFAULT (5)"},
        {[](KyubuSpawn& b) { b.reserved = 1; }, "reserved is 1, must be 0"},
        {[](KyubuSpawn& b) { b.size = 44; }, "size is 44, below 64 (the KyubuSpawn of 1.1)"},
        {[](KyubuSpawn& b) { b.body_yaw = NAN; }, "body_yaw is not a finite number"},
        {[](KyubuSpawn& b) { b.quest = 2; }, "quest is 2; this loader knows KY_SPAWN_QUEST_NONE (0) and KY_SPAWN_QUEST_DUNGEON (1)"},
        {[](KyubuSpawn& b) { b.quest = 1, b.quest_zone[0] = -1; }, "quest_zone is -1 0, outside the world's zones (0 to 65535)"},
        {[](KyubuSpawn& b) { b.quest = 1, b.quest_zone[1] = 65536; }, "quest_zone is 0 65536, outside the world's zones (0 to 65535)"},
    };
    for (const Bad& b : bad) {
        KyubuSpawn x = s;
        b.change(x);
        h = 77;
        CHECK(api->creature_spawn(server, &x, &h) == KY_E_INVALID_ARG);
        CHECK(h == 0);
        CHECK_MESSAGE(game::last_refusal() == b.why, game::last_refusal());
    }
    CHECK(api->creature_spawn(server, nullptr, &h) == KY_E_INVALID_ARG);
    CHECK(api->creature_spawn(server, &s, nullptr) == KY_E_INVALID_ARG);
    CHECK(logged_lines(seq, "creature_spawn refused", "entity_type is 9999") == 1);
    CHECK(rec.calls.empty());
    CHECK(g_allocated.empty());

    // a green slime: the game's recipe in its order, inserted at once (not in a step) into the World's map
    REQUIRE(api->creature_spawn(server, &s, &h) == KY_OK);
    CHECK(h != 0);
    std::vector<std::string> expect = recipe_calls(-1);   // the lowest id in the map is 1: not above 0, minus 1
    expect.push_back("insert -1, in a step: 0");
    CHECK(rec.calls == expect);
    CHECK(g_slot_map == &g.gc->world.creatures);
    cube_Creature* c = g_slots[0];
    REQUIRE(c == g_allocated.back());
    CHECK(c->id == (uint64_t)-1);
    CHECK(*(const uint8_t*)&c->data.appearance == 0xA5);
    // creature_get reads it through the handle, which is the server side's
    KyubuResult r = KY_OK;
    KyubuCreatureInfo info = read_info(server, h, &r);
    REQUIRE(r == KY_OK);
    CHECK(info.id == -1);
    CHECK(info.entity_type == 37);
    CHECK(info.hostile_type == 1);
    CHECK(info.level == 5);
    CHECK(info.hp == 105.0f);   // the max hp the game function returned
    CHECK(info.pos[0] == 65536LL * 100 + 5);
    CHECK(info.pos[1] == 65536LL * 102);
    CHECK(info.pos[2] == (1LL << 39) + 7);
    CHECK(info.body_yaw == 180.0f);
    CHECK(api->creature_get(client, h, &info) == KY_E_SIDE);
    // with run-time creatures in the map (the lowest id at the head's left), the next id is one less
    g.fake.nodes[2].key = (uint64_t)-4;
    REQUIRE(api->creature_spawn(server, &s, &h) == KY_OK);
    CHECK(g_slots[1]->id == (uint64_t)-5);
    CHECK(rec.calls[6] == "construct -5");

    // every entity type game_enum lists is accepted
    int types = 0;
    for (uint32_t i = 0;; ++i) {
        int64_t value = 0;
        char name[64] = {};
        if (api->game_enum("cube::EntityType", i, &value, name, sizeof name) != KY_OK) break;
        KyubuSpawn x = s;
        x.entity_type = (uint32_t)value;
        CHECK_MESSAGE(api->creature_spawn(server, &x, &h) == KY_OK, name);
        ++types;
    }
    CHECK(types == (int)compiled_enum("cube::EntityType")->value_count);
    CHECK(g_slot_count == types + 2);

    // A dungeon quest's target, made as the game makes a dungeon's guard: its home zone with a spawn index no
    // zone has, and the target byte. No quest: the game's (-1, -1, 0) stays, as the constructor wrote it
    CHECK(c->data.start_chunk.z != 0x7FFFFFFF);
    CHECK(c->dungeon_mission_target == 0);
    KyubuSpawn q = s;
    q.quest = KY_SPAWN_QUEST_DUNGEON;
    q.quest_zone[0] = 32796;
    q.quest_zone[1] = 32795;
    game::force_primitive_for_test(game::Prim::spawn_quest, 0);
    CHECK(api->creature_spawn(server, &q, &h) == KY_E_UNAVAILABLE);   // refused whole, nothing built
    CHECK(h == 0);
    CHECK(g_slot_count == types + 2);
    game::force_primitive_for_test(game::Prim::spawn_quest, 1);
    REQUIRE(api->creature_spawn(server, &q, &h) == KY_OK);
    cube_Creature* t = g_slots[g_slot_count - 1];
    CHECK(t->data.start_chunk.x == 32796);
    CHECK(t->data.start_chunk.y == 32795);
    CHECK(t->data.start_chunk.z == 0x7FFFFFFF);
    CHECK(t->dungeon_mission_target == 1);
    // a 1.1 caller's 64-byte struct: the quest fields past its size are not read
    q.size = 64;
    REQUIRE(api->creature_spawn(server, &q, &h) == KY_OK);
    CHECK(g_slots[g_slot_count - 1]->dungeon_mission_target == 0);
    game::force_primitive_for_test(game::Prim::spawn_quest, -1);
    game::on_world_exit();
}

TEST_CASE("game-api: spawning a monster") {
    // its entries are candidate), and the recipe behind entity-spawner/A hostile slime attacks (step 8: the
    // constructors and the appends in the game's order, the sequence stored in the creature; the in-game check is
    // probe spawn-monster)
    ClientGame g;
    TestMod m;
    RecipeLog rec;
    const KyubuApi* api = api_table();
    const KyubuModHandle server = m.on(KY_SIDE_SERVER);
    game::on_world_enter();
    step(&g.gc->world);
    REQUIRE(game::available(game::Prim::behavior));
    KyubuSpawn s = slime();
    KyubuCreature h = 0;

    // still: no behaviour, and the primitive is not asked for
    REQUIRE(api->creature_spawn(server, &s, &h) == KY_OK);
    CHECK(g_slots[0]->behavior == nullptr);
    CHECK(rec.calls == [] { auto v = recipe_calls(-1); v.push_back("insert -1, in a step: 0"); return v; }());

    // monster: the game's order (0x60EBAD): the sequence, then each child constructed and appended to the sequence's
    // list (at +4), the sequence stored in the creature, and the insert last. Blocks: 0 the first creature, 1 the
    // second, 2 the sequence, 3 the combat behaviour, 4 look at player, 5 random walk.
    rec.calls.clear();
    s.behavior = KY_SPAWN_MONSTER;
    REQUIRE(api->creature_spawn(server, &s, &h) == KY_OK);
    std::vector<std::string> expect = recipe_calls(-1);   // the stand-in map does not grow: the same id again
    for (const char* line : {"new 0xC", "sequence 2", "new 0x14", "combat 3, value 20.0", "append 3 to the list of 2", "new 0x4",
                             "look at player 4", "append 4 to the list of 2", "new 0x8", "random walk 5",
                             "append 5 to the list of 2", "insert -1, in a step: 0"})
        expect.push_back(line);
    CHECK(rec.calls == expect);
    REQUIRE(g_slots[1] != nullptr);
    CHECK(g_slots[1]->behavior == (cube_Behavior*)g_allocated[2]);
    CHECK(g_slots[1]->id == (uint64_t)-1);

    // an entry of the behaviour recipe is candidate: KY_SPAWN_MONSTER is refused before anything is built, and a still
    // spawn works as before
    load_base_map("verified", true, "verified", "verified", "candidate");
    game::check_entries();
    REQUIRE_FALSE(game::available(game::Prim::behavior));
    REQUIRE(game::available(game::Prim::spawn));
    rec.calls.clear();
    const size_t blocks = g_allocated.size();
    h = 77;
    CHECK(api->creature_spawn(server, &s, &h) == KY_E_UNAVAILABLE);
    CHECK(h == 0);
    CHECK_MESSAGE(contains(game::last_refusal(), "behavior is unavailable: "), game::last_refusal());
    CHECK(rec.calls.empty());
    CHECK(g_allocated.size() == blocks);
    s.behavior = KY_SPAWN_STILL;
    CHECK(api->creature_spawn(server, &s, &h) == KY_OK);
    game::on_world_exit();
}

TEST_CASE("game-api: spawning every kind of behaviour") {
    // through the mapped constructors in the game's order (a fake World), a companion without an owner fails with
    // "owner required", a guard without a path with "path required", an unknown kind fails, and a kind whose
    // constructors are candidate reports its primitive unavailable and builds nothing
    ClientGame g;
    TestMod m;
    RecipeLog rec;
    const KyubuApi* api = api_table();
    const KyubuModHandle server = m.on(KY_SIDE_SERVER);
    game::on_world_enter();
    step(&g.gc->world);
    REQUIRE(game::available(game::Prim::behavior));
    REQUIRE(game::available(game::Prim::behavior_companion));
    REQUIRE(game::available(game::Prim::behavior_path));
    KyubuSpawn s = slime();
    KyubuCreature owner = 0, h = 0;
    REQUIRE(api->creature_spawn(server, &s, &owner) == KY_OK);   // block 0, id -1: the companion's owner
    g.fake.nodes[2].key = (uint64_t)-4;                          // the next creature gets id -5
    rec.calls.clear();

    // Expected calls of a spawn whose creature is block `b`: the recipe (id -5), the sequence (b + 1), the children.
    auto expect = [&](std::initializer_list<std::string> steps) {
        std::vector<std::string> v = recipe_calls(-5);
        for (auto& st : steps) v.push_back(st);
        v.push_back("insert -5, in a step: 0");
        return v;
    };
    auto spawn_kind = [&](uint8_t kind, uint8_t hostile) {
        s = slime();
        s.behavior = kind;
        s.hostile_type = hostile;
        s.owner = owner;
        rec.calls.clear();
        h = 0;
        return api->creature_spawn(server, &s, &h);
    };

    // friendly: combat, look at player, random walk (it wanders and fights what is hostile to it when that comes close)
    size_t b = g_allocated.size();
    REQUIRE(spawn_kind(KY_SPAWN_FRIENDLY, 2) == KY_OK);
    CHECK(rec.calls == expect({"new 0xC", fmt("sequence %zu", b + 1), "new 0x14", fmt("combat %zu, value 20.0", b + 2),
                               fmt("append %zu to the list of %zu", b + 2, b + 1), "new 0x4", fmt("look at player %zu", b + 3),
                               fmt("append %zu to the list of %zu", b + 3, b + 1), "new 0x8", fmt("random walk %zu", b + 4),
                               fmt("append %zu to the list of %zu", b + 4, b + 1)}));
    CHECK(g_slots[g_slot_count - 1]->behavior == (cube_Behavior*)g_allocated[b + 1]);
    CHECK(g_slots[g_slot_count - 1]->data.parent_owner == 0);   // only a companion has an owner

    // companion: combat, then the companion behaviour with the owner's game id (-1) at +8 and +4 zeroed; the creature
    // keeps the owner's id too (parent_owner, +0x198), as the game's pet and summon paths store it
    b = g_allocated.size();
    REQUIRE(spawn_kind(KY_SPAWN_COMPANION, 3) == KY_OK);
    CHECK(rec.calls == expect({"new 0xC", fmt("sequence %zu", b + 1), "new 0x14", fmt("combat %zu, value 20.0", b + 2),
                               fmt("append %zu to the list of %zu", b + 2, b + 1), "new 0x10",
                               fmt("companion %zu, +4 00000000", b + 3), fmt("append %zu to the list of %zu", b + 3, b + 1)}));
    CHECK(*(const int64_t*)((const uint8_t*)g_allocated[b + 3] + 8) == -1);
    CHECK(g_slots[g_slot_count - 1]->behavior == (cube_Behavior*)g_allocated[b + 1]);
    CHECK((int64_t)g_slots[g_slot_count - 1]->data.parent_owner == -1);

    // a pet (hostile type 5, the game's own pet type) is a hostile type a spawn takes, with the same behaviour
    REQUIRE(spawn_kind(KY_SPAWN_COMPANION, 5) == KY_OK);
    CHECK(g_slots[g_slot_count - 1]->data.hostile_type == 5);
    CHECK((int64_t)g_slots[g_slot_count - 1]->data.parent_owner == -1);

    // guard: combat, then the walk path, whose waypoints are appended to the vector at +4 in order; +0x14 zeroed
    static const int64_t path[2][3] = {{65536, 131072, 7}, {-5, 6, 1LL << 40}};
    b = g_allocated.size();
    s = slime();
    s.behavior = KY_SPAWN_GUARD;
    s.path = path;
    s.path_count = 2;
    rec.calls.clear();
    REQUIRE(api->creature_spawn(server, &s, &h) == KY_OK);
    CHECK(rec.calls == expect({"new 0xC", fmt("sequence %zu", b + 1), "new 0x14", fmt("combat %zu, value 20.0", b + 2),
                               fmt("append %zu to the list of %zu", b + 2, b + 1), "new 0x1C",
                               fmt("walk path %zu, value 2.0, +0x14 00000000", b + 3),
                               fmt("waypoint to %zu: 65536, 131072, 7", b + 3),
                               fmt("waypoint to %zu: -5, 6, %lld", b + 3, 1LL << 40),
                               fmt("append %zu to the list of %zu", b + 3, b + 1)}));

    // default: the zone default (the monster's three children) for a hostile creature, none for a target
    b = g_allocated.size();
    REQUIRE(spawn_kind(KY_SPAWN_DEFAULT, 1) == KY_OK);
    CHECK(rec.calls == expect({"new 0xC", fmt("sequence %zu", b + 1), "new 0x14", fmt("combat %zu, value 20.0", b + 2),
                               fmt("append %zu to the list of %zu", b + 2, b + 1), "new 0x4", fmt("look at player %zu", b + 3),
                               fmt("append %zu to the list of %zu", b + 3, b + 1), "new 0x8", fmt("random walk %zu", b + 4),
                               fmt("append %zu to the list of %zu", b + 4, b + 1)}));
    REQUIRE(spawn_kind(KY_SPAWN_DEFAULT, 6) == KY_OK);
    CHECK(rec.calls == expect({}));
    CHECK(g_slots[g_slot_count - 1]->behavior == nullptr);

    // a request that misses what its kind needs is refused, naming the field, and builds nothing
    const size_t blocks_after = g_allocated.size();
    struct Bad {
        void (*change)(KyubuSpawn&);
        const char* why;
    };
    const Bad bad[] = {
        {[](KyubuSpawn& x) { x.behavior = KY_SPAWN_COMPANION; x.owner = 0; },
         "owner required: KY_SPAWN_COMPANION needs the handle of the creature it follows in owner"},
        {[](KyubuSpawn& x) { x.behavior = KY_SPAWN_GUARD; x.path = nullptr; x.path_count = 1; },
         "path required: KY_SPAWN_GUARD needs 1 to 64 waypoints in path (path_count is 1)"},
        {[](KyubuSpawn& x) { x.behavior = KY_SPAWN_GUARD; x.path = path; x.path_count = 0; },
         "path required: KY_SPAWN_GUARD needs 1 to 64 waypoints in path (path_count is 0)"},
        {[](KyubuSpawn& x) { x.behavior = KY_SPAWN_GUARD; x.path = path; x.path_count = 65; }, "path_count is 65, above 64"},
        {[](KyubuSpawn& x) { x.behavior = 6; }, "behavior is 6; this loader knows KY_SPAWN_STILL (0) to KY_SPAWN_DEFAULT (5)"},
    };
    for (const Bad& x : bad) {
        s = slime();
        x.change(s);
        rec.calls.clear();
        h = 77;
        CHECK(api->creature_spawn(server, &s, &h) == KY_E_INVALID_ARG);
        CHECK(h == 0);
        CHECK_MESSAGE(game::last_refusal() == x.why, game::last_refusal());
        CHECK(rec.calls.empty());
    }
    // an owner that is no creature of this side's world: refused before anything is built
    s = slime();
    s.behavior = KY_SPAWN_COMPANION;
    s.owner = 0x7777777;
    rec.calls.clear();
    h = 77;
    CHECK(api->creature_spawn(server, &s, &h) != KY_OK);
    CHECK(h == 0);
    CHECK(rec.calls.empty());
    CHECK(g_allocated.size() == blocks_after);
    // a kind ignores the fields it does not use: a friendly creature with an owner and a path is built as usual
    s = slime();
    s.behavior = KY_SPAWN_FRIENDLY;
    s.owner = 0x7777777;
    s.path = path;
    s.path_count = 2;
    CHECK(api->creature_spawn(server, &s, &h) == KY_OK);

    // the companion and walk-path constructors are candidate: those two kinds report their primitive unavailable and
    // build nothing, while the others (and a target's default) are unaffected
    load_base_map("verified", true, "verified", "verified", "verified", "candidate");
    game::check_entries();
    REQUIRE(game::available(game::Prim::behavior));
    REQUIRE_FALSE(game::available(game::Prim::behavior_companion));
    REQUIRE_FALSE(game::available(game::Prim::behavior_path));
    const size_t before = g_allocated.size();
    CHECK(spawn_kind(KY_SPAWN_COMPANION, 3) == KY_E_UNAVAILABLE);
    CHECK(h == 0);
    CHECK_MESSAGE(contains(game::last_refusal(), "behavior_companion is unavailable: "), game::last_refusal());
    s = slime();
    s.behavior = KY_SPAWN_GUARD;
    s.path = path;
    s.path_count = 2;
    CHECK(api->creature_spawn(server, &s, &h) == KY_E_UNAVAILABLE);
    CHECK_MESSAGE(contains(game::last_refusal(), "behavior_path is unavailable: "), game::last_refusal());
    CHECK(g_allocated.size() == before);
    CHECK(spawn_kind(KY_SPAWN_FRIENDLY, 2) == KY_OK);
    CHECK(spawn_kind(KY_SPAWN_DEFAULT, 6) == KY_OK);

    // the base constructors are candidate: every behaviour but a target's default (none) is unavailable
    load_base_map("verified", true, "verified", "verified", "candidate");
    game::check_entries();
    REQUIRE_FALSE(game::available(game::Prim::behavior));
    const size_t before2 = g_allocated.size();
    CHECK(spawn_kind(KY_SPAWN_DEFAULT, 1) == KY_E_UNAVAILABLE);
    CHECK_MESSAGE(contains(game::last_refusal(), "behavior is unavailable: "), game::last_refusal());
    CHECK(g_allocated.size() == before2);
    CHECK(spawn_kind(KY_SPAWN_DEFAULT, 6) == KY_OK);
    game::on_world_exit();
}

namespace {
KyubuModHandle g_spawner = nullptr;
KyubuCreature g_spawned[2];
KyubuResult g_spawn_result[2];
int64_t g_read_in_step = 0;
int g_inserts_in_step = -1;
}  // namespace

TEST_CASE("game-api: spawn during a World step") {
    ClientGame g;
    TestMod m;
    RecipeLog rec;
    const KyubuApi* api = api_table();
    g_spawner = m.on(KY_SIDE_SERVER);
    game::on_world_enter();
    step(&g.gc->world);

    // two spawns inside the step: each returns a handle at once that creature_get reads; the inserts wait
    g_inside_step = [] {
        const KyubuSpawn s = slime();
        for (int i = 0; i < 2; ++i) g_spawn_result[i] = api_table()->creature_spawn(g_spawner, &s, &g_spawned[i]);
        KyubuResult r = KY_OK;
        g_read_in_step = read_info(g_spawner, g_spawned[1], &r).id;
        g_inserts_in_step = g_slot_count;
    };
    step(&g.gc->world);
    g_inside_step = nullptr;
    CHECK(g_spawn_result[0] == KY_OK);
    CHECK(g_spawn_result[1] == KY_OK);
    CHECK(g_spawned[0] != 0);
    CHECK(g_spawned[1] != 0);
    CHECK(g_spawned[0] != g_spawned[1]);
    CHECK(g_read_in_step == -2);   // the first one waits for its insert, and still counts for the id rule
    CHECK(g_inserts_in_step == 0);
    // after the step returned: both in the map, in call order
    std::vector<std::string> expect = recipe_calls(-1);
    for (auto& call : recipe_calls(-2)) expect.push_back(call);
    expect.push_back("insert -1, in a step: 0");
    expect.push_back("insert -2, in a step: 0");
    CHECK(rec.calls == expect);
    REQUIRE(g_slot_count == 2);
    CHECK(g_slots[0]->id == (uint64_t)-1);
    CHECK(g_slots[1]->id == (uint64_t)-2);
    // the next step inserts nothing again; outside a step the insert is at once, and the ids waiting are gone (the
    // stand-in map does not grow, so -1 again)
    step(&g.gc->world);
    CHECK(g_slot_count == 2);
    const KyubuSpawn s = slime();
    KyubuCreature h = 0;
    REQUIRE(api->creature_spawn(g_spawner, &s, &h) == KY_OK);
    CHECK(rec.calls.back() == "insert -1, in a step: 0");

    // leaving the world with an insert still queued drops it: its id leaves the waiting list, and the log says so
    const uint64_t seq = Log::get().sequence();
    g_inside_step = [] {
        const KyubuSpawn s = slime();
        g_spawn_result[0] = api_table()->creature_spawn(g_spawner, &s, &g_spawned[0]);
        game::on_world_exit();
    };
    step(&g.gc->world);
    g_inside_step = nullptr;
    CHECK(g_spawn_result[0] == KY_OK);
    CHECK(g_slot_count == 3);
    CHECK(logged_lines(seq, "creature_spawn: the creature with id -1", "dropped with the world") == 1);
    game::on_world_enter();
    REQUIRE(api->creature_spawn(g_spawner, &s, &h) == KY_OK);
    CHECK(rec.calls.back() == "insert -1, in a step: 0");
    game::on_world_exit();
}

TEST_CASE("game-api: spawn on Server.exe") {
    Loader& l = L();
    const HostInfo saved = l.host;
    l.host.host = KY_HOST_SERVER;
    l.host.build_id = "test-build";
    cube_World* w = alloc_zeroed<cube_World>();
    FakeWorld fake;
    fake.init(w);
    load_base_map("verified", false);   // the recipe's functions are verified in the map
    game::boot();
    step(w);
    TestMod m;
    RecipeLog rec;
    char why[256] = {};
    // spawn, the zone-default behaviours and the companion are mapped for both builds;
    // the walk-path kind is still Cube.exe's, so a guard is refused before anything is built
    CHECK_MESSAGE(api_table()->game_available("spawn", why, sizeof why) == KY_OK, why);
    CHECK_MESSAGE(api_table()->game_available("behavior", why, sizeof why) == KY_OK, why);
    CHECK_MESSAGE(api_table()->game_available("behavior_companion", why, sizeof why) == KY_OK, why);
    CHECK(api_table()->game_available("behavior_path", why, sizeof why) == KY_E_UNAVAILABLE);
    CHECK_MESSAGE(std::string(why) == "not mapped for Server.exe yet", why);
    static const int64_t path[1][3] = {{65536, 131072, 7}};
    KyubuSpawn s = slime();
    s.behavior = KY_SPAWN_GUARD;
    s.path = path;
    s.path_count = 1;
    KyubuCreature h = 77;
    CHECK(api_table()->creature_spawn(m.on(KY_SIDE_SERVER), &s, &h) == KY_E_UNAVAILABLE);
    CHECK(h == 0);
    CHECK_MESSAGE(game::last_refusal() == "behavior_path is unavailable: not mapped for Server.exe yet", game::last_refusal());
    CHECK(rec.calls.empty());   // the game's memory is unchanged
    CHECK(g_allocated.empty());
    CHECK(w->creatures.size == 2);

    game::remove_world_hooks();
    game::remove_handle_hooks();
    DeleteCriticalSection((CRITICAL_SECTION*)&w->lock);
    VirtualFree(w, 0, MEM_RELEASE);
    SymbolTable::get().clear();
    l.host = saved;
    game::check_entries();
}

TEST_CASE("game-api: creatures in Lua") {
    // through the Lua binding, in a full-trust mod; and kyubu.game.creature_spawn on both sides
    ClientGame g;
    TestMod m;
    RecipeLog rec;
    game::on_world_exit();
    Loader& l = L();
    const std::string saved_kyubu = l.kyubu_dir, saved_mods = l.mods_dir;
    const auto saved_phase = l.phase.load();
    const std::string game_dir = temp_dir("lua-creatures");
    l.kyubu_dir = game_dir + "/kyubu";
    l.mods_dir = game_dir + "/mods";
    l.phase = KY_PHASE_PREINIT;
    const std::string mod = l.mods_dir + "/fx_game_creatures";
    REQUIRE(make_dirs(mod + "/scripts"));
    REQUIRE(write_text(mod + "/mod.toml", "id = \"fx_game_creatures\"\nname = \"Game API: creatures from Lua\"\n"
                                          "version = \"1.0.0\"\nkyubu = \"^1.0\"\nsides = [\"client\", \"server\"]\n"
                                          "trust = \"full\"\ndescription = \"Unit test: kyubu.game.creature_player and "
                                          "creature_get.\"\n\n[scripts]\nclient = \"scripts/client.lua\"\n"
                                          "server = \"scripts/server.lua\"\n"));
    REQUIRE(write_text(mod + "/scripts/client.lua", R"(
local game = kyubu.game
local function say(s) kyubu.info("fx_game_creatures: " .. s) end
local p, why = game.creature_player()
say("menu " .. tostring(p) .. "/" .. tostring(why))
local player
kyubu.on("fx_game_creatures:world", function()
  local a, b = game.creature_player(), game.creature_player()
  local t = {}
  t[a] = "found"
  local info = a:get()
  say(("same=%s key=%s valid=%s pos=%.0f,%.0f,%.0f yaw=%g hp=%g level=%d type=%d hostile=%d id=%d get=%s"):format(
    tostring(a == b and rawequal(a, b)), tostring(t[b]), tostring(a:valid()), info.pos.x, info.pos.y, info.pos.z,
    info.yaw, info.hp, info.level, info.type, info.hostile, info.id, tostring(game.creature_get(b).id == info.id)))
  say("str=" .. tostring(a) .. " meta=" .. tostring(getmetatable(a)))
  local ok, err = pcall(game.creature_get, 42)
  say("bad=" .. tostring(ok) .. "/" .. tostring(err))
  local none, none_why = game.creature_spawn{ type = 37, hostile = 1, level = 1, pos = {0, 0, 0} }
  say("client spawn " .. tostring(none) .. "/" .. tostring(none_why))
  player = a
end)
kyubu.on("fx_game_creatures:gone", function()
  local info, info_why = player:get()
  local got, got_why = game.creature_get(player)
  say(("gone valid=%s get=%s/%s creature_get=%s/%s str=%s"):format(tostring(player:valid()), tostring(info),
    tostring(info_why), tostring(got), tostring(got_why), tostring(player)))
end)
)"));
    REQUIRE(write_text(mod + "/scripts/server.lua", R"(
local game = kyubu.game
local function say(s) kyubu.info("fx_game_creatures: " .. s) end
local p, why = game.creature_player()
say("server " .. tostring(p) .. "/" .. tostring(why))
kyubu.on("fx_game_creatures:spawn", function()
  local a = game.creature_spawn{ type = 37, hostile = 1, level = 5, pos = {6553605, 6684672, 7}, yaw = 180 }
  local b = game.creature_spawn{ type = 37, hostile = 2, level = 1, pos = {x = 1.75, y = -2.5, z = 3} }
  local ia, ib = a:get(), b:get()
  say(("spawn a=%d,%d,%d,%d,%g pos=%.0f,%.0f,%.0f yaw=%g valid=%s b pos=%.0f,%.0f,%.0f yaw=%g hostile=%d"):format(
    ia.id, ia.type, ia.hostile, ia.level, ia.hp, ia.pos.x, ia.pos.y, ia.pos.z, ia.yaw, tostring(a:valid()),
    ib.pos.x, ib.pos.y, ib.pos.z, ib.yaw, ib.hostile))
  local c, c_why = game.creature_spawn{ type = 9999, hostile = 1, level = 1, pos = {0, 0, 0} }
  say("refused " .. tostring(c) .. "/" .. tostring(c_why))
  local ok, err = pcall(game.creature_spawn, { type = 37, hostile = 1, level = 1.5, pos = {0, 0, 0} })
  say("level=" .. tostring(ok) .. "/" .. tostring(err))
  ok, err = pcall(game.creature_spawn, { type = 37, hostile = 1, level = 1, pos = {0, 0, 0}, behavior = "dance" })
  say("behavior=" .. tostring(ok) .. "/" .. tostring(err))
  local m = game.creature_spawn{ type = 37, hostile = 1, level = 1, pos = {0, 0, 0}, behavior = "monster" }
  say("monster=" .. tostring(m ~= nil and m:valid()))
  local no_owner, no_owner_why = game.creature_spawn{ type = 37, hostile = 3, level = 1, pos = {0, 0, 0}, behavior = "companion" }
  say("companion " .. tostring(no_owner) .. "/" .. tostring(no_owner_why))
  local pet = game.creature_spawn{ type = 37, hostile = 3, level = 1, pos = {0, 0, 0}, behavior = "companion", owner = a }
  say("pet=" .. tostring(pet ~= nil and pet:valid()))
  local guard = game.creature_spawn{ type = 37, hostile = 3, level = 1, pos = {0, 0, 0}, behavior = "guard",
                                     path = { {1, 2, 3}, {x = 4, y = 5, z = 6} } }
  say("guard=" .. tostring(guard ~= nil and guard:valid()))
  ok, err = pcall(game.creature_spawn, { type = 37, hostile = 3, level = 1, pos = {0, 0, 0}, behavior = "guard", path = { {1, 2} } })
  say("path=" .. tostring(ok) .. "/" .. tostring(err))
  ok, err = pcall(game.creature_spawn, { type = 37, hostile = 3, level = 1, pos = {0, 0, 0}, behavior = "companion", owner = 5 })
  say("owner=" .. tostring(ok) .. "/" .. tostring(err))
  local guard_none, guard_none_why = game.creature_spawn{ type = 37, hostile = 3, level = 1, pos = {0, 0, 0}, behavior = "guard" }
  say("guard " .. tostring(guard_none) .. "/" .. tostring(guard_none_why))
  local d = game.creature_spawn{ type = 37, hostile = 6, level = 1, pos = {0, 0, 0}, behavior = "default" }
  say("default=" .. tostring(d ~= nil and d:valid()))
end)
)"));

    const uint64_t seq = Log::get().sequence();
    auto& mm = ModManager::get();
    mm.discover_and_resolve();
    mm.load_native();
    LuaRuntime::get().load_all();
    Mod* fx = mm.find("fx_game_creatures");
    REQUIRE(fx);
    CHECK(fx->state == ModState::Loaded);

    // in a world: the player twice and its state; then the game destroys it
    game::on_world_enter();
    step(&g.gc->world);
    set_player_state(g.fake.creatures[0]);
    KyubuCreature h = 0;
    REQUIRE(api_table()->creature_player(m.on(KY_SIDE_CLIENT), &h) == KY_OK);   // handles are per side, not per mod
    Events::get().emit("fx_game_creatures:world", KY_SIDE_CLIENT);
    destroy(g.fake.creatures[0]);
    Events::get().emit("fx_game_creatures:gone", KY_SIDE_CLIENT);
    Events::get().emit("fx_game_creatures:spawn", KY_SIDE_SERVER);

    std::vector<std::string> lines;
    for (auto& entry : Log::get().since(seq)) {
        const size_t at = entry.text.find("fx_game_creatures: ");
        if (at != std::string::npos) lines.push_back(entry.text.substr(at + strlen("fx_game_creatures: ")));
    }
    std::string all;
    for (auto& s : lines) all += s + "\n";
    auto has = [&](const std::string& s) { return std::find(lines.begin(), lines.end(), s) != lines.end(); };
    const std::string object = fmt("creature 0x%016llX", (unsigned long long)h);
    CHECK_MESSAGE(has("menu nil/no world is loaded"), all);
    CHECK_MESSAGE(has("server nil/creature_player is client-only and was called from the server side"), all);
    CHECK_MESSAGE(has("same=true key=found valid=true pos=6553605,-196608,549755813895 yaw=90 hp=123.5 level=7 type=2 "
                      "hostile=0 id=-5 get=true"), all);
    CHECK_MESSAGE(has("str=" + object + " (id -5) meta=creature"), all);
    CHECK_MESSAGE(has("bad=false/kyubu.game.creature_get: expected a creature, got number"), all);
    CHECK_MESSAGE(has("gone valid=false get=nil/the creature is gone creature_get=nil/the creature is gone str=" + object +
                      " (gone)"), all);
    CHECK_MESSAGE(has("client spawn nil/creature_spawn is server-only and was called from the client side"), all);
    CHECK_MESSAGE(has("spawn a=-1,37,1,5,105 pos=6553605,6684672,7 yaw=180 valid=true b pos=1,-3,3 yaw=0 hostile=2"), all);
    CHECK_MESSAGE(has("refused nil/entity_type is 9999, not a value of cube::EntityType (game_enum lists them)"), all);
    CHECK_MESSAGE(has("level=false/kyubu.game.creature_spawn: 'level' must be an integer from -2147483648 to 2147483647, "
                      "got 1.5"), all);
    CHECK_MESSAGE(has("behavior=false/kyubu.game.creature_spawn: 'behavior' must be \"still\", \"monster\", "
                      "\"friendly\", \"companion\", \"guard\" or \"default\", got \"dance\""), all);
    CHECK_MESSAGE(has("monster=true"), all);
    CHECK_MESSAGE(has("companion nil/owner required: KY_SPAWN_COMPANION needs the handle of the creature it follows in owner"), all);
    CHECK_MESSAGE(has("pet=true"), all);
    CHECK_MESSAGE(has("guard=true"), all);
    CHECK_MESSAGE(has("path=false/kyubu.game.creature_spawn: path[1].z must be a number of world units, got nil"), all);
    CHECK_MESSAGE(has("owner=false/kyubu.game.creature_spawn: 'owner': expected a creature, got number"), all);
    CHECK_MESSAGE(has("guard nil/path required: KY_SPAWN_GUARD needs 1 to 64 waypoints in path (path_count is 0)"), all);
    CHECK_MESSAGE(has("default=true"), all);
    CHECK(lines.size() == 19);

    // leave no mods and no world behind for other tests
    game::on_world_exit();
    l.mods_dir = temp_dir("lua-creatures-empty");
    mm.discover_and_resolve();
    l.kyubu_dir = saved_kyubu;
    l.mods_dir = saved_mods;
    l.phase = saved_phase;
}

// ---- the fourth ability slot's entries ----

// Stand-ins for the eight functions and sites of the ability primitives. Each has its own code, so each gets its own
// signature in the test symbol map.
#define ABILITY_STUB(n) \
    extern "C" NOINLINE int __cdecl game_test_ability_stub_##n(int x) { volatile int v = x * (n + 3); return v + (n << 4); }
ABILITY_STUB(0) ABILITY_STUB(1) ABILITY_STUB(2) ABILITY_STUB(3)
ABILITY_STUB(4) ABILITY_STUB(5) ABILITY_STUB(6) ABILITY_STUB(7)

namespace {

const char* const kAbilitySymbols[8] = {
    "cube::World::abilityDispatchSite", "cube::GameController::abilityBarBuiltSite", "IntVector::push_back",
    "ability_cooldown",                 "ability_cost",                              "cube::Creature::modeDuration",
    "save_character",                   "load_character"};

// The base map plus the eight symbols above, each verified except `candidate` (its name, or null for none).
void load_ability_map(const char* candidate) {
    load_base_map("verified");
    static const void* const fns[8] = {
        (const void*)&game_test_ability_stub_0, (const void*)&game_test_ability_stub_1, (const void*)&game_test_ability_stub_2,
        (const void*)&game_test_ability_stub_3, (const void*)&game_test_ability_stub_4, (const void*)&game_test_ability_stub_5,
        (const void*)&game_test_ability_stub_6, (const void*)&game_test_ability_stub_7};
    uintptr_t base = (uintptr_t)GetModuleHandleW(nullptr);
    std::string text = "build = \"test-build\"\n";
    for (int i = 0; i < 8; ++i)
        text += fmt("\n[[symbol]]\nname = \"%s\"\nrva = %u\nsignature = \"%s\"\nconvention = \"thiscall\"\nstatus = \"%s\"\n",
                    kAbilitySymbols[i], (uint32_t)((uintptr_t)fns[i] - base), code_bytes(fns[i]).c_str(),
                    candidate && strcmp(candidate, kAbilitySymbols[i]) == 0 ? "candidate" : "verified");
    std::vector<std::string> errors;
    SymbolTable::get().load_text(text, "ability-test.toml", "test-build", "kyubu", errors);
    REQUIRE(errors.empty());
}

int count_lines(uint64_t since, const char* a, const char* b = "", KyubuLogLevel level = (KyubuLogLevel)-1) {
    int n = 0;
    for (auto& line : Log::get().since(since))
        if (contains(line.text, a) && contains(line.text, b) && (level == (KyubuLogLevel)-1 || line.level == level)) ++n;
    return n;
}

}  // namespace

TEST_CASE("game-api: the fourth ability slot needs five primitives") {
    Loader& l = L();
    const HostInfo saved = l.host;
    l.host.host = KY_HOST_CLIENT;
    l.host.build_id = "test-build";
    const KyubuApi* api = api_table();
    char why[256] = {};
    std::string slot_why;

    // every entry of the five primitives verified: the slot is available
    load_ability_map(nullptr);
    uint64_t seq = Log::get().sequence();
    game::check_entries();
    for (const char* p : {"ability_state", "ability_step", "ability_bar", "ability_stats", "ability_icons"})
        CHECK_MESSAGE(api->game_available(p, why, sizeof why) == KY_OK, p << ": " << why);
    CHECK_MESSAGE(game::ability_slot_available(&slot_why), slot_why);
    CHECK(slot_why.empty());
    CHECK(count_lines(seq, "the fourth ability slot is available") == 1);
    CHECK(count_lines(seq, "ability", "", KY_LOG_WARN) == 0);
    // outside the set: stun_time is a verified field of the loader's layouts (probe ability-interrupts), as are
    // the rank entries here, so both are available. The unavailable path of ability_stun (a stun ends an ability with
    // "interrupted") has no stand-in symbol to test it with: the reason logic of 4.4 owns it
    CHECK_MESSAGE(api->game_available("ability_stun", why, sizeof why) == KY_OK, why);
    CHECK(count_lines(seq, "ability_stun is unavailable", "interrupted") == 0);
    CHECK(api->game_available("ability_ranks", why, sizeof why) == KY_OK);
    bool seen = false;
    for (auto& line : game::report())
        if (line == "fourth ability slot: available") seen = true;
    CHECK(seen);

    // one entry of the set is candidate: the slot is off, the log names the entry once, the other primitives stay
    load_ability_map("IntVector::push_back");
    seq = Log::get().sequence();
    game::check_entries();
    CHECK(api->game_available("ability_bar", why, sizeof why) == KY_E_UNAVAILABLE);
    CHECK_MESSAGE(contains(why, "IntVector::push_back: candidate, not verified (test-build)"), why);
    CHECK(api->game_available("ability_step", why, sizeof why) == KY_OK);
    CHECK(api->game_available("ability_icons", why, sizeof why) == KY_OK);
    CHECK(!game::ability_slot_available(&slot_why));
    CHECK_MESSAGE(slot_why == "ability_bar: IntVector::push_back: candidate, not verified (test-build)", slot_why);
    CHECK(count_lines(seq, "the fourth ability slot is off", "IntVector::push_back", KY_LOG_WARN) == 1);
    CHECK(count_lines(seq, "IntVector::push_back") == 1);   // once, not once per primitive
    seen = false;
    for (auto& line : game::report())
        if (line == "fourth ability slot: ability_bar: IntVector::push_back: candidate, not verified (test-build)") seen = true;
    CHECK(seen);

    // a missing entry of another primitive of the set blocks it the same way
    load_ability_map("ability_cost");
    game::check_entries();
    CHECK(!game::ability_slot_available(&slot_why));
    CHECK_MESSAGE(contains(slot_why.c_str(), "ability_stats: ability_cost: candidate, not verified"), slot_why);

    // ranks not mapped yet: save_character is candidate, the slot still runs, and the blocking entry is named
    load_ability_map("save_character");
    seq = Log::get().sequence();
    game::check_entries();
    CHECK_MESSAGE(game::ability_slot_available(&slot_why), slot_why);
    CHECK(api->game_available("ability_ranks", why, sizeof why) == KY_E_UNAVAILABLE);
    CHECK_MESSAGE(contains(why, "save_character: candidate, not verified (test-build)"), why);
    CHECK(count_lines(seq, "ability_ranks is unavailable", "every ability rank reads 1") == 1);
    CHECK(count_lines(seq, "ability", "", KY_LOG_WARN) == 0);

    // Server.exe has no skill bar: its slot is state + step + stats, the bar and icons
    // are "not mapped for Server.exe yet", and nothing is a warning or an error in the log
    load_ability_map(nullptr);
    l.host.host = KY_HOST_SERVER;
    seq = Log::get().sequence();
    game::check_entries();
    CHECK_MESSAGE(game::ability_slot_available(&slot_why), slot_why);
    CHECK(api->game_available("ability_state", why, sizeof why) == KY_OK);   // its entries are mapped for both builds
    CHECK(api->game_available("ability_step", why, sizeof why) == KY_OK);
    CHECK(api->game_available("ability_stats", why, sizeof why) == KY_OK);
    CHECK(api->game_available("ability_bar", why, sizeof why) == KY_E_UNAVAILABLE);
    CHECK_MESSAGE(contains(why, "not mapped for Server.exe yet"), why);
    CHECK(count_lines(seq, "ability", "", KY_LOG_WARN) == 0);
    CHECK(count_lines(seq, "ability", "", KY_LOG_ERROR) == 0);

    // a server twin still `candidate` (the stat functions before the user's review) keeps the server's slot off and names it
    load_ability_map("cube::Creature::modeDuration");
    seq = Log::get().sequence();
    game::check_entries();
    CHECK(!game::ability_slot_available(&slot_why));
    CHECK_MESSAGE(contains(slot_why.c_str(), "ability_stats: cube::Creature::modeDuration: candidate, not verified"), slot_why);
    CHECK(count_lines(seq, "the fourth ability slot is off on Server.exe") == 1);
    CHECK(count_lines(seq, "ability", "", KY_LOG_WARN) == 0);

    SymbolTable::get().clear();
    l.host = saved;
    game::check_entries();
}

// ---- the game API for abilities ----

// Stand-ins for the two game functions ability_start asks, with the game's ABIs (thiscall, the creature in ECX).
static volatile bool g_use_interruptible = true;
static volatile bool g_use_can_use = true;
static volatile int32_t g_use_asked = -1;
extern "C" NOINLINE bool __fastcall game_test_mode_interruptible(cube_Creature*, void*) { return g_use_interruptible; }
extern "C" NOINLINE bool __fastcall game_test_can_use_ability(cube_Creature*, void*, int32_t id) {
    g_use_asked = id;
    return g_use_can_use;
}

namespace {

// The eight ability symbols of load_ability_map, and the two of ability_start (verified).
void load_ability_use_map(const char* candidate) {
    load_ability_map(candidate);
    uintptr_t base = (uintptr_t)GetModuleHandleW(nullptr);
    const struct { const char* name; const void* fn; } fns[] = {
        {"cube::Creature::modeInterruptible", (const void*)&game_test_mode_interruptible},
        {"cube::Creature::canUseAbility", (const void*)&game_test_can_use_ability}};
    std::string text = "build = \"test-build\"\n";
    for (auto& f : fns)
        text += fmt("\n[[symbol]]\nname = \"%s\"\nrva = %u\nsignature = \"%s\"\nconvention = \"thiscall\"\nstatus = \"verified\"\n",
                    f.name, (uint32_t)((uintptr_t)f.fn - base), code_bytes(f.fn).c_str());
    std::vector<std::string> errors;
    SymbolTable::get().load_text(text, "ability-use-test.toml", "test-build", "kyubu", errors);
    REQUIRE(errors.empty());
}

// A creature's cooldown map with one entry: std::map<int, int> as the game lays it out (head, root; key at +0x10, value at +0x14).
struct CooldownMap {
    struct Node {
        std_tree_node n;
        int32_t key;
        int32_t value;
    };
    static_assert(offsetof(Node, key) == 0x10 && offsetof(Node, value) == 0x14, "the fake follows the game's node");
    Node head = {}, root = {};
    void set(cube_Creature* c, int key, int value) {
        head = {};
        root = {};
        head.n.isnil = 1;
        head.n.parent = &root.n; head.n.left = &root.n; head.n.right = &root.n;
        root.n.parent = &head.n; root.n.left = &head.n; root.n.right = &head.n;
        root.key = key;
        root.value = value;
        c->ability_cooldowns.head = &head.n;
        c->ability_cooldowns.size = 1;
    }
};

std::vector<std::string> g_ability_calls;   // what the callbacks of game-test:burst saw
void KYUBU_CALL use_on_start(void*, const KyubuAbilityCtx* c) { g_ability_calls.push_back("start " + std::string(c->id)); }
void KYUBU_CALL use_on_step(void*, const KyubuAbilityCtx* c) { g_ability_calls.push_back("step " + std::to_string(c->steps)); }
void KYUBU_CALL use_on_end(void*, const KyubuAbilityCtx* c) {
    g_ability_calls.push_back(std::string("end ") + game::end_reason_name((game::EndReason)c->reason));
}

void reset_ability_registries() {
    Registries& R = Registries::get();
    R.~Registries();
    new (&R) Registries();
    R.init_builtin();
    ability_callbacks_clear();
}

// game-test:burst (number 112: 800 ms, mp 0.25) defined and frozen, the ten symbols verified, the World with its player
// (creature 1, the local player, hp 100, mp 1) and a monster (creature 2, hostile_type 1).
struct AbilityApiRig {
    ClientGame g;
    TestMod m;
    CooldownMap cd;
    KyubuPhase phase = L().phase.load();
    cube_Creature* player;
    cube_Creature* monster;
    AbilityApiRig() {
        reset_ability_registries();
        game::reset_ability_step_for_test();
        g_ability_calls.clear();
        g_use_interruptible = true;
        g_use_can_use = true;
        g_use_asked = -1;
        L().phase = KY_PHASE_REGISTER;
        static const uint32_t cooldown[4] = {6000, 5500, 5000, 4500};
        KyubuAbilityDef d = {};
        d.size = sizeof d;
        d.duration_ms = 800;
        d.mp_cost = 0.25f;
        d.max_rank = 3;
        d.cooldown_ms = cooldown;
        d.slot = KY_ABILITY_SLOT_FOURTH;
        d.class_type = 1;
        d.specialization = KY_ABILITY_SPEC_ANY;
        d.on_start = use_on_start;
        d.on_step = use_on_step;
        d.on_end = use_on_end;
        REQUIRE(api_table()->ability_define(m.on(KY_SIDE_CLIENT), "game-test:burst", &d) == KY_OK);
        Registries::get().freeze([](const std::string& o) { return o == "game-test" ? 0 : 100; });
        ability_slots_resolve(true);
        load_ability_use_map(nullptr);
        game::check_entries();
        player = g.fake.creatures[0];
        monster = g.fake.creatures[1];
        player->data.hp = 100;
        player->data.mp = 1.0f;
        monster->data.hp = 100;
        monster->data.mp = 1.0f;
        monster->data.hostile_type = 1;
        game::on_world_enter();
        step(&g.gc->world);
    }
    ~AbilityApiRig() {
        game::on_world_exit();
        game::reset_ability_step_for_test();
        L().phase = phase;
        reset_ability_registries();
    }
    KyubuCreature client(cube_Creature* c) { return game::handle_for(KY_SIDE_CLIENT, c); }
    KyubuCreature server(cube_Creature* c) { return game::handle_for(KY_SIDE_SERVER, c); }
    KyubuModHandle on_client() { return m.on(KY_SIDE_CLIENT); }
    KyubuModHandle on_server() { return m.on(KY_SIDE_SERVER); }
    // One World step with the hook at the site, then the pass (the mode time moves on after the site).
    void run(cube_Creature* c) {
        game::ability_step_creature(&g.gc->world, c);
        if (c->data.current_mode >= 111) c->data.mode_start_time += 16;
        game::ability_end_pass();
    }
};

}  // namespace

TEST_CASE("game-api: reading a creature's ability and its cooldowns") {
    AbilityApiRig r;
    const KyubuApi* api = api_table();
    const KyubuCreature h = r.client(r.player);
    KyubuAbilityInfo info = {};
    info.size = sizeof info;

    // in no ability: number 0, no id
    CHECK(api->ability_get(r.on_client(), h, &info) == KY_OK);
    CHECK(info.number == 0);
    CHECK(std::string(info.id).empty());
    CHECK(info.elapsed_ms == 0);

    // a vanilla ability, and the time since it started grows between two reads
    r.player->data.current_mode = 54;
    r.player->data.mode_start_time = 100;
    REQUIRE(api->ability_get(r.on_client(), h, &info) == KY_OK);
    CHECK(info.number == 54);
    CHECK(std::string(info.id) == "cubeworld:smash");
    CHECK(info.elapsed_ms == 100);
    r.player->data.mode_start_time = 340;
    REQUIRE(api->ability_get(r.on_client(), h, &info) == KY_OK);
    CHECK(info.elapsed_ms == 340);

    // a mod's ability, and a number the registry has no name for (an empty id)
    r.player->data.current_mode = 112;
    REQUIRE(api->ability_get(r.on_client(), h, &info) == KY_OK);
    CHECK(info.number == 112);
    CHECK(std::string(info.id) == "game-test:burst");
    r.player->data.current_mode = 200;
    REQUIRE(api->ability_get(r.on_client(), h, &info) == KY_OK);
    CHECK(info.number == 200);
    CHECK(std::string(info.id).empty());

    // a caller whose struct ends after `number` gets the first two fields; below that, or NULL, is a bad argument
    struct Small { uint32_t size, number; } small = {sizeof(Small), 77};
    CHECK(api->ability_get(r.on_client(), h, (KyubuAbilityInfo*)&small) == KY_OK);
    CHECK(small.number == 200);
    small.size = 4;
    CHECK(api->ability_get(r.on_client(), h, (KyubuAbilityInfo*)&small) == KY_E_INVALID_ARG);
    CHECK(api->ability_get(r.on_client(), h, nullptr) == KY_E_INVALID_ARG);

    // the other side's handle, and a handle that is not one
    CHECK(api->ability_get(r.on_server(), h, &info) == KY_E_SIDE);
    CHECK(api->ability_get(r.on_client(), 0, &info) == KY_E_INVALID_ARG);

    // cooldowns: the map's value for a number, 0 for an entry that ran out, a number with no entry, or a creature with no map
    uint32_t ms = 99;
    CHECK(api->ability_cooldown(r.on_client(), h, 111, &ms) == KY_OK);
    CHECK(ms == 0);   // the creature has no cooldown map at all
    r.cd.set(r.player, 111, 1500);
    CHECK(api->ability_cooldown(r.on_client(), h, 111, &ms) == KY_OK);
    CHECK(ms == 1500);
    CHECK(api->ability_cooldown(r.on_client(), h, 112, &ms) == KY_OK);
    CHECK(ms == 0);
    r.cd.set(r.player, 54, 0);
    CHECK(api->ability_cooldown(r.on_client(), h, 54, &ms) == KY_OK);
    CHECK(ms == 0);
    r.cd.set(r.player, 54, -20);
    CHECK(api->ability_cooldown(r.on_client(), h, 54, &ms) == KY_OK);
    CHECK(ms == 0);
    r.cd.set(r.player, 54, 3000);   // a vanilla number reads the same map
    CHECK(api->ability_cooldown(r.on_client(), h, 54, &ms) == KY_OK);
    CHECK(ms == 3000);
    CHECK(api->ability_cooldown(r.on_client(), h, 256, &ms) == KY_E_INVALID_ARG);
    CHECK(api->ability_cooldown(r.on_client(), h, 54, nullptr) == KY_E_INVALID_ARG);

    // a monster is the server side's, and either side reads it through its own handle
    CHECK(api->ability_get(r.on_server(), r.server(r.monster), &info) == KY_OK);
    CHECK(api->ability_get(r.on_client(), r.client(r.monster), &info) == KY_OK);

    // the game destroys the creature: both calls fail as gone, and `out` is left alone
    destroy(r.player);
    info.number = 7;
    CHECK(api->ability_get(r.on_client(), h, &info) == KY_E_GONE);
    CHECK(info.number == 7);
    ms = 5;
    CHECK(api->ability_cooldown(r.on_client(), h, 54, &ms) == KY_E_GONE);
    CHECK(ms == 0);
}

TEST_CASE("game-api: setting a creature's cooldown") {
    AbilityApiRig r;
    const KyubuApi* api = api_table();
    const KyubuCreature h = r.client(r.player);
    uint32_t ms = 0;

    // the map's entry is written, a lower value and 0 too
    r.cd.set(r.player, 112, 5500);
    CHECK(api->ability_cooldown_set(r.on_client(), h, 112, 80000) == KY_OK);
    CHECK(r.cd.root.value == 80000);
    CHECK(api->ability_cooldown_set(r.on_client(), h, 112, 0) == KY_OK);
    CHECK(r.cd.root.value == 0);
    CHECK(api->ability_cooldown(r.on_client(), h, 112, &ms) == KY_OK);
    CHECK(ms == 0);

    // a number with no entry: nothing is made (the game makes it at the first step)
    CHECK(api->ability_cooldown_set(r.on_client(), h, 111, 3000) == KY_OK);
    CHECK(r.cd.root.key == 112);
    CHECK(r.player->ability_cooldowns.size == 1);

    // bad numbers and times
    CHECK(api->ability_cooldown_set(r.on_client(), h, 0, 10) == KY_E_INVALID_ARG);
    CHECK(api->ability_cooldown_set(r.on_client(), h, 256, 10) == KY_E_INVALID_ARG);
    CHECK(api->ability_cooldown_set(r.on_client(), h, 112, KY_ABILITY_COOLDOWN_MAX + 1) == KY_E_INVALID_ARG);
    CHECK(api->ability_cooldown_set(r.on_client(), h, 112, KY_ABILITY_COOLDOWN_MAX) == KY_OK);

    // only the side that owns the creature: the client cannot write a monster's, the server can
    r.cd.set(r.monster, 112, 400);
    CHECK(api->ability_cooldown_set(r.on_client(), r.client(r.monster), 112, 0) == KY_E_SIDE);
    CHECK(r.cd.root.value == 400);
    CHECK(api->ability_cooldown_set(r.on_server(), r.server(r.monster), 112, 0) == KY_OK);
    CHECK(r.cd.root.value == 0);

    destroy(r.player);
    CHECK(api->ability_cooldown_set(r.on_client(), h, 112, 0) == KY_E_GONE);
}

TEST_CASE("game-api: starting and ending a mod ability") {
    AbilityApiRig r;
    const KyubuApi* api = api_table();
    const KyubuCreature h = r.client(r.player);
    cube_World* w = &r.g.gc->world;

    // vanilla and undefined numbers are bad arguments, and the creature is unchanged
    for (uint32_t number : {0u, 54u, 110u, 113u, 255u, 300u}) {
        CHECK_MESSAGE(api->ability_start(r.on_client(), h, number) == KY_E_INVALID_ARG, number);
        CHECK(r.player->data.current_mode == 0);
    }
    CHECK(g_use_asked == -1);   // the game's canUseAbility was not asked

    // the start: the id becomes the mode and the time 0, the way abilityStartSite does it; nothing else is written yet
    r.player->data.mode_start_time = 5000;
    CHECK(api->ability_start(r.on_client(), h, 112) == KY_OK);
    CHECK(r.player->data.current_mode == 112);
    CHECK(r.player->data.mode_start_time == 0);
    CHECK(r.player->data.mp == 1.0f);
    CHECK(g_use_asked == 112);
    CHECK(g_ability_calls.empty());

    // the step runner then runs it as it runs a press of key 4: on_start, on_step, the mp taken once
    r.run(r.player);
    CHECK(r.player->data.mp == 0.75f);
    REQUIRE(g_ability_calls.size() == 2);
    CHECK(g_ability_calls[0] == "start game-test:burst");
    CHECK(g_ability_calls[1] == "step 1");
    r.run(r.player);
    CHECK(r.player->data.mp == 0.75f);

    // ending: the next safe point writes mode 0 and runs on_end with `cancelled`
    CHECK(api->ability_end(r.on_client(), h) == KY_OK);
    CHECK(r.player->data.current_mode == 112);   // not yet
    game::ability_end_pass();
    CHECK(r.player->data.current_mode == 0);
    CHECK(g_ability_calls.back() == "end cancelled");
    // and again: nothing is left to end
    CHECK(api->ability_end(r.on_client(), h) == KY_E_NOT_FOUND);

    // a start the step runner has not seen yet is taken back at once, and nothing ran
    g_ability_calls.clear();
    CHECK(api->ability_start(r.on_client(), h, 112) == KY_OK);
    CHECK(api->ability_end(r.on_client(), h) == KY_OK);
    CHECK(r.player->data.current_mode == 0);
    CHECK(g_ability_calls.empty());

    // on cooldown (the game stored it at the first step): refused, with the reason, and nothing starts
    r.cd.set(r.player, 112, 3377);
    CHECK(api->ability_start(r.on_client(), h, 112) == KY_E_REFUSED);
    CHECK_MESSAGE(game::last_refusal().find("on cooldown") != std::string::npos, game::last_refusal());
    CHECK_MESSAGE(game::last_refusal().find("3377 ms left") != std::string::npos, game::last_refusal());
    CHECK(r.player->data.current_mode == 0);
    r.cd.set(r.player, 112, 0);   // the cooldown ran out
    CHECK(api->ability_start(r.on_client(), h, 112) == KY_OK);
    r.player->data.current_mode = 0;

    // not enough mp: 0.25 is the cost
    r.player->data.mp = 0.2f;
    CHECK(api->ability_start(r.on_client(), h, 112) == KY_E_REFUSED);
    CHECK_MESSAGE(game::last_refusal().find("not enough mp") != std::string::npos, game::last_refusal());
    CHECK(r.player->data.current_mode == 0);
    r.player->data.mp = 0.25f;   // exactly the cost is enough, as the game's canUseAbility compares
    CHECK(api->ability_start(r.on_client(), h, 112) == KY_OK);
    r.player->data.current_mode = 0;
    r.player->data.mp = 1.0f;

    // busy: the game says the current mode cannot be interrupted
    g_use_interruptible = false;
    r.player->data.current_mode = 48;
    CHECK(api->ability_start(r.on_client(), h, 112) == KY_E_REFUSED);
    CHECK_MESSAGE(game::last_refusal().find("busy") != std::string::npos, game::last_refusal());
    CHECK(r.player->data.current_mode == 48);
    g_use_interruptible = true;
    r.player->data.current_mode = 0;

    // the game's own canUseAbility has the last word (a timer in the creature)
    g_use_can_use = false;
    CHECK(api->ability_start(r.on_client(), h, 112) == KY_E_REFUSED);
    CHECK_MESSAGE(game::last_refusal().find("canUseAbility") != std::string::npos, game::last_refusal());
    CHECK(r.player->data.current_mode == 0);
    g_use_can_use = true;

    // the owner: the client side starts only the local player's abilities; the server side the monsters'
    CHECK(api->ability_start(r.on_client(), r.client(r.monster), 112) == KY_E_SIDE);
    CHECK(r.monster->data.current_mode == 0);
    CHECK(api->ability_start(r.on_server(), r.server(r.player), 112) == KY_E_SIDE);
    CHECK(api->ability_end(r.on_client(), r.client(r.monster)) == KY_E_SIDE);
    CHECK(api->ability_start(r.on_server(), r.server(r.monster), 112) == KY_OK);
    CHECK(r.monster->data.current_mode == 112);
    r.run(r.monster);
    CHECK(r.monster->data.mp == 0.75f);
    CHECK(api->ability_end(r.on_server(), r.server(r.monster)) == KY_OK);
    game::ability_end_pass();
    CHECK(r.monster->data.current_mode == 0);

    // a creature the step runner would never run (another player's, in single-player): refused, not left to hang
    r.monster->data.hostile_type = 0;
    CHECK(api->ability_start(r.on_server(), r.server(r.monster), 112) == KY_E_REFUSED);
    CHECK_MESSAGE(game::last_refusal().find("step runner") != std::string::npos, game::last_refusal());
    CHECK(r.monster->data.current_mode == 0);
    r.monster->data.hostile_type = 1;
    w->joined = 1;   // a monster in a joined client's World is the server's: the client side has no say
    CHECK(api->ability_start(r.on_client(), r.client(r.monster), 112) == KY_E_SIDE);
    w->joined = 0;

    // a bad handle, and a gone creature
    CHECK(api->ability_start(r.on_client(), 0, 112) == KY_E_INVALID_ARG);
    CHECK(api->ability_end(r.on_client(), 0) == KY_E_INVALID_ARG);
    destroy(r.player);
    CHECK(api->ability_start(r.on_client(), h, 112) == KY_E_GONE);
    CHECK(api->ability_end(r.on_client(), h) == KY_E_GONE);
}

TEST_CASE("game-api: ability_start needs the fourth slot and the game's two functions") {
    AbilityApiRig r;
    const KyubuApi* api = api_table();
    char why[256] = {};
    const KyubuCreature h = r.client(r.player);
    CHECK(api->game_available("ability_use", why, sizeof why) == KY_OK);

    // one of the slot's five primitives is candidate: ability_use stays available, the slot does not, and nothing is written
    load_ability_use_map("IntVector::push_back");
    game::check_entries();
    CHECK(api->game_available("ability_use", why, sizeof why) == KY_OK);
    CHECK(api->ability_start(r.on_client(), h, 112) == KY_E_UNAVAILABLE);
    CHECK_MESSAGE(game::last_refusal().find("IntVector::push_back") != std::string::npos, game::last_refusal());
    CHECK(r.player->data.current_mode == 0);
    CHECK(api->ability_end(r.on_client(), h) == KY_E_UNAVAILABLE);
    // the reads need only ability_state
    KyubuAbilityInfo info = {};
    info.size = sizeof info;
    CHECK(api->ability_get(r.on_client(), h, &info) == KY_OK);

    // a build where the game's two functions are not mapped: no ability_start, and the slot is untouched
    load_ability_map(nullptr);
    game::check_entries();
    CHECK(game::ability_slot_available());
    CHECK(api->game_available("ability_use", why, sizeof why) == KY_E_UNAVAILABLE);
    CHECK_MESSAGE(std::string(why).find("cube::Creature::modeInterruptible") != std::string::npos, why);
    CHECK(api->ability_start(r.on_client(), h, 112) == KY_E_UNAVAILABLE);
    CHECK(r.player->data.current_mode == 0);
    CHECK(api->ability_get(r.on_client(), h, &info) == KY_OK);

    // Server.exe has no skill bar
    load_ability_use_map(nullptr);
    L().host.host = KY_HOST_SERVER;
    game::check_entries();
    CHECK(api->game_available("ability_use", why, sizeof why) == KY_E_UNAVAILABLE);
    L().host.host = KY_HOST_CLIENT;
    game::check_entries();
}

TEST_CASE("game-api: ability_start refuses a disarmed creature and works again once the flag is cleared") {
    AbilityApiRig r;
    const KyubuApi* api = api_table();
    const KyubuCreature h = r.client(r.player);
    game::force_primitive_for_test(game::Prim::creature_disarmed, 1);
    game::creature_flags_world_exit();

    REQUIRE(api->creature_set_flags(r.on_client(), h, KY_CREATURE_DISARMED) == KY_OK);
    CHECK(api->ability_start(r.on_client(), h, 112) == KY_E_REFUSED);
    CHECK_MESSAGE(game::last_refusal().find("disarmed") != std::string::npos, game::last_refusal());
    CHECK(r.player->data.current_mode == 0);
    CHECK(r.player->data.mp == 1.0f);
    CHECK(g_use_asked == -1);   // refused before the game's canUseAbility is asked

    REQUIRE(api->creature_set_flags(r.on_client(), h, 0) == KY_OK);
    CHECK(api->ability_start(r.on_client(), h, 112) == KY_OK);
    CHECK(r.player->data.current_mode == 112);

    game::creature_flags_world_exit();
    game::force_primitive_for_test(game::Prim::creature_disarmed, -1);
}

// ---- the ability ranks ----

namespace {

// The ranks file in a temporary folder; the binding reads it from there, and nothing is selected.
struct RankFile {
    std::filesystem::path dir;
    RankFile() {
        char tmp[MAX_PATH];
        GetTempPathA(MAX_PATH, tmp);
        dir = std::filesystem::path(tmp) / ("kyubu-rank-bind-" + std::to_string(GetCurrentProcessId()));
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir / "Save");
        game::set_rank_path_for_test(file());
    }
    ~RankFile() {
        game::set_rank_path_for_test("");
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    std::string file() const { return (dir / "Save" / "characters.kyubu-abilities.json").string(); }
    std::string text() const {
        auto d = read_file(file());
        return d ? std::string(d->begin(), d->end()) : std::string("<missing>");
    }
    // The game starts again: the store forgets everything but the file.
    void restart() { game::set_rank_path_for_test(file()); }
};

void play(cube_Creature* c, int32_t slot, const char* name) {
    memset(c->data.name, 0, sizeof c->data.name);
    memcpy(c->data.name, name, strlen(name));
    game::ability_rank_character(slot, c);
}

}  // namespace

TEST_CASE("game-api: ability_rank_get and ability_rank_set") {
    AbilityApiRig r;
    RankFile f;
    const KyubuApi* api = api_table();
    uint32_t rank = 77;

    // nobody is selected yet: rank 1 on the bar, a refusal that says so, and no file
    CHECK(game::ability_rank_of(112) == 1);
    CHECK(api->ability_rank_get(r.on_client(), 112, &rank) == KY_E_REFUSED);
    CHECK_MESSAGE(game::last_refusal().find("no character is selected") != std::string::npos, game::last_refusal());
    CHECK(api->ability_rank_set(r.on_client(), 112, 2, &rank) == KY_E_REFUSED);
    CHECK(!file_exists(f.file()));

    // a character with no entry has rank 1; set clamps to the ability's max_rank (3), writes at once, and the bar's rank follows
    play(r.player, 0, "Tester");
    REQUIRE(api->ability_rank_get(r.on_client(), 112, &rank) == KY_OK);
    CHECK(rank == 1);
    REQUIRE(api->ability_rank_set(r.on_client(), 112, 2, &rank) == KY_OK);
    CHECK(rank == 2);
    CHECK(game::ability_rank_of(112) == 2);
    CHECK(f.text().find("\"game-test:burst\": 2") != std::string::npos);
    REQUIRE(api->ability_rank_set(r.on_client(), 112, 9, &rank) == KY_OK);   // Above the maximum
    CHECK(rank == 3);
    CHECK(game::ability_rank_of(112) == 3);
    REQUIRE(api->ability_rank_set(r.on_client(), 112, 0, nullptr) == KY_OK);   // Set to 0
    REQUIRE(api->ability_rank_get(r.on_client(), 112, &rank) == KY_OK);
    CHECK(rank == 0);
    CHECK(game::ability_rank_of(112) == 0);
    CHECK(api->ability_rank_set(r.on_client(), 112, 3, nullptr) == KY_OK);

    // Kept across a restart: the game starts again, the character is played again
    f.restart();
    CHECK(game::ability_rank_of(112) == 1);   // nothing selected after a restart
    play(r.player, 0, "Tester");
    REQUIRE(api->ability_rank_get(r.on_client(), 112, &rank) == KY_OK);
    CHECK(rank == 3);
    CHECK(game::ability_rank_of(112) == 3);

    // Another character: slot 1 has its own ranks, and a slot whose name differs reads the default
    play(r.player, 1, "Other");
    REQUIRE(api->ability_rank_get(r.on_client(), 112, &rank) == KY_OK);
    CHECK(rank == 1);
    play(r.player, 0, "Renamed");
    REQUIRE(api->ability_rank_get(r.on_client(), 112, &rank) == KY_OK);
    CHECK(rank == 1);
    play(r.player, 0, "Tester");
    REQUIRE(api->ability_rank_get(r.on_client(), 112, &rank) == KY_OK);
    CHECK(rank == 3);

    // a negative slot selects nothing new
    play(r.player, 1, "Other");
    game::ability_rank_character(-1, r.monster);
    REQUIRE(api->ability_rank_get(r.on_client(), 112, &rank) == KY_OK);
    CHECK(rank == 1);
    play(r.player, 0, "Tester");

    // arguments: a vanilla number, a number nobody defined, a NULL out
    CHECK(api->ability_rank_get(r.on_client(), 54, &rank) == KY_E_INVALID_ARG);
    CHECK(api->ability_rank_set(r.on_client(), 200, 1, &rank) == KY_E_INVALID_ARG);
    CHECK(api->ability_rank_get(r.on_client(), 112, nullptr) == KY_E_INVALID_ARG);
    CHECK(game::ability_rank_of(54) == 1);

    // client side only
    CHECK(api->ability_rank_get(r.on_server(), 112, &rank) == KY_E_SIDE);
    CHECK(api->ability_rank_set(r.on_server(), 112, 1, &rank) == KY_E_SIDE);

    // the file cannot be written (a folder is where it goes): the rank still holds in memory and the call says so
    std::error_code ec;
    std::filesystem::remove_all(f.dir / "Save", ec);
    std::filesystem::create_directories(f.dir / "Save" / "characters.kyubu-abilities.json");
    CHECK(api->ability_rank_set(r.on_client(), 112, 2, &rank) == KY_E_REFUSED);
    CHECK(rank == 2);
    CHECK(game::ability_rank_of(112) == 2);
    CHECK_MESSAGE(game::last_refusal().find("could not be written") != std::string::npos, game::last_refusal());
}

TEST_CASE("game-api: the ability ranks need ability_ranks") {
    AbilityApiRig r;
    RankFile f;
    const KyubuApi* api = api_table();
    uint32_t rank = 0;
    play(r.player, 0, "Tester");
    REQUIRE(api->ability_rank_set(r.on_client(), 112, 3, &rank) == KY_OK);
    CHECK(game::ability_rank_of(112) == 3);

    // load_character is a candidate: the slot still runs, every rank reads 1, and both functions name the blocking entry
    load_ability_use_map("load_character");
    game::check_entries();
    CHECK(game::ability_slot_available());
    CHECK(game::ability_rank_of(112) == 1);
    CHECK(api->ability_rank_get(r.on_client(), 112, &rank) == KY_E_UNAVAILABLE);
    CHECK_MESSAGE(game::last_refusal().find("load_character: candidate, not verified") != std::string::npos, game::last_refusal());
    CHECK(api->ability_rank_set(r.on_client(), 112, 1, &rank) == KY_E_UNAVAILABLE);
    CHECK(f.text().find("\"game-test:burst\": 3") != std::string::npos);   // nothing was written

    // the stored rank comes back with the mapping
    load_ability_use_map(nullptr);
    game::check_entries();
    CHECK(game::ability_rank_of(112) == 3);

    // Server.exe has no skill bar and no ranks
    L().host.host = KY_HOST_SERVER;
    game::check_entries();
    CHECK(game::ability_rank_of(112) == 1);
    L().host.host = KY_HOST_CLIENT;
    game::check_entries();
}

TEST_CASE("game-api: the console command ability rank") {
    AbilityApiRig r;
    RankFile f;
    auto one = [](const std::vector<std::string>& v) { return v.size() == 1 ? v[0] : "<" + std::to_string(v.size()) + " lines>"; };
    CHECK(one(game::ability_rank_lines("")) == "usage: ability rank <id> [rank]");
    CHECK(contains(one(game::ability_rank_lines(" nobody:such")), "no ability \"nobody:such\""));
    CHECK(contains(one(game::ability_rank_lines(" game-test:burst")), "no character is selected"));
    play(r.player, 0, "Tester");
    CHECK(one(game::ability_rank_lines(" game-test:burst")) == "game-test:burst: rank 1 of 3");
    CHECK(one(game::ability_rank_lines(" game-test:burst 2")) == "game-test:burst: rank 2 of 3");
    CHECK(one(game::ability_rank_lines(" game-test:burst  9 ")) == "game-test:burst: rank 3 of 3");
    CHECK(one(game::ability_rank_lines(" game-test:burst")) == "game-test:burst: rank 3 of 3");
    CHECK(one(game::ability_rank_lines(" game-test:burst 0")) == "game-test:burst: rank 0 of 3");
    CHECK(game::ability_rank_of(112) == 0);
    CHECK(contains(one(game::ability_rank_lines(" game-test:burst x")), "the rank must be a whole number"));
    CHECK(contains(one(game::ability_rank_lines(" game-test:burst -1")), "the rank must be a whole number"));
    CHECK(contains(one(game::ability_rank_lines(" cubeworld:smash")), "not a defined mod ability"));
    load_ability_use_map("load_character");
    game::check_entries();
    CHECK(contains(one(game::ability_rank_lines(" game-test:burst")), "load_character: candidate, not verified"));
    load_ability_use_map(nullptr);
    game::check_entries();
}

TEST_CASE("game-api: particle_spawn queues an effect and the World step pushes it") {
    // (the in-game check is probe particle-types)
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT), server = m.on(KY_SIDE_SERVER);
    game::on_world_enter();
    step(&g.gc->world);
    // the entries' layouts are candidates in the loader's compiled layouts until they are raised: stand in for that
    game::force_primitive_for_test(game::Prim::particles, 1);
    REQUIRE(game::available(game::Prim::particles));
    game::clear_particles_for_test();

    KyubuParticle p = {};
    p.size = sizeof p;
    p.type = KY_PARTICLE_BOMB;
    p.pos[0] = 65536 * 10;
    p.pos[1] = -65536 * 3;
    p.pos[2] = 65536 * 2 + 5;
    p.accel[2] = 10.0f;
    p.color[0] = 0.6f;
    p.color[1] = 0.6f;
    p.color[2] = 1.0f;
    p.color[3] = 1.0f;
    p.scale = 0.5f;
    p.count = 8;
    p.spreading = 3.0f;

    // the server side is refused (the push is the client's), and nothing is queued
    const uint64_t seq = Log::get().sequence();
    CHECK(api->particle_spawn(server, &p) == KY_E_SIDE);
    CHECK(logged_lines(seq, "particle_spawn refused", "client-only") == 1);
    CHECK(game::queued_particles_for_test() == 0);

    // a field out of range is refused naming it, and nothing is queued
    struct Bad {
        void (*change)(KyubuParticle&);
        const char* why;
    };
    const Bad bad[] = {
        {[](KyubuParticle& b) { b.size = 8; }, "p->size is 8, below 72"},
        {[](KyubuParticle& b) { b.type = 5; }, "type is 5, above 4"},
        {[](KyubuParticle& b) { b.count = 0; }, "count is 0, outside 1 to 1000"},
        {[](KyubuParticle& b) { b.count = 1001; }, "count is 1001, outside 1 to 1000"},
        {[](KyubuParticle& b) { b.scale = 0.0f; }, "scale is 0, outside above 0 to 16"},
        {[](KyubuParticle& b) { b.scale = NAN; }, "accel, scale or spreading is not a finite number"},
        {[](KyubuParticle& b) { b.spreading = 65.0f; }, "spreading is 65, outside 0 to 64"},
        {[](KyubuParticle& b) { b.color[2] = 1.5f; }, "color[2] is outside 0 to 1"},
        {[](KyubuParticle& b) { b.accel[1] = INFINITY; }, "accel, scale or spreading is not a finite number"},
    };
    for (const Bad& b : bad) {
        KyubuParticle x = p;
        b.change(x);
        CHECK(api->particle_spawn(client, &x) == KY_E_INVALID_ARG);
        CHECK_MESSAGE(game::last_refusal() == b.why, game::last_refusal());
    }
    CHECK(api->particle_spawn(client, nullptr) == KY_E_INVALID_ARG);
    CHECK(game::queued_particles_for_test() == 0);

    // a good effect waits for a step, then lands on that step's output, in the output's particle list (+0x10), whole
    REQUIRE(api->particle_spawn(client, &p) == KY_OK);
    CHECK(game::queued_particles_for_test() == 1);
    std::vector<ParticlePush> pushes;
    g_particle_pushes = &pushes;
    cube_StepOutput out = {};
    auto volatile update = &game_test_world_update;
    update(&g.gc->world, nullptr, 20, &out, nullptr);
    g_particle_pushes = nullptr;
    REQUIRE(pushes.size() == 1);
    CHECK(pushes[0].list == (void*)((char*)&out + 0x10));
    CHECK(pushes[0].list == (void*)&out.particles);
    const cube_ParticleData& d = pushes[0].data;
    CHECK(d.pos.x == 65536 * 10);
    CHECK(d.pos.y == -65536 * 3);
    CHECK(d.pos.z == 65536 * 2 + 5);
    CHECK(d.accel[2] == 10.0f);
    CHECK(d.color[0] == 0.6f);
    CHECK(d.color[3] == 1.0f);
    CHECK(d.scale == 0.5f);
    CHECK(d.count == 8);
    CHECK(d.particle_type == KY_PARTICLE_BOMB);
    CHECK(d.spreading == 3.0f);
    CHECK(d.reserved == 0);
    CHECK(game::queued_particles_for_test() == 0);

    // nothing is pushed twice; a step with no output (the helper passes none) pushes nothing and keeps the effect for the next
    pushes.clear();
    g_particle_pushes = &pushes;
    update(&g.gc->world, nullptr, 20, &out, nullptr);
    CHECK(pushes.empty());
    REQUIRE(api->particle_spawn(client, &p) == KY_OK);
    step(&g.gc->world);
    CHECK(pushes.empty());
    CHECK(game::queued_particles_for_test() == 1);
    update(&g.gc->world, nullptr, 20, &out, nullptr);
    g_particle_pushes = nullptr;
    CHECK(pushes.size() == 1);
    CHECK(game::queued_particles_for_test() == 0);

    game::clear_particles_for_test();
    game::force_primitive_for_test(game::Prim::particles, -1);
}

namespace {

struct FakeParticleNode {
    void* next;
    void* prev;
    cube_Particle p;
};

// The controller's live particle list (GameController.particles), built by hand.
struct FakeParticles {
    struct Head {
        void* next;
        void* prev;
    } head;
    std::vector<std::unique_ptr<FakeParticleNode>> nodes;
    explicit FakeParticles(cube_GameController* gc) {
        head.next = head.prev = &head;
        gc->particles.head = (decltype(gc->particles.head))&head;
    }
    cube_Particle& add(float size) {
        auto n = std::make_unique<FakeParticleNode>();
        memset(n.get(), 0, sizeof *n);
        n->p.size = size;
        n->p.lifetime = 4000;
        n->next = head.next;   // at the front, as the game pushes
        n->prev = &head;
        if (head.next != &head) ((FakeParticleNode*)head.next)->prev = n.get();
        else head.prev = n.get();
        head.next = n.get();
        nodes.push_back(std::move(n));
        return nodes.back()->p;
    }
};

}  // namespace

TEST_CASE("game-api: particle_spawn's life and motion are written into the live particles") {
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT);
    game::on_world_enter();
    step(&g.gc->world);
    game::force_primitive_for_test(game::Prim::particles, 1);
    game::force_primitive_for_test(game::Prim::particle_steer, 1);
    game::clear_particles_for_test();
    FakeParticles list(g.gc);

    KyubuParticle p = {};
    p.size = sizeof p;
    p.type = KY_PARTICLE_NO_GRAVITY;
    p.color[3] = 1.0f;
    p.scale = 0.5f;
    p.count = 1;
    p.flags = KY_PARTICLE_COLLIDE | KY_PARTICLE_SEEK;
    p.life_ms = 1000;
    p.scale_end = 0.1f;
    p.drag = 2.0f;
    p.target[0] = 65536 * 10;
    p.seek_speed = 5.0f;
    p.seek_reach = 0.5f;

    // a bad member is refused naming it
    const struct { void (*change)(KyubuParticle&); const char* why; } bad[] = {
        {[](KyubuParticle& b) { b.flags = 4; }, "flags is 0x4: unknown bits"},
        {[](KyubuParticle& b) { b.life_ms = 60001; }, "life_ms is 60001, above 60000"},
        {[](KyubuParticle& b) { b.life_jitter_ms = 2000; }, "life_jitter_ms is 2000, above the life of 1000"},
        {[](KyubuParticle& b) { b.scale_end = 17.0f; }, "scale_end is outside 0 to 16"},
        {[](KyubuParticle& b) { b.drag = -1.0f; }, "drag is outside 0 to 64"},
        {[](KyubuParticle& b) { b.seek_speed = 0.0f; }, "seek_speed is outside above 0 to 256"},
        {[](KyubuParticle& b) { b.type = KY_PARTICLE_NO_ACCELERATION; }, "type 3 particles do not move: they cannot seek"},
    };
    for (const auto& b : bad) {
        KyubuParticle x = p;
        b.change(x);
        CHECK(api->particle_spawn(client, &x) == KY_E_INVALID_ARG);
        CHECK_MESSAGE(game::last_refusal() == b.why, game::last_refusal());
    }
    // an old caller's size stops at `spreading`: what follows is not read
    KyubuParticle old = p;
    old.size = 72;
    old.flags = 0xFFFF;
    CHECK(api->particle_spawn(client, &old) == KY_OK);
    game::clear_particles_for_test();

    REQUIRE(api->particle_spawn(client, &p) == KY_OK);
    std::vector<ParticlePush> pushes;
    g_particle_pushes = &pushes;
    cube_StepOutput out = {};
    auto volatile update = &game_test_world_update;
    update(&g.gc->world, nullptr, 20, &out, nullptr);
    g_particle_pushes = nullptr;
    REQUIRE(pushes.size() == 1);
    const float tagged = pushes[0].data.scale;
    CHECK(tagged != 0.5f);   // moved so that the live particles can be told apart
    CHECK(std::fabs(tagged - 0.5f) < 0.001f);

    cube_Particle& other = list.add(0.5f);   // the game's own, of the same nominal size
    cube_Particle& mine = list.add(tagged);
    mine.type = KY_PARTICLE_NO_GRAVITY;
    update(&g.gc->world, nullptr, 20, &out, nullptr);
    CHECK(game::followed_particles_for_test() == 1);
    CHECK(mine.lifetime == 1000);
    CHECK(mine.collides_with_blocks == 1);
    CHECK(mine.velocity[0] == doctest::Approx(5.0f));
    CHECK(mine.velocity[1] == doctest::Approx(0.0f));
    CHECK(other.lifetime == 4000);
    CHECK(other.velocity[0] == 0.0f);

    // half its life later the size is half way; it stays followed after its size changed
    mine.age = 500;
    update(&g.gc->world, nullptr, 20, &out, nullptr);
    CHECK(mine.size == doctest::Approx(tagged + (0.1f - tagged) * 0.5f));
    update(&g.gc->world, nullptr, 20, &out, nullptr);
    CHECK(game::followed_particles_for_test() == 1);
    // near the target it ends
    mine.position.x = 65536 * 10 - 6553;
    update(&g.gc->world, nullptr, 20, &out, nullptr);
    CHECK(mine.lifetime == 0);
    CHECK(mine.velocity[0] == 0.0f);

    // the game used the node for another particle: it is left alone
    mine.age = 0;
    mine.size = 0.25f;
    mine.lifetime = 4000;
    update(&g.gc->world, nullptr, 20, &out, nullptr);
    CHECK(game::followed_particles_for_test() == 0);
    CHECK(mine.lifetime == 4000);

    // without the steering primitive such an effect is refused, a plain one is not
    game::force_primitive_for_test(game::Prim::particle_steer, 0);
    CHECK(api->particle_spawn(client, &p) == KY_E_UNAVAILABLE);
    KyubuParticle plain = p;
    plain.size = 72;
    CHECK(api->particle_spawn(client, &plain) == KY_OK);

    game::clear_particles_for_test();
    game::force_primitive_for_test(game::Prim::particle_steer, -1);
    game::force_primitive_for_test(game::Prim::particles, -1);
}

TEST_CASE("game-api: sounds, options, camera and time of day") {
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT), server = m.on(KY_SIDE_SERVER);
    game::on_world_enter();
    step(&g.gc->world);
    const game::Prim prims[] = {game::Prim::sound, game::Prim::game_options, game::Prim::camera, game::Prim::world_time};
    for (game::Prim p : prims) game::force_primitive_for_test(p, 1);
    kyubu::claim_main_thread_for_test(true);
    SoundCalls calls;
    g_sound_calls = &calls;
    int engine = 0;
    g.gc->audio = &engine;
    g.gc->sound_volume = 50;
    g.gc->music_volume = 80;

    CHECK(api->sound_play(server, "a.wav", nullptr) == KY_E_SIDE);
    CHECK(api->sound_play(client, "", nullptr) == KY_E_INVALID_ARG);
    CHECK(calls.plays == 0);
    REQUIRE(api->sound_play(client, "a.wav", nullptr) == KY_OK);
    CHECK(calls.loaded.back() == "a.wav");
    CHECK(calls.handle == 7);
    CHECK(calls.volume == doctest::Approx(0.5f));   // the option, 50 of 100
    CHECK(calls.pitch == 1.0f);
    // a long name goes in the string's long form
    const char* const long_name = "a_name_longer_than_fifteen_bytes.wav";
    REQUIRE(api->sound_play(client, long_name, nullptr) == KY_OK);
    CHECK(calls.loaded.back() == long_name);
    CHECK(api->sound_play(client, "missing.wav", nullptr) == KY_E_NOT_FOUND);

    // half way to the range: half as loud
    KyubuSound s = {};
    s.size = sizeof s;
    s.flags = KY_SOUND_AT;
    s.pos[0] = 65536 * 20;
    s.volume = 1.0f;
    s.pitch = 1.5f;
    s.range = 40.0f;
    REQUIRE(api->sound_play(client, "a.wav", &s) == KY_OK);
    CHECK(calls.volume == doctest::Approx(0.25f));
    CHECK(calls.pitch == 1.5f);
    s.pitch = 3.0f;
    CHECK(api->sound_play(client, "a.wav", &s) == KY_E_INVALID_ARG);

    s.pitch = 1.0f;
    CHECK(api->sound_play_game(client, 11, &s) == KY_E_INVALID_ARG);   // a game sound keeps the game's range
    s.range = 0.0f;
    REQUIRE(api->sound_play_game(client, 11, &s) == KY_OK);
    CHECK(calls.game_id == 11);
    CHECK(calls.game_pos.x == 65536 * 20);
    CHECK(calls.volume == 1.0f);   // play_sound applies the option itself
    g.gc->camera_position.x = 123;
    REQUIRE(api->sound_play_game(client, 0, nullptr) == KY_OK);
    CHECK(calls.game_pos.x == 123);   // no place: at the camera
    CHECK(api->sound_play_game(client, 101, nullptr) == KY_E_INVALID_ARG);

    int32_t v = -1;
    REQUIRE(api->game_option_get(client, KY_OPTION_SOUND_VOLUME, &v) == KY_OK);
    CHECK(v == 50);
    REQUIRE(api->game_option_get(client, KY_OPTION_MUSIC_VOLUME, &v) == KY_OK);
    CHECK(v == 80);
    CHECK(api->game_option_get(client, 2, &v) == KY_E_INVALID_ARG);

    g.gc->camera_rotation[0] = 120.0f;   // the pitch the game starts with: looking down
    g.gc->camera_rotation[1] = 0.0f;
    g.gc->camera_rotation[2] = 0.0f;
    KyubuCamera cam = {};
    cam.size = sizeof cam;
    REQUIRE(api->camera_get(client, &cam) == KY_OK);
    CHECK(cam.eye[0] == 123);
    CHECK(cam.forward[0] == doctest::Approx(0.0f));
    CHECK(cam.forward[1] == doctest::Approx(-0.8660254f));
    CHECK(cam.forward[2] == doctest::Approx(-0.5f));

    g.gc->world.time = 43200000;
    int32_t ms = 0;
    REQUIRE(api->world_time_get(client, &ms) == KY_OK);
    CHECK(ms == 43200000);
    REQUIRE(api->world_time_set(client, 3600000) == KY_OK);
    CHECK(g.gc->world.time == 3600000);
    CHECK(api->world_time_set(client, -1) == KY_E_INVALID_ARG);
    CHECK(api->world_time_set(client, 86400001) == KY_E_INVALID_ARG);
    g.gc->world.joined = true;
    CHECK(api->world_time_set(client, 0) == KY_E_SIDE);
    CHECK(g.gc->world.time == 3600000);
    g.gc->world.joined = false;

    g_sound_calls = nullptr;
    for (game::Prim p : prims) game::force_primitive_for_test(p, -1);
    kyubu::claim_main_thread_for_test(false);
}

TEST_CASE("game-api: light_spawn, light_set and light_remove put a mod's lights into the frame's light vector") {
    // light-api/A light's life and fade, light-api/Lights end with their mod and the world (the in-game check is probe light-place)
    ClientGame g;
    TestMod m, other;
    other.mod.id = "game-test-other";
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT), server = m.on(KY_SIDE_SERVER), client2 = other.on(KY_SIDE_CLIENT);
    game::on_world_enter();
    step(&g.gc->world);
    game::force_primitive_for_test(game::Prim::lights, 1);
    REQUIRE(game::available(game::Prim::lights));
    game::lights_world_exit();
    game::set_light_clock_for_test(10000);

    KyubuLight l = {};
    l.size = sizeof l;
    l.pos[0] = 65536 * 10;
    l.pos[1] = -65536 * 3;
    l.pos[2] = 65536 * 2 + 5;
    l.radius = 20.0f;
    l.color[0] = 1.6f;
    l.color[1] = 0.8f;
    l.color[2] = 0.24f;
    uint32_t id = 0;

    // the server side is refused, and no light starts
    const uint64_t seq = Log::get().sequence();
    CHECK(api->light_spawn(server, &l, &id) == KY_E_SIDE);
    CHECK(logged_lines(seq, "light_spawn refused", "client-only") == 1);
    CHECK(game::light_count_for_test() == 0);

    // a field out of range is refused naming it
    struct Bad {
        void (*change)(KyubuLight&);
        const char* why;
    };
    const Bad bad[] = {
        {[](KyubuLight& b) { b.size = 8; }, "l->size is 8, below 56"},
        {[](KyubuLight& b) { b.flags = 1; }, "flags is 1, not 0"},
        {[](KyubuLight& b) { b.radius = 0.0f; }, "radius is 0, outside above 0 to 256"},
        {[](KyubuLight& b) { b.radius = 257.0f; }, "radius is 257, outside above 0 to 256"},
        {[](KyubuLight& b) { b.color[1] = -0.1f; }, "color[1] is outside 0 to 16"},
        {[](KyubuLight& b) { b.color[2] = INFINITY; }, "color[2] is outside 0 to 16"},
        {[](KyubuLight& b) { b.fade_ms = 10; }, "fade_ms is 10, above life_ms 0"},
    };
    for (const Bad& b : bad) {
        KyubuLight x = l;
        b.change(x);
        CHECK(api->light_spawn(client, &x, &id) == KY_E_INVALID_ARG);
        CHECK_MESSAGE(game::last_refusal() == b.why, game::last_refusal());
    }
    {
        KyubuLight x = l;
        x.radius = NAN;
        CHECK(api->light_spawn(client, &x, &id) == KY_E_INVALID_ARG);
    }
    CHECK(api->light_spawn(client, nullptr, &id) == KY_E_INVALID_ARG);
    CHECK(api->light_spawn(client, &l, nullptr) == KY_E_INVALID_ARG);
    CHECK(game::light_count_for_test() == 0);

    // a good light is pushed into the vector the render passes, whole, with the sort key 0 (first)
    REQUIRE(api->light_spawn(client, &l, &id) == KY_OK);
    CHECK(id >= 1);
    std::vector<LightPush> pushes;
    g_light_pushes = &pushes;
    int vector = 0;
    game::push_lights(&vector, 10000);
    REQUIRE(pushes.size() == 1);
    CHECK(pushes[0].vector == &vector);
    const cube_Light r = pushes[0].light;
    CHECK(r.pos.x == 65536 * 10);
    CHECK(r.pos.y == -65536 * 3);
    CHECK(r.pos.z == 65536 * 2 + 5);
    CHECK(r.radius == 20.0f);
    CHECK(r.color[0] == 1.6f);
    CHECK(r.color[2] == 0.24f);
    CHECK(r.distance_sq == 0.0f);
    game::push_lights(&vector, 10020);                  // again every frame
    CHECK(pushes.size() == 2);

    // light_set moves it; another mod can neither set nor remove it
    KyubuLight moved = l;
    moved.pos[0] = 65536 * 11;
    CHECK(api->light_set(client2, id, &moved) == KY_E_NOT_FOUND);
    CHECK(api->light_remove(client2, id) == KY_E_NOT_FOUND);
    REQUIRE(api->light_set(client, id, &moved) == KY_OK);
    pushes.clear();
    game::push_lights(&vector, 10040);
    REQUIRE(pushes.size() == 1);
    CHECK(pushes[0].light.pos.x == 65536 * 11);
    CHECK(api->light_set(client, id + 100, &moved) == KY_E_NOT_FOUND);
    REQUIRE(api->light_remove(client, id) == KY_OK);
    CHECK(api->light_remove(client, id) == KY_E_NOT_FOUND);
    CHECK(game::light_count_for_test() == 0);

    // a life: full, then fading over the last fade_ms, then gone
    KyubuLight timed = l;
    timed.life_ms = 1000;
    timed.fade_ms = 500;
    REQUIRE(api->light_spawn(client, &timed, &id) == KY_OK);
    pushes.clear();
    game::push_lights(&vector, 10400);
    game::push_lights(&vector, 10750);
    game::push_lights(&vector, 11000);
    REQUIRE(pushes.size() == 2);
    CHECK(pushes[0].light.color[0] == doctest::Approx(1.6f));
    CHECK(pushes[1].light.color[0] == doctest::Approx(0.8f));      // 250 of 500 ms of fade left
    CHECK(game::light_count_for_test() == 0);

    // at most KY_LIGHT_MAX alive
    for (uint32_t i = 0; i < KY_LIGHT_MAX; ++i) REQUIRE(api->light_spawn(client, &l, &id) == KY_OK);
    CHECK(api->light_spawn(client2, &l, &id) == KY_E_REFUSED);
    CHECK_MESSAGE(game::last_refusal() == "16 lights are alive already", game::last_refusal());

    // the lights of a mod that is no longer loaded go at the next frame; a reload drops the mod's; leaving the world ends all
    game::lights_world_exit();
    REQUIRE(api->light_spawn(client, &l, &id) == KY_OK);
    REQUIRE(api->light_spawn(client2, &l, &id) == KY_OK);
    other.mod.state = ModState::Faulted;
    pushes.clear();
    game::push_lights(&vector, 12000);
    CHECK(pushes.size() == 1);
    CHECK(game::light_count_for_test() == 1);
    game::lights_drop_mod("game-test");
    CHECK(game::light_count_for_test() == 0);
    other.mod.state = ModState::Loaded;
    REQUIRE(api->light_spawn(client, &l, &id) == KY_OK);
    game::on_world_exit();
    CHECK(game::light_count_for_test() == 0);
    g_light_pushes = nullptr;

    game::set_light_clock_for_test(0);
    game::force_primitive_for_test(game::Prim::lights, -1);
}

namespace {
struct DrawLog {
    int calls = 0, draws = 0, order_ok = 0, stage = 0;
    const KyubuDrawFrame* frame = nullptr;
    float last_opacity = -1, last_world_x = -1, last_tint0 = -1;
    float eye[3] = {0, 0, 0};
    int64_t origin[2] = {0, 0};
    int last_slot = -1;
    KyubuResult inside = KY_OK, bad_slot = KY_OK, empty_slot = KY_OK;
    const KyubuApi* api = nullptr;
    KyubuModHandle h = nullptr;
};
DrawLog g_dl;
int g_fake_model;
void* fake_get(int32_t slot) { g_dl.last_slot = slot; return slot == 5 ? nullptr : &g_fake_model; }
void fake_opacity(float o) { g_dl.last_opacity = o; g_dl.stage = 1; }
void fake_colour(const float* c) { g_dl.last_tint0 = c[0]; g_dl.order_ok += g_dl.stage == 1; g_dl.stage = 2; }
void fake_mats(const float* w, const float*, const float*) { g_dl.last_world_x = w[12]; g_dl.order_ok += g_dl.stage == 2; g_dl.stage = 3; }
void fake_draw(void*) { g_dl.order_ok += g_dl.stage == 3; g_dl.stage = 0; ++g_dl.draws; }
void KYUBU_CALL draw_cb(const KyubuDrawFrame* f, void* user) {
    DrawLog* d = static_cast<DrawLog*>(user);
    ++d->calls;
    d->frame = f;
    for (int i = 0; i < 3; ++i) d->eye[i] = f->eye[i];
    d->origin[0] = f->origin[0];
    d->origin[1] = f->origin[1];
    float w[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 7, 0, 0, 1};
    d->inside = d->api->render_model_draw(d->h, f, 3, w, 0.5f);
    d->bad_slot = d->api->render_model_draw(d->h, f, KY_MODEL_SLOT_MAX, w, 0.5f);
    d->empty_slot = d->api->render_model_draw(d->h, f, 5, w, 0.5f);
}
}  // namespace

TEST_CASE("game-api: render_draw_register calls a mod once a frame at the plant pass, and render_model_draw draws the game's way") {
    ClientGame g;
    TestMod m, other;
    other.mod.id = "game-test-other";
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT), server = m.on(KY_SIDE_SERVER), client2 = other.on(KY_SIDE_CLIENT);
    game::on_world_enter();
    step(&g.gc->world);
    game::force_primitive_for_test(game::Prim::render_draw, 1);
    REQUIRE(api->render_draw_register != nullptr);
    g_dl = DrawLog();
    g_dl.api = api;
    g_dl.h = client;
    const game::DrawFnsForTest fakes = {fake_get, fake_opacity, fake_colour, fake_mats, fake_draw};
    game::set_draw_fns_for_test(&fakes);

    KyubuId id = 0;
    CHECK(api->render_draw_register(server, draw_cb, &g_dl, &id) == KY_E_SIDE);
    CHECK(api->render_draw_register(client, nullptr, &g_dl, &id) == KY_E_INVALID_ARG);
    CHECK(api->render_draw_register(client, draw_cb, &g_dl, nullptr) == KY_E_INVALID_ARG);
    CHECK(game::draw_callback_count_for_test() == 0);

    const float view[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -3, -4, -5, 1};
    float proj[16] = {};
    proj[11] = 1.0f;
    const float tint[3] = {0.25f, 0.5f, 0.75f};
    game::run_draw_callbacks(0, view, proj, tint);   // nothing registered: nothing called
    CHECK(g_dl.calls == 0);

    REQUIRE(api->render_draw_register(client, draw_cb, &g_dl, &id) == KY_OK);
    CHECK(id != 0);
    CHECK(game::draw_callback_count_for_test() == 1);
    game::run_draw_callbacks(0, view, proj, tint);
    CHECK(g_dl.calls == 1);
    REQUIRE(g_dl.frame != nullptr);
    CHECK(g_dl.inside == KY_OK);
    CHECK(g_dl.bad_slot == KY_E_INVALID_ARG);
    CHECK(g_dl.empty_slot == KY_E_NOT_FOUND);
    CHECK(g_dl.draws == 1);
    CHECK(g_dl.order_ok == 3);   // opacity, colour, matrices, then the draw
    CHECK(g_dl.last_opacity == doctest::Approx(0.5f));
    CHECK(g_dl.last_world_x == doctest::Approx(7.0f));
    CHECK(g_dl.last_tint0 == doctest::Approx(0.25f));

    // a frame again: called again; outside a callback render_model_draw is refused
    game::run_draw_callbacks(0, view, proj, tint);
    CHECK(g_dl.calls == 2);

    // the eye of a turned camera: at (3, 4, 5), its x axis along world +y and its y axis along world -x
    const float turned[16] = {0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, -4, 3, -5, 1};
    game::run_draw_callbacks(0, turned, proj, tint);
    CHECK(g_dl.eye[0] == doctest::Approx(3.0f));
    CHECK(g_dl.eye[1] == doctest::Approx(4.0f));
    CHECK(g_dl.eye[2] == doctest::Approx(5.0f));

    // the frame carries the GameController's draw origin
    alignas(8) unsigned char fake_gc[0x1E8] = {};
    const int64_t draw_origin[2] = {-(int64_t(8400000) << 16), -(int64_t(8399744) << 16)};
    std::memcpy(fake_gc + 0x1D8, draw_origin, sizeof draw_origin);
    game::run_draw_callbacks(reinterpret_cast<uintptr_t>(fake_gc), view, proj, tint);
    CHECK(g_dl.origin[0] == draw_origin[0]);
    CHECK(g_dl.origin[1] == draw_origin[1]);

    float w[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    KyubuDrawFrame stale = {};
    stale.size = sizeof stale;
    CHECK(api->render_model_draw(client, &stale, 3, w, 1.0f) == KY_E_PHASE);

    // another mod's id is not found; the registry is full at KY_DRAW_CALLBACK_MAX
    CHECK(api->render_draw_unregister(client2, id) == KY_E_NOT_FOUND);
    KyubuId more = 0;
    for (uint32_t i = 1; i < KY_DRAW_CALLBACK_MAX; ++i) REQUIRE(api->render_draw_register(client, draw_cb, &g_dl, &more) == KY_OK);
    CHECK(api->render_draw_register(client2, draw_cb, &g_dl, &more) == KY_E_REFUSED);
    CHECK(game::draw_callback_count_for_test() == KY_DRAW_CALLBACK_MAX);

    // unregistered: not called again
    const int before = g_dl.calls;
    for (KyubuId i = id; i < id + KY_DRAW_CALLBACK_MAX; ++i) api->render_draw_unregister(client, i);
    CHECK(game::draw_callback_count_for_test() == 0);
    game::run_draw_callbacks(0, view, proj, tint);
    CHECK(g_dl.calls == before);

    // a mod that is no longer loaded loses its callbacks at the next frame
    REQUIRE(api->render_draw_register(client, draw_cb, &g_dl, &id) == KY_OK);
    m.mod.state = ModState::Disabled;
    game::run_draw_callbacks(0, view, proj, tint);
    CHECK(g_dl.calls == before);
    CHECK(game::draw_callback_count_for_test() == 0);
    m.mod.state = ModState::Loaded;

    game::set_draw_fns_for_test(nullptr);
    game::force_primitive_for_test(game::Prim::render_draw, -1);
}

namespace {
struct LookState {
    float opacity = -1, alpha = -1, shininess = 0;
    const float* lights = nullptr;
};
struct LookLog {
    LookState now, in_chunk, off_grid, plain;
    int draws = 0;
    KyubuResult ok = KY_E_INVALID_ARG, missing = KY_OK, short_look = KY_OK, bad_flag = KY_OK, bad_light = KY_OK, bad_shine = KY_OK;
    const KyubuApi* api = nullptr;
    KyubuModHandle h = nullptr;
};
LookLog g_ll;
int g_look_model;
void* look_get(int32_t) { return &g_look_model; }
void look_opacity(float o) { g_ll.now.opacity = o; }
void look_colour(const float* c) { g_ll.now.alpha = c[3]; }
void look_mats(const float*, const float*, const float*) {}
void look_draw(void*) { ++g_ll.draws; }
void look_shininess(float s) { g_ll.now.shininess = s; }
void look_lights(const float* positions, const float*) { g_ll.now.lights = positions; }
void KYUBU_CALL look_cb(const KyubuDrawFrame* f, void* user) {
    LookLog* l = static_cast<LookLog*>(user);
    const float w[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    KyubuModelLook look{};
    look.size = sizeof look;
    look.flags = KY_MODEL_LOOK_CHUNK_LIGHTS;
    look.opacity = 0.75f;
    look.block_light = 0.2f;
    look.shininess = 1.0f;
    look.light_block[0] = 40;   // chunk (1, 2)
    look.light_block[1] = 70;
    l->ok = l->api->render_model_draw_look(l->h, f, 3, w, &look);
    l->in_chunk = l->now;
    look.light_block[0] = 200;   // a chunk the grid does not hold: the frame's lights
    l->api->render_model_draw_look(l->h, f, 3, w, &look);
    l->off_grid = l->now;
    l->missing = l->api->render_model_draw_look(l->h, f, 3, w, nullptr);
    KyubuModelLook bad = look;
    bad.size = sizeof bad - 1;
    l->short_look = l->api->render_model_draw_look(l->h, f, 3, w, &bad);
    bad = look;
    bad.flags = 2;
    l->bad_flag = l->api->render_model_draw_look(l->h, f, 3, w, &bad);
    bad = look;
    bad.block_light = 1.5f;
    l->bad_light = l->api->render_model_draw_look(l->h, f, 3, w, &bad);
    bad = look;
    bad.shininess = -0.5f;
    l->bad_shine = l->api->render_model_draw_look(l->h, f, 3, w, &bad);
    look.light_block[0] = 40;
    l->api->render_model_draw_look(l->h, f, 3, w, &look);   // the chunk's lights again, for the end of the frame to put back
    l->api->render_model_draw(l->h, f, 3, w, 1.0f);
    l->plain = l->now;
    l->api->render_model_draw_look(l->h, f, 3, w, &look);
}
}  // namespace

TEST_CASE("game-api: render_model_draw_look lights a model as the terrain round it and puts the shader back") {
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT), server = m.on(KY_SIDE_SERVER);
    game::on_world_enter();
    step(&g.gc->world);
    game::force_primitive_for_test(game::Prim::render_draw, 1);
    REQUIRE(api->render_model_draw_look != nullptr);
    g_ll = LookLog();
    g_ll.api = api;
    g_ll.h = client;
    const game::DrawFnsForTest fakes = {look_get, look_opacity, look_colour, look_mats, look_draw, look_shininess, look_lights};
    game::set_draw_fns_for_test(&fakes);

    // a grid of 2 x 2 chunks; block (40, 70) is chunk (1, 2), in slot (2 % 2) * 2 + 1 % 2 = 1
    alignas(8) static unsigned char chunks[0x268 * 4];
    std::memset(chunks, 0xFF, sizeof chunks);
    const int32_t chunk_pos[2] = {1, 2};
    std::memcpy(chunks + 0x268 + 0x18, chunk_pos, sizeof chunk_pos);
    alignas(8) unsigned char fake_gc[0x2E8] = {};
    const int32_t side = 2;
    const uintptr_t chunks_at = reinterpret_cast<uintptr_t>(chunks);
    std::memcpy(fake_gc + 0x2DC, &side, sizeof side);
    std::memcpy(fake_gc + 0x2E0, &chunks_at, sizeof chunks_at);

    const float view[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    float proj[16] = {};
    proj[11] = 1.0f;
    const float tint[4] = {1.0f, 1.0f, 1.0f, 0.5f};
    const float frame_pos[16 * 4] = {};
    const float frame_colour[16 * 3] = {};
    KyubuId id = 0;
    CHECK(api->render_draw_register(server, look_cb, &g_ll, &id) == KY_E_SIDE);
    REQUIRE(api->render_draw_register(client, look_cb, &g_ll, &id) == KY_OK);
    game::run_draw_callbacks(reinterpret_cast<uintptr_t>(fake_gc), view, proj, tint, frame_pos, frame_colour);

    CHECK(g_ll.ok == KY_OK);
    CHECK(g_ll.in_chunk.opacity == doctest::Approx(0.75f));
    CHECK(g_ll.in_chunk.alpha == doctest::Approx(0.1f));   // the frame's daylight 0.5 times the block's light 0.2
    CHECK(g_ll.in_chunk.shininess == doctest::Approx(1.0f));
    CHECK(g_ll.in_chunk.lights == reinterpret_cast<const float*>(chunks + 0x268 + 0x78));
    CHECK(g_ll.off_grid.lights == frame_pos);
    CHECK(g_ll.missing == KY_E_INVALID_ARG);
    CHECK(g_ll.short_look == KY_E_INVALID_ARG);
    CHECK(g_ll.bad_flag == KY_E_INVALID_ARG);
    CHECK(g_ll.bad_light == KY_E_INVALID_ARG);
    CHECK(g_ll.bad_shine == KY_E_INVALID_ARG);
    CHECK(g_ll.draws == 5);

    // a plain draw after a look draw has the frame's state
    CHECK(g_ll.plain.shininess == doctest::Approx(0.0f));
    CHECK(g_ll.plain.lights == frame_pos);
    CHECK(g_ll.plain.alpha == doctest::Approx(0.5f));
    // and so does what the game draws after the callbacks
    CHECK(g_ll.now.shininess == doctest::Approx(0.0f));
    CHECK(g_ll.now.lights == frame_pos);
    CHECK(g_ll.now.opacity == doctest::Approx(1.0f));
    CHECK(g_ll.now.alpha == doctest::Approx(0.5f));

    KyubuModelLook outside{};
    outside.size = sizeof outside;
    const float w[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    KyubuDrawFrame stale = {};
    stale.size = sizeof stale;
    CHECK(api->render_model_draw_look(client, &stale, 3, w, &outside) == KY_E_PHASE);

    CHECK(api->render_draw_unregister(client, id) == KY_OK);
    game::set_draw_fns_for_test(nullptr);
    game::force_primitive_for_test(game::Prim::render_draw, -1);
}

TEST_CASE("game-api: creature_set_flags, and the hit sites obey unstoppable and invulnerable") {
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT), server = m.on(KY_SIDE_SERVER);
    game::on_world_enter();
    step(&g.gc->world);
    game::force_primitive_for_test(game::Prim::creature_flags, 1);
    game::creature_flags_world_exit();
    REQUIRE(api->creature_set_flags != nullptr);

    cube_Creature* boss = g.fake.creatures[1];   // the server side owns it; the client side owns the player (creatures[0])
    cube_Creature* other = g.fake.creatures[0];
    KyubuCreature h = 0;
    REQUIRE(api->creature_find(server, (int64_t)boss->id, &h) == KY_OK);

    // setting, reading back, clearing; a bit that is not defined is refused; the other side may not flag it
    CHECK(api->creature_set_flags(server, h, KY_CREATURE_UNSTOPPABLE | KY_CREATURE_INVULNERABLE) == KY_OK);
    KyubuCreatureInfo info = {};
    info.size = sizeof info;
    REQUIRE(api->creature_get(server, h, &info) == KY_OK);
    CHECK(info.flags == 3u);
    CHECK(api->creature_set_flags(server, h, 128) == KY_E_INVALID_ARG);
    CHECK(game::creature_flags_of(boss->id) == 3u);
    KyubuCreature hc = 0;
    REQUIRE(api->creature_find(client, (int64_t)boss->id, &hc) == KY_OK);
    CHECK(api->creature_set_flags(client, hc, 0) == KY_E_SIDE);
    CHECK(game::creature_flags_of(boss->id) == 3u);
    CHECK(api->creature_set_flags(server, h, 0) == KY_OK);
    CHECK(game::creature_flags_of(boss->id) == 0u);
    CHECK(api->creature_set_flags(server, h, KY_CREATURE_UNSTOPPABLE) == KY_OK);
    // the client side's copy of a server-side creature may be held invulnerable (no damage number there), and nothing else of it may change
    CHECK(api->creature_set_flags(client, hc, KY_CREATURE_UNSTOPPABLE | KY_CREATURE_INVULNERABLE) == KY_OK);
    CHECK(game::creature_flags_of(boss->id) == 3u);
    CHECK(api->creature_set_flags(client, hc, KY_CREATURE_INVULNERABLE) == KY_E_SIDE);   // would drop the server side's unstoppable
    CHECK(game::creature_flags_of(boss->id) == 3u);
    CHECK(api->creature_set_flags(client, hc, KY_CREATURE_UNSTOPPABLE) == KY_OK);
    CHECK(game::creature_flags_of(boss->id) == 1u);

    auto at = [](cube_Creature* c) { return (uint32_t)(uintptr_t)c; };

    // unstoppable: the push, the velocity reset, the slow and the stun are neutralised; a creature without the flag is not touched
    boss->data.extra_vel = {1.0f, 2.0f, 3.0f};
    other->data.extra_vel = {4.0f, 5.0f, 6.0f};
    KyubuCpuContext ctx = {};
    for (int i = 5; i < 8; ++i) ctx.xmm[i].f32[0] = 9.0f;
    ctx.esi = at(boss);
    game::flags_on_push_site(&ctx);
    CHECK(ctx.xmm[5].f32[0] == 1.0f);
    CHECK(ctx.xmm[6].f32[0] == 2.0f);
    CHECK(ctx.xmm[7].f32[0] == 3.0f);
    for (int i = 5; i < 8; ++i) ctx.xmm[i].f32[0] = 9.0f;
    ctx.esi = at(other);
    game::flags_on_push_site(&ctx);
    CHECK(ctx.xmm[5].f32[0] == 9.0f);

    boss->data.velocity = {0.5f, 0.6f, 0.7f};
    ctx.esi = at(boss);
    game::flags_on_velocity_site(&ctx);
    boss->data.velocity = {0.0f, 0.0f, 0.0f};   // what the game's reset does
    game::flags_on_velocity_end_site(&ctx);
    CHECK(boss->data.velocity.x == 0.5f);
    CHECK(boss->data.velocity.y == 0.6f);
    CHECK(boss->data.velocity.z == 0.7f);
    other->data.velocity = {0.0f, 0.0f, 0.0f};
    ctx.esi = at(other);
    game::flags_on_velocity_site(&ctx);
    game::flags_on_velocity_end_site(&ctx);
    CHECK(other->data.velocity.x == 0.0f);   // nothing was saved for it

    boss->data.slowed_time = 5;
    ctx.esi = at(boss);
    ctx.ecx = 3000;
    game::flags_on_slow_site(&ctx);
    CHECK(ctx.ecx == 5u);
    boss->data.stun_time = -7;
    ctx.ecx = 3000;
    game::flags_on_stun_site(&ctx);
    CHECK((int32_t)ctx.ecx == -7);
    boss->data.stun_time = 400;   // a stun from somewhere else is ended at the next hit
    ctx.ecx = 3000;
    game::flags_on_stun_site(&ctx);
    CHECK(ctx.ecx == 0u);
    other->data.stun_time = -1;
    ctx.esi = at(other);
    ctx.ecx = 3000;
    game::flags_on_stun_site(&ctx);
    CHECK(ctx.ecx == 3000u);

    // invulnerable: a hit on it does no damage at the list site and at the damage site; a heal and another creature's hit stay
    CHECK(api->creature_set_flags(server, h, KY_CREATURE_INVULNERABLE) == KY_OK);
    cube_Hit hit = {};
    hit.target_id = boss->id;
    hit.damage = 12.5f;
    ctx = {};
    ctx.esp = (uint32_t)(uintptr_t)&hit - 0xC4;
    game::flags_on_list_site(&ctx);
    CHECK(hit.damage == 0.0f);
    hit.damage = -8.0f;
    game::flags_on_list_site(&ctx);
    CHECK(hit.damage == -8.0f);
    hit.target_id = other->id;
    hit.damage = 12.5f;
    game::flags_on_list_site(&ctx);
    CHECK(hit.damage == 12.5f);
    ctx = {};
    ctx.ebx = (uint32_t)(uintptr_t)&hit;
    ctx.esi = at(other);
    game::flags_on_damage_site(&ctx);
    CHECK(hit.damage == 12.5f);
    ctx.esi = at(boss);
    game::flags_on_damage_site(&ctx);
    CHECK(hit.damage == 0.0f);
    // invulnerable alone does not stop the push
    boss->data.extra_vel = {1.0f, 2.0f, 3.0f};
    ctx.esi = at(boss);
    for (int i = 5; i < 8; ++i) ctx.xmm[i].f32[0] = 9.0f;
    game::flags_on_push_site(&ctx);
    CHECK(ctx.xmm[5].f32[0] == 9.0f);

    // the flags end with the creature and with the world
    game::on_creature_destroyed(boss);
    CHECK(game::creature_flags_of(boss->id) == 0u);
    game::creature_flags_set(other->id, 3);
    game::on_world_exit();
    CHECK(game::creature_flags_of(other->id) == 0u);
    game::force_primitive_for_test(game::Prim::creature_flags, -1);
}

TEST_CASE("game-api: KY_CREATURE_ROOTED holds a creature at the AI tick and the move step; creature_state_get and _set") {
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT), server = m.on(KY_SIDE_SERVER);
    game::on_world_enter();
    step(&g.gc->world);
    game::force_primitive_for_test(game::Prim::creature_root, 1);
    game::force_primitive_for_test(game::Prim::creature_state, 1);
    game::force_primitive_for_test(game::Prim::creature_flags, 0);   // creature_flags off: only the root bit can be set
    game::creature_flags_world_exit();
    REQUIRE(api->creature_state_get != nullptr);
    REQUIRE(api->creature_state_set != nullptr);

    cube_Creature* mob = g.fake.creatures[1];
    cube_Creature* other = g.fake.creatures[0];
    KyubuCreature h = 0;
    REQUIRE(api->creature_find(server, (int64_t)mob->id, &h) == KY_OK);
    CHECK(api->creature_set_flags(server, h, KY_CREATURE_ROOTED) == KY_OK);
    CHECK(game::creature_flags_of(mob->id) == (uint32_t)KY_CREATURE_ROOTED);
    CHECK(api->creature_set_flags(server, h, KY_CREATURE_ROOTED | KY_CREATURE_UNSTOPPABLE) == KY_E_UNAVAILABLE);
    CHECK(api->creature_set_flags(server, h, 128) == KY_E_INVALID_ARG);
    KyubuCreatureInfo info = {};
    info.size = sizeof info;
    REQUIRE(api->creature_get(server, h, &info) == KY_OK);
    CHECK(info.flags == (uint32_t)KY_CREATURE_ROOTED);

    // the frame both sites read: the creature at [EBP-0x2B14], the step at EBP-0x1C
    alignas(16) static uint8_t stack[0x3000];
    uint8_t* ebp = stack + sizeof stack - 16;
    uint32_t* slot = (uint32_t*)(ebp - 0x2B14);
    float* stepv = (float*)(ebp - 0x1C);
    KyubuCpuContext ctx = {};
    ctx.ebp = (uint32_t)(uintptr_t)ebp;

    // the AI tick: a rooted creature's behaviour timer and mode go to 0; another's are untouched
    mob->behavior_time = 40;
    mob->data.current_mode = 21;
    mob->data.mode_start_time = 300;
    *slot = (uint32_t)(uintptr_t)mob;
    game::root_on_ai_site(&ctx);
    CHECK(mob->behavior_time == 0);
    CHECK(mob->data.current_mode == 0);
    CHECK(mob->data.mode_start_time == 0u);
    other->behavior_time = 40;
    other->data.current_mode = 21;
    *slot = (uint32_t)(uintptr_t)other;
    game::root_on_ai_site(&ctx);
    CHECK(other->behavior_time == 40);
    CHECK(other->data.current_mode == 21);

    // the move step: no x, y move and no rise; a fall stays; the push, the x, y velocity and the knockback are zeroed
    mob->data.velocity = {3.0f, 4.0f, -5.0f};
    mob->data.accel = {1.0f, 1.0f, 1.0f};
    mob->data.extra_vel = {6.0f, 7.0f, 8.0f};
    stepv[0] = 0.5f; stepv[1] = 0.25f; stepv[2] = -0.125f;
    *slot = (uint32_t)(uintptr_t)mob;
    game::root_on_move_site(&ctx);
    CHECK(stepv[0] == 0.0f);
    CHECK(stepv[1] == 0.0f);
    CHECK(stepv[2] == -0.125f);
    CHECK(mob->data.velocity.x == 0.0f);
    CHECK(mob->data.velocity.y == 0.0f);
    CHECK(mob->data.velocity.z == -5.0f);
    CHECK(mob->data.accel.x == 0.0f);
    CHECK(mob->data.extra_vel.x == 0.0f);
    CHECK(mob->data.extra_vel.z == 0.0f);
    stepv[2] = 0.5f;
    mob->data.velocity.z = 2.0f;
    game::root_on_move_site(&ctx);
    CHECK(stepv[2] == 0.0f);
    CHECK(mob->data.velocity.z == 0.0f);
    other->data.extra_vel = {6.0f, 7.0f, 8.0f};
    stepv[0] = 0.5f;
    *slot = (uint32_t)(uintptr_t)other;
    game::root_on_move_site(&ctx);
    CHECK(stepv[0] == 0.5f);
    CHECK(other->data.extra_vel.x == 6.0f);

    // cleared: the creature moves again
    CHECK(api->creature_set_flags(server, h, 0) == KY_OK);
    CHECK(game::creature_flags_of(mob->id) == 0u);
    *slot = (uint32_t)(uintptr_t)mob;
    mob->behavior_time = 40;
    game::root_on_ai_site(&ctx);
    CHECK(mob->behavior_time == 40);

    // creature_state_get reads every field; _set writes only what `fields` names, for a creature the side owns
    mob->data.pos = {65536 * 10, 65536 * 20, 65536 * 30};
    mob->data.velocity = {1.0f, 2.0f, 3.0f};
    mob->data.extra_vel = {4.0f, 5.0f, 6.0f};
    mob->data.current_mode = 7;
    mob->data.mode_start_time = 120;
    mob->data.stun_time = -3000;
    mob->data.slowed_time = 50;
    mob->data.charged_mp = 0.75f;
    mob->data.ray_hit = {7.0f, 8.0f, 9.0f};
    mob->data.appearance.scale = {0.8f, 0.9f, 1.8f};
    KyubuCreatureState s = {};
    s.size = sizeof s;
    REQUIRE(api->creature_state_get(server, h, &s) == KY_OK);
    CHECK(s.box[0] == 0.8f);
    CHECK(s.box[2] == 1.8f);
    {   // a 10.3 caller's struct ends at `aim`: it is read, `box` is left alone
        KyubuCreatureState old = {};
        old.size = (uint32_t)offsetof(KyubuCreatureState, box);
        old.box[2] = -1.0f;
        CHECK(api->creature_state_get(server, h, &old) == KY_OK);
        CHECK(old.aim[2] == 9.0f);
        CHECK(old.box[2] == -1.0f);
    }
    CHECK(s.fields == (uint32_t)KY_STATE_ALL);
    CHECK(s.pos[1] == 65536 * 20);
    CHECK(s.velocity[2] == 3.0f);
    CHECK(s.knock[0] == 4.0f);
    CHECK(s.mode == 7u);
    CHECK(s.mode_ms == 120);
    CHECK(s.stun_ms == -3000);
    CHECK(s.slowed_ms == 50);
    CHECK(s.charge == 0.75f);
    CHECK(s.aim[2] == 9.0f);
    KyubuCreatureState w = {};
    w.size = sizeof w;
    w.fields = KY_STATE_KNOCK | KY_STATE_STUN | KY_STATE_MODE;
    w.knock[0] = 1.5f;
    w.stun_ms = 400;
    w.mode = 0;
    w.velocity[0] = 99.0f;   // not named in fields: not written
    REQUIRE(api->creature_state_set(server, h, &w) == KY_OK);
    CHECK(mob->data.extra_vel.x == 1.5f);
    CHECK(mob->data.stun_time == 400);
    CHECK(mob->data.current_mode == 0);
    CHECK(mob->data.velocity.x == 1.0f);
    CHECK(mob->data.charged_mp == 0.75f);
    w.fields = 1u << 20;
    CHECK(api->creature_state_set(server, h, &w) == KY_E_INVALID_ARG);
    w.fields = KY_STATE_VELOCITY;
    w.velocity[0] = std::numeric_limits<float>::infinity();
    CHECK(api->creature_state_set(server, h, &w) == KY_E_INVALID_ARG);
    w.fields = KY_STATE_MODE;
    w.mode = 300;
    CHECK(api->creature_state_set(server, h, &w) == KY_E_INVALID_ARG);
    w.size = 8;
    CHECK(api->creature_state_set(server, h, &w) == KY_E_INVALID_ARG);
    CHECK(api->creature_state_get(server, h, nullptr) == KY_E_INVALID_ARG);
    KyubuCreature hc = 0;
    REQUIRE(api->creature_find(client, (int64_t)mob->id, &hc) == KY_OK);
    w = {};
    w.size = sizeof w;
    w.fields = KY_STATE_STUN;
    CHECK(api->creature_state_set(client, hc, &w) == KY_E_SIDE);
    CHECK(api->creature_state_get(client, hc, &s) == KY_OK);   // reading any creature is allowed

    game::creature_flags_world_exit();
    game::force_primitive_for_test(game::Prim::creature_flags, -1);
    game::force_primitive_for_test(game::Prim::creature_root, -1);
    game::force_primitive_for_test(game::Prim::creature_state, -1);
}

namespace {

// A World with one loaded zone, zone (zx, zy), whose columns are 4 blocks tall from base_z 10 except column (3, 5) of the zone,
// which runs from z -2 to z 1 with an air block at z 0 and an interior air block at z -1.
struct TerrainRig {
    cube_World* w = alloc_zeroed<cube_World>();
    cube_Region* region = alloc_zeroed<cube_Region>();
    cube_Zone* zone = alloc_zeroed<cube_Zone>();
    cube_Field* fields = (cube_Field*)VirtualAlloc(nullptr, sizeof(cube_Field) * 65536, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    cube_Block tall[4] = {};
    cube_Block low[4] = {};
    static constexpr int32_t zx = 32800, zy = 32770;   // region (512, 512), slot (32, 2)
    TerrainRig() {
        w->regions[(zx / 64) * 1024 + zy / 64] = region;
        region->zones[(zx % 64) * 64 + zy % 64] = zone;
        zone->fields = fields;
        for (int i = 0; i < 4; ++i) {
            tall[i].color[0] = (uint8_t)(10 + i);
            tall[i].type = (uint8_t)(4 + i);
        }
        for (int i = 0; i < 65536; ++i) {
            fields[i].base_z = 10;
            fields[i].blocks = tall;
            fields[i].size = 4;
        }
        low[0].type = 1;      // z -2: solid
        low[1].type = 0x40;   // z -1: air inside a building
        low[2].type = 0;      // z 0: air
        low[3].type = 5;      // z 1: ground
        cube_Field& f = fields[5 * 256 + 3];
        f.base_z = -2;
        f.blocks = low;
    }
    ~TerrainRig() {
        VirtualFree(fields, 0, MEM_RELEASE);
        VirtualFree(zone, 0, MEM_RELEASE);
        VirtualFree(region, 0, MEM_RELEASE);
        VirtualFree(w, 0, MEM_RELEASE);
    }
    int32_t bx(int32_t col) const { return zx * 256 + col; }
    int32_t by(int32_t row) const { return zy * 256 + row; }
};

}  // namespace

TEST_CASE("game-api: world_block walks the World, region, zone and column") {
    TerrainRig t;
    KyubuBlock b = {};
    // inside a column: the stored block
    REQUIRE(game::terrain_block(t.w, t.bx(0), t.by(0), 12, &b) == KY_OK);
    CHECK(b.type == 6);
    CHECK(b.color[0] == 12);
    // under the column: the game's solid block; above it: air, and water at z 0 and below
    REQUIRE(game::terrain_block(t.w, t.bx(255), t.by(255), 9, &b) == KY_OK);
    CHECK(b.type == 1);
    CHECK(b.color[0] == 200);
    REQUIRE(game::terrain_block(t.w, t.bx(1), t.by(1), 14, &b) == KY_OK);
    CHECK(b.type == 0);
    CHECK(b.color[2] == 255);
    // the low column (3, 5): a stored air block at z 0 reads as water, an interior one stays air, z 1 is the stored ground
    REQUIRE(game::terrain_block(t.w, t.bx(3), t.by(5), 0, &b) == KY_OK);
    CHECK(b.type == 2);
    REQUIRE(game::terrain_block(t.w, t.bx(3), t.by(5), -1, &b) == KY_OK);
    CHECK(b.type == 0x40);
    REQUIRE(game::terrain_block(t.w, t.bx(3), t.by(5), 1, &b) == KY_OK);
    CHECK(b.type == 5);
    REQUIRE(game::terrain_block(t.w, t.bx(3), t.by(5), 2, &b) == KY_OK);
    CHECK(b.type == 0);   // above, at z 1 and up: air
    // x and y are not swapped: column (5, 3) is a tall one
    REQUIRE(game::terrain_block(t.w, t.bx(5), t.by(3), 1, &b) == KY_OK);
    CHECK(b.type == 1);   // under base_z 10
    // unknown, never air: the next zone in x and in y, another region, out of range
    CHECK(game::terrain_block(t.w, t.bx(256), t.by(0), 12, &b) == KY_E_NOT_FOUND);
    CHECK(game::terrain_block(t.w, t.bx(0), t.by(256), 12, &b) == KY_E_NOT_FOUND);
    CHECK(game::terrain_block(t.w, t.bx(0) - 64 * 256, t.by(0), 12, &b) == KY_E_NOT_FOUND);
    CHECK(game::terrain_block(t.w, -1, t.by(0), 12, &b) == KY_E_NOT_FOUND);
    CHECK(game::terrain_block(t.w, 0x1000000, t.by(0), 12, &b) == KY_E_NOT_FOUND);
    // a zone with no columns yet
    t.zone->fields = nullptr;
    CHECK(game::terrain_block(t.w, t.bx(0), t.by(0), 12, &b) == KY_E_NOT_FOUND);
}

TEST_CASE("game-api: world_block through the API on both sides") {
    AbilityApiRig r;
    const KyubuApi* api = api_table();
    KyubuBlock b = {};
    std::string why;
    CHECK_MESSAGE(game::available(game::Prim::terrain, &why), why);
    CHECK(api->world_block(r.on_client(), 100, 100, 0, &b) == KY_E_NOT_FOUND);   // the fake World has no region
    CHECK(api->world_block(r.on_server(), 100, 100, 0, &b) == KY_E_NOT_FOUND);
    CHECK(api->world_block(r.on_client(), 100, 100, 0, nullptr) == KY_E_INVALID_ARG);
}

namespace {
// Model props: a fake model of 20 x 10 x 5 voxels (its size at Model + 0x44), and what each fake draw was given.
struct PropDrawLog {
    int draws = 0;
    float alpha = -1;                 // the colour's alpha: tint[3] times the block light
    float opacity = -1, shininess = 0;
    float drawn_alpha = -1, drawn_opacity = -1, drawn_shininess = -1;   // as the last draw had them (the frame's end puts them back)
    std::vector<std::array<float, 16>> worlds;
};
PropDrawLog g_pl;
alignas(4) unsigned char g_prop_model[0x50];
void* prop_get(int32_t) { return g_prop_model; }
void prop_opacity(float o) { g_pl.opacity = o; }
void prop_colour(const float* c) { g_pl.alpha = c[3]; }
void prop_mats(const float* w, const float*, const float*) {
    std::array<float, 16> a;
    std::copy(w, w + 16, a.begin());
    g_pl.worlds.push_back(a);
}
void prop_draw(void*) {
    ++g_pl.draws;
    g_pl.drawn_alpha = g_pl.alpha;
    g_pl.drawn_opacity = g_pl.opacity;
    g_pl.drawn_shininess = g_pl.shininess;
}
void prop_shininess(float s) { g_pl.shininess = s; }

KyubuModelProp prop_at(const char* model, double x, double y, double z) {
    KyubuModelProp p = {};
    p.size = sizeof p;
    p.model = model;
    p.pos[0] = int64_t(x * 65536.0);
    p.pos[1] = int64_t(y * 65536.0);
    p.pos[2] = int64_t(z * 65536.0);
    p.scale = 0.1f;
    p.opacity = 1.0f;
    return p;
}

// The client game with kyubu:models holding game-test:box and game-test-other:box, the props drawn by fakes, and a frame whose
// camera stands at block (100, 200, 30) of the draw space looking along +x (draw origin 0).
struct PropRig {
    ClientGame g;
    TestMod m, other;
    const KyubuApi* api = api_table();
    KyubuModHandle client, server, client2;
    Registries::State saved;
    alignas(8) unsigned char gc[0x300] = {};
    float view[16] = {0, 0, 1, 0, 1, 0, 0, 0, 0, 1, 0, 0, -200, -30, -100, 1};   // eye (100, 200, 30), forward +x
    float proj[16] = {};
    float tint[4] = {1, 1, 1, 0.5f};
    PropRig() {
        other.mod.id = "game-test-other";
        client = m.on(KY_SIDE_CLIENT);
        server = m.on(KY_SIDE_SERVER);
        client2 = other.on(KY_SIDE_CLIENT);
        saved = Registries::get().swap_for_tests({});
        Registries::get().init_builtin();
        Registries::get().add("game-test", "kyubu:models", "game-test:box", "box.cub", 7, nullptr);
        Registries::get().add("game-test-other", "kyubu:models", "game-test-other:box", "box.cub", 7, nullptr);
        Registries::get().add("fx_model_props", "kyubu:models", "fx_model_props:box", "box.cub", 7, nullptr);
        Registries::get().freeze([](const std::string&) { return 0; });
        game::on_world_enter();
        step(&g.gc->world);
        game::force_primitive_for_test(game::Prim::render_draw, 1);
        game::force_primitive_for_test(game::Prim::model_props, 1);
        game::force_primitive_for_test(game::Prim::terrain, 1);
        static const game::DrawFnsForTest fakes = {prop_get, prop_opacity, prop_colour, prop_mats, prop_draw, prop_shininess, nullptr};
        game::set_draw_fns_for_test(&fakes);
        const int32_t size[3] = {20, 10, 5};
        std::memcpy(g_prop_model + 0x44, size, sizeof size);
        proj[11] = 1.0f;
        g_pl = PropDrawLog();
        game::model_props_reset_log_for_test();
    }
    ~PropRig() {
        game::model_props_world_exit();
        game::set_draw_fns_for_test(nullptr);
        game::force_primitive_for_test(game::Prim::render_draw, -1);
        game::force_primitive_for_test(game::Prim::model_props, -1);
        game::force_primitive_for_test(game::Prim::terrain, -1);
        game::on_world_exit();
        Registries::get().swap_for_tests(std::move(saved));
    }
    int frame() {
        g_pl.draws = 0;
        g_pl.worlds.clear();
        game::run_draw_callbacks(reinterpret_cast<uintptr_t>(gc), view, proj, tint);
        return g_pl.draws;
    }
};
}  // namespace

TEST_CASE("model props: prop_group_set keeps a mod's groups, checks them, and the loader draws them with no callback of a mod") {
    PropRig r;
    const KyubuApi* api = r.api;
    REQUIRE(api->prop_group_set != nullptr);
    std::vector<KyubuModelProp> props;
    for (int i = 0; i < 40; ++i) props.push_back(prop_at("game-test:box", 110 + i % 8, 200 + i / 8, 30));

    // the server side keeps nothing
    CHECK(api->prop_group_set(r.server, 7, props.data(), 40, nullptr) == KY_E_SIDE);
    CHECK(game::model_prop_count_for_test() == 0);

    // a zone's coins: 40, then 12 under the same key
    REQUIRE(api->prop_group_set(r.client, 7, props.data(), 40, nullptr) == KY_OK);
    CHECK(game::model_prop_count_for_test() == 40);
    CHECK(r.frame() == 40);
    REQUIRE(api->prop_group_set(r.client, 7, props.data(), 12, nullptr) == KY_OK);
    CHECK(game::model_prop_count_for_test() == 12);
    CHECK(r.frame() == 12);
    CHECK(game::draw_callback_count_for_test() == 0);   // the loader draws them from its own place: no slot taken

    // a key is per mod
    REQUIRE(api->prop_group_set(r.client2, 7, std::vector<KyubuModelProp>(3, prop_at("game-test-other:box", 120, 200, 30)).data(), 3,
                                nullptr) == KY_OK);
    CHECK(game::model_prop_count_for_test() == 15);
    CHECK(r.frame() == 15);

    // one bad prop: refused with its index and field, the old group still drawn
    std::vector<KyubuModelProp> bad(props.begin(), props.begin() + 10);
    bad[4].scale = 0.0f;
    CHECK(api->prop_group_set(r.client, 7, bad.data(), 10, nullptr) == KY_E_INVALID_ARG);
    CHECK(game::last_refusal() == "prop 4: scale is 0");
    CHECK(r.frame() == 15);
    bad[4] = props[4];
    bad[2].opacity = 1.5f;
    CHECK(api->prop_group_set(r.client, 7, bad.data(), 10, nullptr) == KY_E_INVALID_ARG);
    bad[2] = props[2];
    bad[3].flags = 0x80;
    CHECK(api->prop_group_set(r.client, 7, bad.data(), 10, nullptr) == KY_E_INVALID_ARG);
    bad[3] = props[3];
    bad[5].yaw = std::nanf("");
    CHECK(api->prop_group_set(r.client, 7, bad.data(), 10, nullptr) == KY_E_INVALID_ARG);
    bad[5] = props[5];
    bad[6].size = 8;
    CHECK(api->prop_group_set(r.client, 7, bad.data(), 10, nullptr) == KY_E_INVALID_ARG);
    bad[6] = props[6];
    bad[7].model = "game-test-other:box";
    CHECK(api->prop_group_set(r.client, 7, bad.data(), 10, nullptr) == KY_E_NAMESPACE);
    {   // the game's own models are anyone's (Draconix's skull is cubeworld:skeleton-head)
        KyubuModelProp game_model = props[0];
        game_model.model = "cubeworld:skeleton-head";
        CHECK(api->prop_group_set(r.client, 9, &game_model, 1, nullptr) == KY_OK);
        CHECK(api->prop_group_remove(r.client, 9) == KY_OK);
    }
    bad[7].model = nullptr;
    CHECK(api->prop_group_set(r.client, 7, bad.data(), 10, nullptr) == KY_E_INVALID_ARG);
    CHECK(api->prop_group_set(r.client, 7, nullptr, 3, nullptr) == KY_E_INVALID_ARG);
    KyubuPropGroup group = {sizeof group, 500.0f, 0.0f};
    CHECK(api->prop_group_set(r.client, 7, props.data(), 3, &group) == KY_E_INVALID_ARG);
    CHECK(game::model_prop_count_for_test() == 15);

    // the caps
    std::vector<KyubuModelProp> many(5000, props[0]);
    CHECK(api->prop_group_set(r.client, 8, many.data(), 5000, nullptr) == KY_E_REFUSED);
    CHECK(game::last_refusal() == "5000 props, at most 4096 in a group");
    for (uint64_t k = 100; k < 103; ++k) REQUIRE(api->prop_group_set(r.client, k, many.data(), KY_PROP_GROUP_MAX, nullptr) == KY_OK);
    CHECK(api->prop_group_set(r.client, 103, many.data(), KY_PROP_GROUP_MAX, nullptr) == KY_E_REFUSED);   // 15 + 4 x 4096
    REQUIRE(api->prop_group_set(r.client, 103, many.data(), KY_PROP_GROUP_MAX - 15, nullptr) == KY_OK);
    CHECK(game::model_prop_count_for_test() == KY_PROP_MAX);
    for (uint64_t k = 100; k < 104; ++k) REQUIRE(api->prop_group_remove(r.client, k) == KY_OK);
    CHECK(api->prop_group_remove(r.client, 100) == KY_E_NOT_FOUND);
    CHECK(api->prop_group_remove(r.client2, 8) == KY_E_NOT_FOUND);
    CHECK(game::model_prop_count_for_test() == 15);

    // a count of 0 ends the group
    REQUIRE(api->prop_group_set(r.client2, 7, nullptr, 0, nullptr) == KY_OK);
    CHECK(game::model_prop_count_for_test() == 12);

    // a model the registry does not hold is kept and not drawn
    std::vector<KyubuModelProp> unknown(2, prop_at("game-test:never-added", 110, 200, 30));
    REQUIRE(api->prop_group_set(r.client, 9, unknown.data(), 2, nullptr) == KY_OK);
    CHECK(game::model_prop_count_for_test() == 14);
    CHECK(r.frame() == 12);
    REQUIRE(api->prop_group_remove(r.client, 9) == KY_OK);
}

TEST_CASE("model props: the cull, the look, and the end of a group with its mod, a reload and the world") {
    PropRig r;
    const KyubuApi* api = r.api;
    // ahead at 10, 250 and 350 blocks; behind at 10 and at 2 blocks
    std::vector<KyubuModelProp> p = {prop_at("game-test:box", 110, 200, 30), prop_at("game-test:box", 350, 200, 30),
                                     prop_at("game-test:box", 450, 200, 30), prop_at("game-test:box", 90, 200, 30),
                                     prop_at("game-test:box", 98, 200, 30)};
    REQUIRE(api->prop_group_set(r.client, 1, p.data(), 5, nullptr) == KY_OK);
    CHECK(r.frame() == 2);   // the near one ahead, and the one 2 blocks behind
    KyubuPropGroup wide = {sizeof wide, 400.0f, 12.0f};
    REQUIRE(api->prop_group_set(r.client, 1, p.data(), 5, &wide) == KY_OK);
    CHECK(r.frame() == 5);   // 400 blocks; and a group 12 blocks wide is not cut 10 behind

    // the look: full light without a flag or with KY_PROP_GLOW, the opacity and shininess as given
    p.resize(1);
    p[0].opacity = 0.5f;
    p[0].shininess = 1.0f;
    REQUIRE(api->prop_group_set(r.client, 1, p.data(), 1, nullptr) == KY_OK);
    REQUIRE(r.frame() == 1);
    CHECK(g_pl.drawn_alpha == doctest::Approx(0.5f));
    CHECK(g_pl.drawn_opacity == doctest::Approx(0.5f));
    CHECK(g_pl.drawn_shininess == doctest::Approx(1.0f));
    CHECK(g_pl.shininess == 0.0f);   // put back for the mods' draws

    // a mod that faults: from the next frame none of its props, other mods' still
    REQUIRE(api->prop_group_set(r.client2, 1, std::vector<KyubuModelProp>(2, prop_at("game-test-other:box", 110, 201, 30)).data(), 2,
                                nullptr) == KY_OK);
    CHECK(r.frame() == 3);
    r.m.mod.state = ModState::Faulted;
    CHECK(r.frame() == 2);
    CHECK(game::model_prop_count_for_test() == 2);
    r.m.mod.state = ModState::Loaded;

    // a Lua reload of the mod, and the world left
    game::model_props_drop_mod("game-test-other");
    CHECK(game::model_prop_count_for_test() == 0);
    CHECK(r.frame() == 0);
    REQUIRE(api->prop_group_set(r.client, 1, p.data(), 1, nullptr) == KY_OK);
    game::on_world_exit();
    CHECK(game::model_prop_count_for_test() == 0);
    CHECK(api->prop_group_set(r.client, 1, p.data(), 1, nullptr) == KY_E_PHASE);
    game::on_world_enter();
    step(&r.g.gc->world);
}

TEST_CASE("model props: a prop with KY_PROP_BLOCK_LIGHT is lit as the blocks round it") {
    PropRig r;
    TerrainRig t;
    cube_Region** slot = &r.g.gc->world.regions[(TerrainRig::zx / 64) * 1024 + TerrainRig::zy / 64];
    *slot = t.region;
    t.tall[3].type = 0;   // z 13: an open block of light 40 in every column (a cave lit by a torch)
    t.tall[3].color[0] = 40;
    const int64_t origin[2] = {-(int64_t(t.bx(8) - 100) << 16), -(int64_t(t.by(8) - 200) << 16)};   // the prop 0 to 1 block ahead
    std::memcpy(r.gc + 0x1D8, origin, sizeof origin);
    KyubuModelProp p = prop_at("game-test:box", t.bx(8) + 0.5, t.by(8), 13);
    p.flags = KY_PROP_BLOCK_LIGHT;
    REQUIRE(r.api->prop_group_set(r.client, 1, &p, 1, nullptr) == KY_OK);
    CHECK(game::model_prop_light_for_test("game-test", 1, 0) == doctest::Approx(5.0f / 255.0f));   // dark until read
    r.frame();
    CHECK(game::model_prop_light_for_test("game-test", 1, 0) == doctest::Approx(40.0f / 255.0f));
    CHECK(g_pl.drawn_alpha == doctest::Approx(0.5f * 40.0f / 255.0f));   // drawn with the light read in the same frame
    // at z 14 the columns end: the static air above them is in full light
    p.pos[2] = int64_t(14) << 16;
    REQUIRE(r.api->prop_group_set(r.client, 1, &p, 1, nullptr) == KY_OK);
    r.frame();
    CHECK(game::model_prop_light_for_test("game-test", 1, 0) == doctest::Approx(1.0f));
    // glow wins: no read, full light
    p.flags = KY_PROP_BLOCK_LIGHT | KY_PROP_GLOW;
    p.pos[2] = int64_t(13) << 16;
    REQUIRE(r.api->prop_group_set(r.client, 1, &p, 1, nullptr) == KY_OK);
    r.frame();
    CHECK(game::model_prop_light_for_test("game-test", 1, 0) == doctest::Approx(5.0f / 255.0f));
    CHECK(g_pl.drawn_alpha == doctest::Approx(0.5f));
    // the floor: an open block darker than 5 reads as 5
    t.tall[3].color[0] = 3;
    p.flags = KY_PROP_BLOCK_LIGHT;
    REQUIRE(r.api->prop_group_set(r.client, 1, &p, 1, nullptr) == KY_OK);
    r.frame();
    CHECK(game::model_prop_light_for_test("game-test", 1, 0) == doctest::Approx(5.0f / 255.0f));
    *slot = nullptr;
}

TEST_CASE("model props: kyubu.game.prop_group_set and prop_group_remove in Lua") {
    PropRig r;
    Loader& l = L();
    const std::string saved_kyubu = l.kyubu_dir, saved_mods = l.mods_dir;
    const auto saved_phase = l.phase.load();
    const std::string game_dir = temp_dir("lua-props");
    l.kyubu_dir = game_dir + "/kyubu";
    l.mods_dir = game_dir + "/mods";
    l.phase = KY_PHASE_PREINIT;
    const std::string mod = l.mods_dir + "/fx_model_props";
    REQUIRE(make_dirs(mod + "/scripts"));
    REQUIRE(write_text(mod + "/mod.toml", "id = \"fx_model_props\"\nname = \"Model props from Lua\"\n"
                                          "version = \"1.0.0\"\nkyubu = \"^1.10\"\nsides = [\"client\"]\n"
                                          "description = \"Unit test: kyubu.game.prop_group_set.\"\n\n[scripts]\nclient = \"scripts/client.lua\"\n"));
    REQUIRE(write_text(mod + "/scripts/client.lua", R"(
local B = 65536
local r = {}
local ok, why = kyubu.game.prop_group_set(5, {
  { model = "fx_model_props:box", pos = { 110 * B, 200 * B, 30 * B }, scale = 0.1 },
  { model = "fx_model_props:box", pos = { x = 112 * B, y = 200 * B, z = 30 * B }, scale = 0.1, yaw = math.pi / 2,
    pivot = { 1, 2, 3 }, block_light = true, opacity = 0.5 },
}, { cull = 300, bounds = 4 })
r[#r + 1] = "set=" .. tostring(ok) .. "/" .. tostring(why)
ok, why = kyubu.game.prop_group_set(6, { { model = "fx_model_props:box", pos = { 0, 0, 0 }, scale = 0 } })
r[#r + 1] = "bad=" .. tostring(ok) .. "/" .. tostring(why)
ok, why = kyubu.game.prop_group_set(6, { { model = "game-test:box", pos = { 0, 0, 0 }, scale = 1 } })
r[#r + 1] = "ns=" .. tostring(ok)
local e, ew = pcall(kyubu.game.prop_group_set, 6, { { model = 3, pos = { 0, 0, 0 } } })
r[#r + 1] = "type=" .. tostring(e) .. "/" .. tostring(ew)
ok, why = kyubu.game.prop_group_remove(7)
r[#r + 1] = "remove=" .. tostring(ok) .. "/" .. tostring(why)
kyubu.info("fx_model_props: " .. table.concat(r, " | "))
)"));
    const uint64_t seq = Log::get().sequence();
    auto& mm = ModManager::get();
    mm.discover_and_resolve();
    mm.load_native();
    LuaRuntime::get().load_all();
    std::string line;
    for (auto& entry : Log::get().since(seq))
        if (contains(entry.text, "fx_model_props: ")) line = entry.text;
    CHECK_MESSAGE(contains(line, "set=true/nil | bad=nil/prop 0: scale is 0 | ns=nil | type=false/"), line);
    CHECK_MESSAGE(contains(line, "prop 1: 'model' must be a string | remove=nil/no group 7 of this mod"), line);
    CHECK(game::model_prop_count_for_test() == 2);
    CHECK(r.frame() == 2);
    CHECK(game::model_prop_light_for_test("fx_model_props", 5, 1) >= 0.0f);

    l.mods_dir = temp_dir("lua-props-empty");
    mm.discover_and_resolve();
    l.kyubu_dir = saved_kyubu;
    l.mods_dir = saved_mods;
    l.phase = saved_phase;
}

TEST_CASE("model props: the matrix is the one Draconix and Knights&Darkness build today") {
    const int32_t box[3] = {20, 10, 5};
    const int64_t origin[2] = {-(int64_t(8400000) << 16), -(int64_t(8399744) << 16)};
    float m[16];

    // the spec's quarter turn: x along +y, 0.15 a voxel, the pivot (10, 5, 0) on pos
    KyubuModelProp q = prop_at("x:y", 8400100, 8399800, 40);
    q.scale = 0.15f;
    q.yaw = 3.14159265f / 2.0f;
    game::prop_matrix(q, box, origin, m);
    CHECK(m[0] == doctest::Approx(0.0f).epsilon(1e-6));
    CHECK(m[1] == doctest::Approx(0.15f));
    CHECK(m[2] == 0.0f);
    CHECK(m[10] == doctest::Approx(0.15f));
    const float px = 10 * m[0] + 5 * m[4] + m[12], py = 10 * m[1] + 5 * m[5] + m[13], pz = m[14];
    CHECK(px == doctest::Approx(100.0f));
    CHECK(py == doctest::Approx(56.0f));
    CHECK(pz == doctest::Approx(40.0f));

    // Draconix's coin pile today (main.cpp draw_coins): block (c.x, c.y, c.z), the 20 x 20 pile's middle on the blocks' shared corner
    {
        const int32_t pile[3] = {20, 20, 6};
        const int32_t cx_ = 8400123, cy_ = 8399777, cz_ = 61;
        const float yaw = 2.1f, scale = 2.05f;
        const float cx = float(double(int64_t(cx_) * 65536 + origin[0]) / 65536.0) + 1.0f;
        const float cy = float(double(int64_t(cy_) * 65536 + origin[1]) / 65536.0) + 1.0f;
        const float cz = float(cz_) + 1.0f;
        const float s = scale / 20.0f, cs = std::cos(yaw) * s, sn = std::sin(yaw) * s;
        const float l[3][3] = {{cs, sn, 0}, {-sn, cs, 0}, {0, 0, s}};
        const float want[16] = {l[0][0], l[0][1], l[0][2], 0, l[1][0], l[1][1], l[1][2], 0, l[2][0], l[2][1], l[2][2], 0,
                                cx - (10.0f * l[0][0] + 10.0f * l[1][0]), cy - (10.0f * l[0][1] + 10.0f * l[1][1]), cz, 1};
        KyubuModelProp c = prop_at("draconix:pile-a", cx_ + 1, cy_ + 1, cz_ + 1);
        c.yaw = yaw;
        c.scale = s;
        game::prop_matrix(c, pile, origin, m);
        for (int i = 0; i < 16; ++i) CHECK_MESSAGE(m[i] == doctest::Approx(want[i]).epsilon(1e-5), i);

        // the skull on pile e: head voxel (x, y, z) -> pile voxel (18 - x, 18 - y, 4 + z), then the pile's; as a KY_PROP_XF prop
        // with the pivot at the head's voxel 0 and pos where that lands
        const float seat[3][3] = {{-1, 0, 0}, {0, -1, 0}, {0, 0, 1}};
        const float seat_t[3] = {18, 18, 4};
        float sl[3][3], st[3];
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) sl[i][j] = seat[i][0] * l[0][j] + seat[i][1] * l[1][j] + seat[i][2] * l[2][j];
        for (int j = 0; j < 3; ++j) st[j] = seat_t[0] * l[0][j] + seat_t[1] * l[1][j] + seat_t[2] * l[2][j] + want[12 + j];
        KyubuModelProp k = prop_at("draconix:skull", 0, 0, 0);
        k.flags = KY_PROP_XF | KY_PROP_PIVOT;
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) k.xf[i * 3 + j] = sl[i][j];
        // st is in the draw space: back to world units
        k.pos[0] = int64_t(std::llround((double(st[0]) * 65536.0))) - origin[0];
        k.pos[1] = int64_t(std::llround((double(st[1]) * 65536.0))) - origin[1];
        k.pos[2] = int64_t(std::llround(double(st[2]) * 65536.0));
        game::prop_matrix(k, pile, origin, m);
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) CHECK(m[i * 4 + j] == doctest::Approx(sl[i][j]));
        for (int j = 0; j < 3; ++j) CHECK(m[12 + j] == doctest::Approx(st[j]).epsilon(1e-5));
    }

    // Knights&Darkness's object today (draw.hpp RoomDraw::draw_object): hall origin + float offset, quarter turns, kVoxel 0.15
    {
        const int32_t hall[3] = {8400050, 8399790, 70};
        const float off[3] = {3.5f, 7.25f, 1.0f};
        for (int t = 0; t < 4; ++t) {
            static constexpr float kAxisX[4][2] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
            const float kVoxel = 0.15f;
            const float x = float(double(int64_t(hall[0]) * 65536 + origin[0]) / 65536.0) + off[0];
            const float y = float(double(int64_t(hall[1]) * 65536 + origin[1]) / 65536.0) + off[1];
            const float z = float(hall[2]) + off[2];
            const float ax = kAxisX[t][0] * kVoxel, ay = kAxisX[t][1] * kVoxel;
            const float hx = float(box[0]) * 0.5f, hy = float(box[1]) * 0.5f;
            const float want[16] = {ax, ay, 0, 0, -ay, ax, 0, 0, 0, 0, kVoxel, 0, x - (hx * ax - hy * ay), y - (hx * ay + hy * ax), z, 1};
            KyubuModelProp o = prop_at("knights_darkness:kd-barrel", double(hall[0]) + off[0], double(hall[1]) + off[1],
                                       double(hall[2]) + off[2]);
            o.scale = kVoxel;
            o.yaw = float(t) * 3.14159265f / 2.0f;
            game::prop_matrix(o, box, origin, m);
            for (int i = 0; i < 16; ++i) CHECK_MESSAGE(m[i] == doctest::Approx(want[i]).epsilon(1e-5), "turn ", t, " entry ", i);
        }
    }
}

// The block writes the worldgen calls make, instead of the game's setBlock (worldgen_set_block_for_test).
struct WgWrite {
    int32_t x, y, z;
    cube_Block b;
    cube_Zone* zone;
};
std::vector<WgWrite>* g_wg_writes = nullptr;
void wg_set(cube_World*, int32_t x, int32_t y, int32_t z, const cube_Block* b, cube_Zone* zone) {
    g_wg_writes->push_back({x, y, z, *b, zone});
}

TEST_CASE("worldgen: block get, set, fill and stamp, clipped to the zone") {
    ClientGame g;
    TestMod m;
    TerrainRig t;
    const KyubuApi* api = api_table();
    std::vector<WgWrite> writes;
    g_wg_writes = &writes;
    game::worldgen_set_block_for_test(wg_set);
    const KyubuSide side = game::worldgen_side();
    const KyubuModHandle self = m.on(side), other = m.on(side == KY_SIDE_SERVER ? KY_SIDE_CLIENT : KY_SIDE_SERVER);
    t.zone->zone_x = TerrainRig::zx;
    t.zone->zone_y = TerrainRig::zy;
    const KyubuBlock red = {{200, 10, 10}, 1};
    KyubuBlock b = {};
    // outside the event: KY_E_PHASE, nothing written
    CHECK(api->worldgen_block_set(self, t.bx(4), t.by(4), 20, &red) == KY_E_PHASE);
    CHECK(api->worldgen_block_get(self, t.bx(4), t.by(4), 12, &b) == KY_E_PHASE);
    CHECK(writes.empty());
    game::force_primitive_for_test(game::Prim::worldgen, 1);   // the test map has no zoneGeneratedSite or setBlock
    REQUIRE(game::available(game::Prim::worldgen));
    game::worldgen_scope_for_test(t.w, t.zone, [&] {
        // the read: the zone's own column (the zone is in no region slot during generation; read straight from it)
        REQUIRE(api->worldgen_block_get(self, t.bx(0), t.by(0), 12, &b) == KY_OK);
        CHECK(b.type == 6);
        REQUIRE(api->worldgen_block_get(self, t.bx(3), t.by(5), 0, &b) == KY_OK);
        CHECK(b.type == 2);
        CHECK(api->worldgen_block_get(self, t.bx(256), t.by(0), 12, &b) == KY_E_NOT_FOUND);
        CHECK(api->worldgen_block_get(self, t.bx(0), t.by(0), 12, nullptr) == KY_E_INVALID_ARG);
        // the other side's handle
        CHECK(api->worldgen_block_set(other, t.bx(4), t.by(4), 20, &red) == KY_E_SIDE);
        // one block inside, with the zone given
        REQUIRE(api->worldgen_block_set(self, t.bx(4), t.by(7), 20, &red) == KY_OK);
        REQUIRE(writes.size() == 1);
        CHECK(writes[0].x == t.bx(4));
        CHECK(writes[0].y == t.by(7));
        CHECK(writes[0].z == 20);
        CHECK(writes[0].b.color[0] == 200);
        CHECK(writes[0].b.type == 1);
        CHECK(writes[0].zone == t.zone);
        // one column outside the zone on each side, and outside the z range: refused, nothing written, counted
        CHECK(api->worldgen_block_set(self, t.bx(-1), t.by(7), 20, &red) == KY_E_REFUSED);
        CHECK(api->worldgen_block_set(self, t.bx(256), t.by(7), 20, &red) == KY_E_REFUSED);
        CHECK(api->worldgen_block_set(self, t.bx(4), t.by(-1), 20, &red) == KY_E_REFUSED);
        CHECK(api->worldgen_block_set(self, t.bx(4), t.by(256), 20, &red) == KY_E_REFUSED);
        CHECK(api->worldgen_block_set(self, t.bx(4), t.by(7), KY_WORLDGEN_Z_MAX + 1, &red) == KY_E_REFUSED);
        CHECK(api->worldgen_block_set(self, t.bx(4), t.by(7), KY_WORLDGEN_Z_MIN - 1, &red) == KY_E_REFUSED);
        CHECK(api->worldgen_block_set(self, t.bx(4), t.by(7), 20, nullptr) == KY_E_INVALID_ARG);
        CHECK(writes.size() == 1);
        CHECK(game::worldgen_zone()->clipped.at("game-test") == 6);
        // a fill across the zone's x border: the part inside is written, the rest counted
        writes.clear();
        uint32_t written = 0, clipped = 0;
        REQUIRE(api->worldgen_fill(self, t.bx(254), t.by(0), 30, t.bx(258), t.by(2), 31, &red, &written, &clipped) == KY_OK);
        CHECK(written == 4);   // x 254, 255 by y 0, 1
        CHECK(clipped == 4);
        CHECK(writes.size() == 4);
        for (const WgWrite& w : writes) CHECK(w.x < t.bx(256));
        CHECK(api->worldgen_fill(self, 5, 5, 5, 4, 6, 6, &red, &written, &clipped) == KY_E_INVALID_ARG);
        CHECK(api->worldgen_fill(self, 0, 0, 0, 4096, 4096, 2, &red, &written, &clipped) == KY_E_INVALID_ARG);   // 2^25 cells
        REQUIRE(api->worldgen_fill(self, 0, 0, 0, 1, 1, 1, &red, &written, &clipped) == KY_OK);   // all outside
        CHECK(written == 0);
        CHECK(clipped == 1);
        // a 4 x 4 x 4 stamp of one colour: 64 building blocks
        writes.clear();
        std::vector<KyubuBlock> cube(64, KyubuBlock{{30, 60, 90}, 1});
        KyubuVoxelModel md = {};
        md.size = sizeof md;
        md.size_x = md.size_y = md.size_z = 4;
        md.voxels = cube.data();
        REQUIRE(api->worldgen_stamp(self, &md, t.bx(100), t.by(100), 40, 0, KY_STAMP_INTERIOR, &written, &clipped) == KY_OK);
        CHECK(written == 64);
        CHECK(clipped == 0);
        REQUIRE(writes.size() == 64);
        for (const WgWrite& w : writes) {
            CHECK(w.b.type == (1 | KY_BLOCK_INTERIOR));
            CHECK(w.b.color[2] == 90);
            CHECK(w.x >= t.bx(100));
            CHECK(w.x < t.bx(104));
            CHECK(w.z >= 40);
            CHECK(w.z < 44);
        }
        // rotation: a 2 x 1 x 1 model, voxel 0 marked; a quarter turn puts it at (size_y - 1 - 0, 0) = (0, 0) and voxel 1 at (0, 1)
        writes.clear();
        KyubuBlock two[2] = {{{1, 0, 0}, 1}, {{2, 0, 0}, 1}};
        KyubuVoxelModel bar = {};
        bar.size = sizeof bar;
        bar.size_x = 2;
        bar.size_y = bar.size_z = 1;
        bar.voxels = two;
        REQUIRE(api->worldgen_stamp(self, &bar, t.bx(10), t.by(10), 50, 1, 0, &written, nullptr) == KY_OK);
        REQUIRE(writes.size() == 2);
        CHECK(writes[0].x == t.bx(10));
        CHECK(writes[0].y == t.by(10));
        CHECK(writes[1].x == t.bx(10));
        CHECK(writes[1].y == t.by(11));
        CHECK(writes[1].b.color[0] == 2);
        // empty voxels: skipped, or written as air with KY_STAMP_AIR
        writes.clear();
        two[0].type = 0;
        REQUIRE(api->worldgen_stamp(self, &bar, t.bx(10), t.by(10), 50, 0, 0, &written, &clipped) == KY_OK);
        CHECK(written == 1);
        REQUIRE(api->worldgen_stamp(self, &bar, t.bx(10), t.by(10), 50, 0, KY_STAMP_AIR, &written, &clipped) == KY_OK);
        CHECK(written == 2);
        CHECK(writes.back().b.type == 1);
        CHECK(writes[1].b.type == 0);
        // a stamp hanging over the y border: clipped part counted
        REQUIRE(api->worldgen_stamp(self, &md, t.bx(0), t.by(254), 40, 0, 0, &written, &clipped) == KY_OK);
        CHECK(written == 32);
        CHECK(clipped == 32);
        // bad models and flags
        md.size_x = 0;
        CHECK(api->worldgen_stamp(self, &md, 0, 0, 0, 0, 0, nullptr, nullptr) == KY_E_INVALID_ARG);
        md.size_x = 4;
        CHECK(api->worldgen_stamp(self, &md, 0, 0, 0, 0, 0x80, nullptr, nullptr) == KY_E_INVALID_ARG);
        md.size = 4;
        CHECK(api->worldgen_stamp(self, &md, 0, 0, 0, 0, 0, nullptr, nullptr) == KY_E_INVALID_ARG);
        CHECK(api->worldgen_stamp(self, nullptr, 0, 0, 0, 0, 0, nullptr, nullptr) == KY_E_INVALID_ARG);
    });
    game::worldgen_set_block_for_test(nullptr);
    game::force_primitive_for_test(game::Prim::worldgen, -1);
    g_wg_writes = nullptr;
}

// The zone lists for the 5.3 test: the game's push_backs replaced by appends to storage the test owns, the vector's three pointers
// kept as the game's are.
struct WgLists {
    std::vector<cube_ZoneObject> objects;
    std::vector<cube_Plant> plants;
    std::vector<void*> spawns;
    std::vector<cube_Spawn*> blocks;
    std::vector<uint32_t> looked;
    int equipped = 0;
    uint16_t flags_seen_by_equip = 0;
};
WgLists* g_wl = nullptr;

template <class T>
void wl_sync(std_vector* v, std::vector<T>& s) {
    v->first = s.data();
    v->last = s.data() + s.size();
    v->end = s.data() + s.capacity();
}
cube_ZoneObject* wl_object_ctor(cube_ZoneObject* o) {
    std::memset(o, 0xCD, sizeof *o);   // what the stack held: the constructor and the call must set every field used
    std::memset((char*)o + 0x30, 0, 0x158);
    o->state = 1;
    o->linked_index = -1;
    return o;
}
void wl_object_push(std_vector* v, const cube_ZoneObject* o) {
    g_wl->objects.push_back(*o);
    wl_sync(v, g_wl->objects);
}
void wl_plant_push(std_list* l, const cube_Plant* p) {
    g_wl->plants.push_back(*p);
    l->size = (uint32_t)g_wl->plants.size();
}
void* wl_alloc(uint32_t n) {
    void* p = std::malloc(n);
    std::memset(p, 0xCD, n);
    g_wl->blocks.push_back((cube_Spawn*)p);
    return p;
}
cube_Spawn* wl_spawn_ctor(cube_Spawn* s) {
    std::memset(s, 0, sizeof *s);
    s->spawn_radius = 200.0f;
    s->hostile_type = 1;
    s->entity_type = 4;
    s->level = 1;
    return s;
}
void wl_pointer_push(std_vector* v, const void* value) {
    g_wl->spawns.push_back(*(void* const*)value);
    wl_sync(v, g_wl->spawns);
}
void wl_look(uint32_t* entity_type, cube_AppearanceData* a, const void* style) {
    CHECK(style == nullptr);
    g_wl->looked.push_back(*entity_type);
    a->flags = 0;   // the worst case: the appearance call drops the flags
}
void wl_equip(cube_World*, cube_Spawn* s, int32_t flag) {
    CHECK(flag == 0);
    ++g_wl->equipped;
    g_wl->flags_seen_by_equip = s->appearance.flags;
}

namespace {
int g_made = 0, g_stocked = 0;
void* g_stock_into = nullptr;
void loot_generate(cube_World*, cube_ItemData* out, int16_t level, uint8_t rarity) {
    ++g_made;
    out->type = 3;
    out->level = level;
    out->rarity = rarity;
}
void loot_stock(void* inventory, cube_ItemData* item) {
    g_stock_into = inventory;
    if (item->type == 3 && item->level == 7 && item->rarity == 1) ++g_stocked;
}
}  // namespace

TEST_CASE("worldgen: a chest added in the event is stocked, anything else is refused") {
    ClientGame g;
    TestMod m;
    TerrainRig t;
    const KyubuApi* api = api_table();
    game::WorldgenListFns fns;
    fns.generate = loot_generate;
    fns.stock = loot_stock;
    game::worldgen_list_fns_for_test(&fns);
    const KyubuModHandle self = m.on(game::worldgen_side());
    cube_ZoneObject objects[2];
    std::memset(objects, 0, sizeof objects);
    objects[0].type = 12;   // a table
    objects[1].type = 10;   // a chest
    objects[1].state = 1;
    t.zone->objects.first = objects;
    t.zone->objects.last = objects + 2;
    CHECK(api->worldgen_chest_stock(self, 1, 7, 1, 3) == KY_E_PHASE);   // outside the event
    game::force_primitive_for_test(game::Prim::worldgen_loot, 1);
    game::worldgen_scope_for_test(t.w, t.zone, [&] {
        CHECK(api->worldgen_chest_stock(self, 2, 7, 1, 3) == KY_E_NOT_FOUND);
        CHECK(api->worldgen_chest_stock(self, 0, 7, 1, 3) == KY_E_INVALID_ARG);
        CHECK(api->worldgen_chest_stock(self, 1, 0, 1, 3) == KY_E_INVALID_ARG);
        CHECK(api->worldgen_chest_stock(self, 1, 7, 5, 3) == KY_E_INVALID_ARG);
        CHECK(api->worldgen_chest_stock(self, 1, 7, 1, 0) == KY_E_INVALID_ARG);
        CHECK(api->worldgen_chest_stock(self, 1, 7, 1, 9) == KY_E_INVALID_ARG);
        CHECK(g_made == 0);
        CHECK(objects[1].state == 1);
        REQUIRE(api->worldgen_chest_stock(self, 1, 7, 1, 3) == KY_OK);
    });
    CHECK(g_made == 3);
    CHECK(g_stocked == 3);
    CHECK(g_stock_into == (void*)((uint8_t*)&objects[1] + 0x48));
    CHECK(objects[1].state == 2);
    CHECK(objects[0].state == 0);
    t.zone->objects = {};
    game::force_primitive_for_test(game::Prim::worldgen_loot, -1);
    game::worldgen_list_fns_for_test(nullptr);
}

TEST_CASE("worldgen: objects, lights and spawns added to the zone, spawns before the mission population") {
    ClientGame g;
    TestMod m;
    TerrainRig t;
    const KyubuApi* api = api_table();
    WgLists lists;
    g_wl = &lists;
    game::WorldgenListFns fns;
    fns.object_ctor = wl_object_ctor;
    fns.object_push = wl_object_push;
    fns.plant_push = wl_plant_push;
    fns.alloc = wl_alloc;
    fns.spawn_ctor = wl_spawn_ctor;
    fns.pointer_push = wl_pointer_push;
    fns.look = wl_look;
    fns.equip = wl_equip;
    game::worldgen_list_fns_for_test(&fns);
    const KyubuSide side = game::worldgen_side();
    REQUIRE(side == KY_SIDE_SERVER);   // single player: the server side owns the creatures
    const KyubuModHandle self = m.on(side), other = m.on(KY_SIDE_CLIENT);
    t.zone->zone_x = TerrainRig::zx;
    t.zone->zone_y = TerrainRig::zy;
    const int64_t B = 65536;
    auto at = [&](int bx, int by, int z, int64_t out[3]) {
        out[0] = (int64_t(t.bx(bx)) * B) + B / 2;
        out[1] = (int64_t(t.by(by)) * B) + B / 2;
        out[2] = int64_t(z) * B;
    };
    // the zone holds two spawns of its own and one of the mission population after them (base_spawn_count 2)
    cube_Spawn* own = (cube_Spawn*)std::calloc(3, sizeof(cube_Spawn));
    for (int i = 0; i < 3; ++i) lists.spawns.push_back(&own[i]);
    wl_sync(&t.zone->spawns, lists.spawns);
    t.zone->base_spawn_count = 2;
    KyubuWorldgenObject chest = {};
    chest.size = sizeof chest;
    chest.type = 10;
    at(20, 30, 14, chest.pos);
    chest.rotation = 5;
    chest.box[0] = 1.5f, chest.box[1] = 1, chest.box[2] = 1;
    chest.state = 1;
    KyubuWorldgenLight torch = {};
    torch.size = sizeof torch;
    torch.type = 54;
    at(21, 30, 16, torch.pos);
    torch.scale = 0.0625f;
    torch.rotation = 90;
    torch.color[0] = 0.8f, torch.color[1] = 0.7f, torch.color[2] = 0.2f;
    torch.flags = KY_WG_LIGHT_LIT;
    KyubuWorldgenSpawn skel = {};
    skel.size = sizeof skel;
    skel.entity_type = 0x22;
    skel.hostile_type = 1;
    skel.level = 7;
    at(22, 31, 14, skel.pos);
    skel.rotation = 45;
    skel.appearance_flags = 0x1000;
    skel.power_base = 2;
    // outside the event
    CHECK(api->worldgen_object_add(self, &chest, nullptr) == KY_E_PHASE);
    CHECK(api->worldgen_light_add(self, &torch) == KY_E_PHASE);
    CHECK(api->worldgen_spawn_add(self, &skel, nullptr) == KY_E_PHASE);
    game::force_primitive_for_test(game::Prim::worldgen, 1);
    game::force_primitive_for_test(game::Prim::worldgen_objects, 1);
    game::force_primitive_for_test(game::Prim::worldgen_spawns, 1);
    game::worldgen_scope_for_test(t.w, t.zone, [&] {
        CHECK(api->worldgen_object_add(other, &chest, nullptr) == KY_E_SIDE);
        // the object: the game's constructor, then the fields, then the push
        uint32_t index = 99;
        REQUIRE(api->worldgen_object_add(self, &chest, &index) == KY_OK);
        CHECK(index == 0);
        REQUIRE(lists.objects.size() == 1);
        const cube_ZoneObject& o = lists.objects[0];
        CHECK(o.type == 10);
        CHECK(o.pos.x == chest.pos[0]);
        CHECK(o.pos.y == chest.pos[1]);
        CHECK(o.pos.z == chest.pos[2]);
        CHECK(o.rotation == 1);   // 5 mod 4
        CHECK(o.size.x == 1.5f);
        CHECK(o.state == 1);
        CHECK(o.linked_index == -1);
        REQUIRE(api->worldgen_object_add(self, &chest, &index) == KY_OK);
        CHECK(index == 1);
        // refused: outside the zone (a column west, z past the range), bad fields
        KyubuWorldgenObject bad = chest;
        bad.pos[0] = int64_t(t.bx(0)) * B - 1;
        CHECK(api->worldgen_object_add(self, &bad, nullptr) == KY_E_REFUSED);
        bad = chest;
        bad.pos[2] = (int64_t(KY_WORLDGEN_Z_MAX) + 1) * B;
        CHECK(api->worldgen_object_add(self, &bad, nullptr) == KY_E_REFUSED);
        bad = chest;
        bad.type = 128;
        CHECK(api->worldgen_object_add(self, &bad, nullptr) == KY_E_INVALID_ARG);
        bad = chest;
        bad.box[2] = 65;
        CHECK(api->worldgen_object_add(self, &bad, nullptr) == KY_E_INVALID_ARG);
        bad = chest;
        bad.state = 3;
        CHECK(api->worldgen_object_add(self, &bad, nullptr) == KY_E_INVALID_ARG);
        bad = chest;
        bad.size = 8;
        CHECK(api->worldgen_object_add(self, &bad, nullptr) == KY_E_INVALID_ARG);
        CHECK(lists.objects.size() == 2);
        // the light
        REQUIRE(api->worldgen_light_add(self, &torch) == KY_OK);
        REQUIRE(lists.plants.size() == 1);
        CHECK(t.zone->plants.size == 1);
        const cube_Plant& p = lists.plants[0];
        CHECK(p.type == 54);
        CHECK(p.pos.z == torch.pos[2]);
        CHECK(p.scale == 0.0625f);
        CHECK(p.rotation == 90.0f);
        CHECK(p.color.y == 0.7f);
        CHECK(p.flags == KY_WG_LIGHT_LIT);
        CHECK(p.daylight == 0.0f);
        KyubuWorldgenLight lb = torch;
        lb.scale = 0;
        CHECK(api->worldgen_light_add(self, &lb) == KY_E_INVALID_ARG);
        lb = torch;
        lb.color[0] = 4.5f;
        CHECK(api->worldgen_light_add(self, &lb) == KY_E_INVALID_ARG);
        lb = torch;
        lb.flags = 8;
        CHECK(api->worldgen_light_add(self, &lb) == KY_E_INVALID_ARG);
        lb = torch;
        lb.pos[1] = int64_t(t.by(256)) * B;
        CHECK(api->worldgen_light_add(self, &lb) == KY_E_REFUSED);
        CHECK(lists.plants.size() == 1);
        // the spawn: put in at base_spawn_count, before the population, and the count raised over it
        int64_t id = 0;
        REQUIRE(api->worldgen_spawn_add(self, &skel, &id) == KY_OK);
        REQUIRE(lists.spawns.size() == 4);
        CHECK(lists.spawns[0] == &own[0]);
        CHECK(lists.spawns[1] == &own[1]);
        CHECK(lists.spawns[3] == &own[2]);   // the population, moved up one
        CHECK(t.zone->base_spawn_count == 3);
        auto* sp = (cube_Spawn*)lists.spawns[2];
        CHECK(sp == lists.blocks.at(0));
        CHECK(sp->entity_type == 0x22);
        CHECK(sp->hostile_type == 1);
        CHECK(sp->level == 7);
        CHECK(sp->pos.x == skel.pos[0]);
        CHECK(sp->rotation == 45.0f);
        CHECK(sp->power_base == 2);
        CHECK(sp->spawn_radius == 200.0f);   // 0 asked: the game's
        CHECK(sp->appearance.flags == 0x1000);   // put back after the appearance call
        CHECK(lists.flags_seen_by_equip == 0x1000);
        CHECK(lists.looked == std::vector<uint32_t>{0x22});
        CHECK(lists.equipped == 1);
        const int64_t key = ((int64_t(TerrainRig::zy) << 16) + TerrainRig::zx) * 256;
        CHECK(id == key + 255);
        CHECK(sp->creature_id == id);
        // the second takes the next id down and goes in after the first
        skel.radius = 50;
        REQUIRE(api->worldgen_spawn_add(self, &skel, &id) == KY_OK);
        CHECK(id == key + 254);
        CHECK(lists.spawns[3] == lists.blocks.at(1));
        CHECK(lists.spawns[4] == &own[2]);
        CHECK(t.zone->base_spawn_count == 4);
        CHECK(((cube_Spawn*)lists.spawns[3])->spawn_radius == 50.0f);
        // refused: bad fields, outside, the other side
        KyubuWorldgenSpawn sb = skel;
        sb.level = 0;
        CHECK(api->worldgen_spawn_add(self, &sb, nullptr) == KY_E_INVALID_ARG);
        sb = skel;
        sb.hostile_type = 0;
        CHECK(api->worldgen_spawn_add(self, &sb, nullptr) == KY_E_INVALID_ARG);
        sb = skel;
        sb.power_base = 5;
        CHECK(api->worldgen_spawn_add(self, &sb, nullptr) == KY_E_INVALID_ARG);
        sb = skel;
        sb.radius = -1;
        CHECK(api->worldgen_spawn_add(self, &sb, nullptr) == KY_E_INVALID_ARG);
        sb = skel;
        sb.pos[0] = int64_t(t.bx(256)) * B;
        CHECK(api->worldgen_spawn_add(self, &sb, nullptr) == KY_E_REFUSED);
        CHECK(api->worldgen_spawn_add(other, &skel, nullptr) == KY_E_SIDE);
        CHECK(lists.spawns.size() == 5);
        // at most KY_WORLDGEN_SPAWNS_MAX a zone
        for (int i = 2; i < KY_WORLDGEN_SPAWNS_MAX; ++i) REQUIRE(api->worldgen_spawn_add(self, &skel, nullptr) == KY_OK);
        CHECK(api->worldgen_spawn_add(self, &skel, nullptr) == KY_E_REFUSED);
        CHECK(t.zone->base_spawn_count == 2 + KY_WORLDGEN_SPAWNS_MAX);
        CHECK(lists.spawns.back() == &own[2]);
    });
    // a zone whose own spawns would reach the mods' ids: refused
    lists.spawns.assign(256 - KY_WORLDGEN_SPAWNS_MAX, &own[0]);
    wl_sync(&t.zone->spawns, lists.spawns);
    t.zone->base_spawn_count = (int32_t)lists.spawns.size();
    game::worldgen_scope_for_test(t.w, t.zone, [&] { CHECK(api->worldgen_spawn_add(self, &skel, nullptr) == KY_E_REFUSED); });
    for (cube_Spawn* b : lists.blocks) std::free(b);
    std::free(own);
    t.zone->spawns = {};
    game::worldgen_list_fns_for_test(nullptr);
    game::force_primitive_for_test(game::Prim::worldgen_spawns, -1);
    game::force_primitive_for_test(game::Prim::worldgen_objects, -1);
    game::force_primitive_for_test(game::Prim::worldgen, -1);
    g_wl = nullptr;
}

namespace {
int g_released = 0;
void plant_release(void* p) {
    ++g_released;
    std::free(p);
}
}  // namespace

TEST_CASE("worldgen: plants in a block box are taken out of the zone's plant list") {
    ClientGame g;
    TestMod m;
    TerrainRig t;
    const KyubuApi* api = api_table();
    game::WorldgenListFns fns;
    fns.release = plant_release;
    game::worldgen_list_fns_for_test(&fns);
    const KyubuModHandle self = m.on(game::worldgen_side()), other = m.on(KY_SIDE_CLIENT);
    t.zone->zone_x = TerrainRig::zx;
    t.zone->zone_y = TerrainRig::zy;
    const int64_t B = 65536;
    // the real list: a sentinel head and nodes of next, prev and the 0x40-byte plant
    constexpr size_t kNode = sizeof(std_list_node) + sizeof(cube_Plant);
    auto* head = (std_list_node*)std::calloc(1, sizeof(std_list_node));
    head->next = head->prev = head;
    t.zone->plants.head = head;
    t.zone->plants.size = 0;
    auto add = [&](int bx, int by, int64_t z_units) {
        auto* n = (std_list_node*)std::calloc(1, kNode);
        auto* p = (cube_Plant*)((uint8_t*)n + sizeof(std_list_node));
        p->type = 1;
        p->pos.x = int64_t(t.bx(bx)) * B + B / 2;
        p->pos.y = int64_t(t.by(by)) * B + B / 2;
        p->pos.z = z_units;
        n->prev = head->prev;
        n->next = head;
        head->prev->next = n;
        head->prev = n;
        ++t.zone->plants.size;
    };
    auto types_left = [&] {
        std::vector<int64_t> zs;
        for (std_list_node* n = head->next; n != head; n = n->next) zs.push_back(((cube_Plant*)((uint8_t*)n + sizeof(std_list_node)))->pos.z);
        return zs;
    };
    add(5, 5, 20 * B);        // on the ground block 19 of column 5, 5
    add(5, 5, 21 * B + 100);  // a taller one in the same column
    add(5, 5, 30 * B);        // higher up the same column
    add(6, 5, 20 * B);        // the next column
    add(5, 6, 20 * B);
    add(5, 5, -3 * B);        // underground, the same column
    int32_t lo[3] = {t.bx(5), t.by(5), 20}, hi[3] = {t.bx(5), t.by(5), 22};
    uint32_t n = 77;
    CHECK(api->worldgen_plants_remove(self, lo, hi, &n) == KY_E_PHASE);   // outside the event
    game::force_primitive_for_test(game::Prim::worldgen_objects, 1);
    game::worldgen_scope_for_test(t.w, t.zone, [&] {
        CHECK(api->worldgen_plants_remove(other, lo, hi, &n) == KY_E_SIDE);
        CHECK(api->worldgen_plants_remove(self, nullptr, hi, &n) == KY_E_INVALID_ARG);
        CHECK(api->worldgen_plants_remove(self, lo, nullptr, &n) == KY_E_INVALID_ARG);
        int32_t bad[3] = {lo[0], lo[1], 23};
        CHECK(api->worldgen_plants_remove(self, bad, hi, &n) == KY_E_INVALID_ARG);
        CHECK(n == 0);   // cleared when the arguments are refused after the guard
        CHECK(t.zone->plants.size == 6);
        // column 5, 5 from z 20 to 22: the first two go, both ends included, the one at 30 and the neighbours stay
        REQUIRE(api->worldgen_plants_remove(self, lo, hi, &n) == KY_OK);
        CHECK(n == 2);
        CHECK(g_released == 2);
        CHECK(t.zone->plants.size == 4);
        CHECK(types_left() == std::vector<int64_t>{30 * B, 20 * B, 20 * B, -3 * B});
        // nothing there now; a NULL count is allowed
        CHECK(api->worldgen_plants_remove(self, lo, hi, nullptr) == KY_OK);
        CHECK(t.zone->plants.size == 4);
        // a box over two columns, from underground to above: the end of the list and its start both unlink cleanly
        int32_t lo2[3] = {t.bx(5), t.by(5), -10}, hi2[3] = {t.bx(6), t.by(5), 40};
        REQUIRE(api->worldgen_plants_remove(self, lo2, hi2, &n) == KY_OK);
        CHECK(n == 3);
        CHECK(types_left() == std::vector<int64_t>{20 * B});
        CHECK(t.zone->plants.size == 1);
        CHECK(head->next->next == head);
        CHECK(head->prev == head->next);
    });
    for (std_list_node* node = head->next; node != head;) {
        std_list_node* next = node->next;
        std::free(node);
        node = next;
    }
    std::free(head);
    t.zone->plants = {};
    g_released = 0;
    game::worldgen_list_fns_for_test(nullptr);
    game::force_primitive_for_test(game::Prim::worldgen_objects, -1);
}

namespace {
float g_wt_height = 0;
int g_wt_calls = 0;
float wt_height(cube_World*, int32_t, int32_t) {
    ++g_wt_calls;
    return g_wt_height;
}
}  // namespace

TEST_CASE("worldgen: ground height from the zone's columns and the terrain function, and the zone's site") {
    ClientGame g;
    TestMod m;
    TerrainRig t;
    const KyubuApi* api = api_table();
    const KyubuSide side = game::worldgen_side();
    const KyubuModHandle self = m.on(side), other = m.on(side == KY_SIDE_SERVER ? KY_SIDE_CLIENT : KY_SIDE_SERVER);
    t.zone->zone_x = TerrainRig::zx;
    t.zone->zone_y = TerrainRig::zy;
    game::worldgen_terrain_fn_for_test(wt_height);
    // a column whose top block is water over ground, and an empty column
    cube_Block wet[3] = {};
    wet[0].type = 5;
    wet[1].type = 2;
    wet[2].type = 0x82;   // water under water: still water
    t.fields[7 * 256 + 6].base_z = -1;
    t.fields[7 * 256 + 6].blocks = wet;
    t.fields[7 * 256 + 6].size = 3;
    t.fields[8 * 256 + 6].size = 0;
    t.fields[8 * 256 + 6].base_z = 30;
    KyubuWorldgenSite site = {};
    site.size = sizeof site;
    int32_t z = -99;
    // outside the event
    CHECK(api->worldgen_ground_height(self, t.bx(0), t.by(0), 0, &z) == KY_E_PHASE);
    CHECK(api->worldgen_site(self, &site) == KY_E_PHASE);
    game::force_primitive_for_test(game::Prim::worldgen_terrain, 1);
    game::force_primitive_for_test(game::Prim::worldgen_site, 1);
    cube_RegionCell& cell = t.region->cells[(TerrainRig::zx % 64) * 64 + TerrainRig::zy % 64];
    cube_MissionData& rec = t.region->records[(TerrainRig::zx / 8 % 8) * 8 + TerrainRig::zy / 8 % 8];
    game::worldgen_scope_for_test(t.w, t.zone, [&] {
        CHECK(api->worldgen_ground_height(other, t.bx(0), t.by(0), 0, &z) == KY_E_SIDE);
        CHECK(api->worldgen_site(other, &site) == KY_E_SIDE);
        // the zone's columns: the highest block that is neither air nor water
        REQUIRE(api->worldgen_ground_height(self, t.bx(0), t.by(0), 0, &z) == KY_OK);
        CHECK(z == 13);
        REQUIRE(api->worldgen_ground_height(self, t.bx(3), t.by(5), 0, &z) == KY_OK);
        CHECK(z == 1);
        REQUIRE(api->worldgen_ground_height(self, t.bx(6), t.by(7), 0, &z) == KY_OK);
        CHECK(z == -1);
        REQUIRE(api->worldgen_ground_height(self, t.bx(6), t.by(8), 0, &z) == KY_OK);
        CHECK(z == 29);   // nothing stored: the game's rock under the column
        // 1.7: from a given z down; never above it, and under the column it is that z
        z = 0;
        REQUIRE(api->worldgen_ground_height(self, t.bx(6), t.by(7), KY_GROUND_BELOW, &z) == KY_OK);
        CHECK(z == -1);
        z = -5;
        REQUIRE(api->worldgen_ground_height(self, t.bx(6), t.by(7), KY_GROUND_BELOW, &z) == KY_OK);
        CHECK(z == -5);
        // trunks and leaves do not count, so the answer is the ground under a tree
        wet[1].type = 7;
        wet[2].type = 8;
        REQUIRE(api->worldgen_ground_height(self, t.bx(6), t.by(7), 0, &z) == KY_OK);
        CHECK(z == 1);
        REQUIRE(api->worldgen_ground_height(self, t.bx(6), t.by(7), KY_GROUND_NO_TREES, &z) == KY_OK);
        CHECK(z == -1);
        wet[1].type = 2;
        wet[2].type = 0x82;
        CHECK(api->worldgen_ground_height(self, t.bx(6), t.by(7), KY_GROUND_TERRAIN | KY_GROUND_BELOW, &z) == KY_E_INVALID_ARG);
        z = -99;
        CHECK(api->worldgen_ground_height(self, t.bx(256), t.by(0), 0, &z) == KY_E_NOT_FOUND);
        CHECK(api->worldgen_ground_height(self, t.bx(0), t.by(-1), 0, &z) == KY_E_NOT_FOUND);
        CHECK(z == -99);
        CHECK(g_wt_calls == 0);
        // the terrain function: floor(height) + 1, any column of a loaded region
        g_wt_height = 41.7f;
        REQUIRE(api->worldgen_ground_height(self, t.bx(0), t.by(0), KY_GROUND_TERRAIN, &z) == KY_OK);
        CHECK(z == 42);
        g_wt_height = -3.25f;
        REQUIRE(api->worldgen_ground_height(self, t.bx(300), t.by(-200), KY_GROUND_TERRAIN, &z) == KY_OK);   // a neighbour zone
        CHECK(z == -3);
        CHECK(g_wt_calls == 2);
        CHECK(api->worldgen_ground_height(self, (TerrainRig::zx + 64) * 256, t.by(0), KY_GROUND_TERRAIN, &z) == KY_E_NOT_FOUND);
        CHECK(api->worldgen_ground_height(self, -1, t.by(0), KY_GROUND_TERRAIN, &z) == KY_E_NOT_FOUND);
        g_wt_height = NAN;
        CHECK(api->worldgen_ground_height(self, t.bx(0), t.by(0), KY_GROUND_TERRAIN, &z) == KY_E_NOT_FOUND);
        CHECK(g_wt_calls == 3);   // the empty region was refused before the call
        CHECK(api->worldgen_ground_height(self, t.bx(0), t.by(0), 0, nullptr) == KY_E_INVALID_ARG);
        CHECK(api->worldgen_ground_height(self, t.bx(0), t.by(0), 0x8, &z) == KY_E_INVALID_ARG);
        // the site: open land (what the caller left in the struct is cleared)
        site.flags = 0xFFFF;
        site.cell_power = 9;
        REQUIRE(api->worldgen_site(self, &site) == KY_OK);
        CHECK(site.cell_power == 0);
        CHECK(site.size == sizeof site);
        CHECK(site.flags == 0);
        CHECK(site.cell_kind == 0);
        CHECK(site.record_kind == 0);
        // a dungeon cell under a settlement record
        cell.kind = 3, cell.style = 2, cell.level = 25, cell.rarity = 3;
        rec.place_category_id = 1;
        REQUIRE(api->worldgen_site(self, &site) == KY_OK);
        CHECK(site.flags == (KY_SITE_DUNGEON | KY_SITE_SETTLEMENT));
        CHECK(site.cell_kind == 3);
        CHECK(site.cell_style == 2);
        CHECK(site.cell_level == 25);
        CHECK(site.cell_power == 3);
        CHECK(site.record_kind == 1);
        // a palace in ruins; a castle record is no site of the house generator
        cell.kind = 5;
        rec.place_category_id = 5;
        REQUIRE(api->worldgen_site(self, &site) == KY_OK);
        CHECK(site.flags == (KY_SITE_PALACE | KY_SITE_RUINS));
        cell.kind = 4;
        rec.place_category_id = 14;
        REQUIRE(api->worldgen_site(self, &site) == KY_OK);
        CHECK(site.flags == 0);
        CHECK(site.cell_kind == 4);
        CHECK(site.record_kind == 14);
        site.size = sizeof site - 1;
        CHECK(api->worldgen_site(self, &site) == KY_E_INVALID_ARG);
        CHECK(api->worldgen_site(self, nullptr) == KY_E_INVALID_ARG);
    });
    game::worldgen_terrain_fn_for_test(nullptr);
    game::force_primitive_for_test(game::Prim::worldgen_site, -1);
    game::force_primitive_for_test(game::Prim::worldgen_terrain, -1);
    g_wt_calls = 0;
}

namespace {
// What hitCreature's frame holds at hitDefenseSite and hitListSite: EBP's arguments, and at ESP the World and the cube::Hit.
struct CombatFrame {
    alignas(8) uint8_t args[0x40] = {};
    alignas(8) uint8_t stack[0xC4 + sizeof(cube_Hit)] = {};
    KyubuCpuContext ctx = {};
    CombatFrame(cube_World* w, cube_Creature* target, cube_Creature* attacker, uint8_t magic) {
        *(cube_Creature**)(args + 8) = target;
        *(cube_Creature**)(args + 0xC) = attacker;
        args[0x30] = magic;
        *(cube_World**)(stack + 0x34) = w;
        ctx.ebp = (uint32_t)(uintptr_t)args;
        ctx.esp = (uint32_t)(uintptr_t)stack;
    }
    cube_Hit* hit() { return (cube_Hit*)(stack + 0xC4); }
};
std::vector<cube_Hit> g_combat_applied;
void __fastcall fake_combat_apply(cube_World*, void*, const cube_Hit* h, void*, void*) { g_combat_applied.push_back(*h); }
}  // namespace

TEST_CASE("game-api: the combat events change the defense, the damage and the stun, and report applied hits once") {
    // combat-events-server-0720)
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle server = m.on(KY_SIDE_SERVER);
    game::on_world_enter();
    step(&g.gc->world);
    cube_World* w = &g.gc->world;
    cube_Creature* player = g.fake.creatures[0];
    cube_Creature* monster = g.fake.creatures[1];

    std::vector<KyubuHitDefenseData> defenses;
    std::vector<KyubuCombatHitData> hits, applied;
    std::function<void(KyubuHitDefenseData&)> on_defense;
    std::function<void(KyubuCombatHitData&)> on_hit;
    int client_events = 0;
    const std::vector<KyubuId> subs = {
        Events::get().subscribe_internal("combat.hit_defense", KY_SIDE_SERVER, 0,
                                         [&](KyubuEvent* ev) {
                                             auto* d = (KyubuHitDefenseData*)ev->data;
                                             defenses.push_back(*d);
                                             if (on_defense) on_defense(*d);
                                         }),
        Events::get().subscribe_internal("combat.hit", KY_SIDE_SERVER, 0,
                                         [&](KyubuEvent* ev) {
                                             auto* d = (KyubuCombatHitData*)ev->data;
                                             hits.push_back(*d);
                                             if (on_hit) on_hit(*d);
                                         }),
        Events::get().subscribe_internal("combat.hit", KY_SIDE_CLIENT, 0, [&](KyubuEvent*) { ++client_events; }),
        Events::get().subscribe_internal("combat.hit_applied", KY_SIDE_SERVER, 0, [&](KyubuEvent* ev) {
            auto* d = (KyubuCombatHitData*)ev->data;
            applied.push_back(*d);
            d->damage = 999.0f;   // observe only
        })};

    // the defense: the payload, a write, and writes that are ignored
    {
        CombatFrame f(w, monster, player, 1);
        f.ctx.xmm[0].f32[0] = 100.0f;
        f.ctx.xmm[1].f32[0] = 30.0f;
        game::combat_on_defense_site(&f.ctx);
        REQUIRE(defenses.size() == 1);
        CHECK(defenses[0].size == sizeof(KyubuHitDefenseData));
        CHECK(defenses[0].flags == KY_HIT_MAGIC);
        CHECK(defenses[0].damage == 100.0f);
        CHECK(defenses[0].defense == 30.0f);
        CHECK(defenses[0].target != 0);
        CHECK(defenses[0].attacker != 0);
        CHECK(defenses[0].target_id == (int64_t)monster->id);
        CHECK(defenses[0].attacker_id == (int64_t)player->id);
        CHECK(f.ctx.xmm[1].f32[0] == 30.0f);
        on_defense = [](KyubuHitDefenseData& d) { d.defense = 12.5f; };
        game::combat_on_defense_site(&f.ctx);
        CHECK(f.ctx.xmm[1].f32[0] == 12.5f);
        for (float bad : {-1.0f, (float)NAN, (float)INFINITY}) {
            on_defense = [bad](KyubuHitDefenseData& d) { d.defense = bad; };
            game::combat_on_defense_site(&f.ctx);
            CHECK(f.ctx.xmm[1].f32[0] == 12.5f);
        }
        on_defense = nullptr;
    }

    // the hit: damage and stun written into the game's Hit; in single-player only the server side hears of it
    {
        CombatFrame f(w, monster, player, 0);
        cube_Hit* h = f.hit();
        h->entity_id = player->id;
        h->target_id = monster->id;
        h->damage = 40.0f;
        h->stun_duration = 200;
        on_hit = [](KyubuCombatHitData& d) {
            d.damage *= 2.0f;
            d.stun_ms = 500;
        };
        game::combat_on_list_site(&f.ctx);
        REQUIRE(hits.size() == 1);
        CHECK(hits[0].damage == 40.0f);
        CHECK(hits[0].stun_ms == 200);
        CHECK(hits[0].flags == 0);
        CHECK(h->damage == 80.0f);
        CHECK(h->stun_duration == 500);
        CHECK(client_events == 0);
        on_hit = [](KyubuCombatHitData& d) {
            d.damage = (float)NAN;
            d.stun_ms = KY_HIT_STUN_MAX + 1;
        };
        game::combat_on_list_site(&f.ctx);
        CHECK(h->damage == 80.0f);
        CHECK(h->stun_duration == 500);
        // an invulnerable target stays unhurt whatever a handler writes
        game::creature_flags_set(monster->id, KY_CREATURE_INVULNERABLE);
        on_hit = [](KyubuCombatHitData& d) { d.damage = 50.0f; };
        game::combat_on_list_site(&f.ctx);
        CHECK(h->damage == 0.0f);
        game::creature_flags_set(monster->id, 0);
        on_hit = nullptr;
        // no attacker
        h->entity_id = 0;
        game::combat_on_list_site(&f.ctx);
        CHECK(hits.back().attacker == 0);
        CHECK(hits.back().attacker_id == 0);
    }

    // applied: one event per applyHit, which gets the Hit unchanged by the handler
    {
        game::set_combat_apply_next_for_test(fake_combat_apply);
        g_combat_applied.clear();
        cube_Hit h = {};
        h.entity_id = player->id;
        h.target_id = monster->id;
        h.damage = 7.0f;
        game::combat_apply_detour(w, nullptr, &h, nullptr, nullptr);
        REQUIRE(applied.size() == 1);
        CHECK(applied[0].damage == 7.0f);
        CHECK(applied[0].target_id == (int64_t)monster->id);
        REQUIRE(g_combat_applied.size() == 1);
        CHECK(g_combat_applied[0].damage == 7.0f);
        CHECK(h.damage == 7.0f);
        game::set_combat_apply_next_for_test(nullptr);
    }

    // creature_hit: refused inside a combat handler; KY_HIT_IGNORE_DEFENSE takes nothing off and raises no hit_defense
    {
        game::force_primitive_for_test(game::Prim::world_step, 1);
        game::force_primitive_for_test(game::Prim::hit_defense, 1);
        KyubuCreature attacker = 0, target = 0;
        REQUIRE(api->creature_find(server, (int64_t)player->id, &attacker) == KY_OK);
        REQUIRE(api->creature_find(server, (int64_t)monster->id, &target) == KY_OK);
        KyubuHit hit = {};
        hit.size = sizeof hit;
        hit.damage = 10.0f;

        KyubuResult inner = KY_OK;
        on_hit = [&](KyubuCombatHitData&) { inner = api->creature_hit(server, attacker, target, &hit, nullptr); };
        CombatFrame f(w, monster, player, 0);
        f.hit()->target_id = monster->id;
        game::combat_on_list_site(&f.ctx);
        on_hit = nullptr;
        CHECK(inner == KY_E_UNSAFE);
        CHECK_MESSAGE(contains(game::last_refusal(), "inside a combat event"), game::last_refusal());

        // the site is not hooked in this test: the flag is refused
        hit.flags = KY_HIT_IGNORE_DEFENSE;
        CHECK(api->creature_hit(server, attacker, target, &hit, nullptr) == KY_E_UNAVAILABLE);
        game::set_combat_defense_hooked_for_test(true);

        static uint8_t frame[0x3000];
        const uintptr_t ebp = (uintptr_t)frame + 0x2C00;
        cube_StepOutput out = {};
        *(cube_World**)(ebp - 0x2B18) = w;
        *(void**)(ebp - 0x2B28) = &out;
        *(int32_t*)(ebp + 8) = 20;
        float own = -1.0f, other = -1.0f;
        g_hit_inside = [&](cube_Creature* t) {
            CombatFrame mine(w, t, player, 0), theirs(w, player, t, 0);
            mine.ctx.xmm[1].f32[0] = 25.0f;
            theirs.ctx.xmm[1].f32[0] = 25.0f;
            game::combat_on_defense_site(&mine.ctx);
            game::combat_on_defense_site(&theirs.ctx);   // another target's hit keeps its defense
            own = mine.ctx.xmm[1].f32[0];
            other = theirs.ctx.xmm[1].f32[0];
        };
        defenses.clear();
        static KyubuResult result;
        result = KY_E_PHASE;
        static std::function<void()> inside;
        inside = [&] {
            KyubuCpuContext c = {};
            c.ebp = (uint32_t)ebp;
            game::step_on_world_site(&c);
            result = api->creature_hit(server, attacker, target, &hit, nullptr);
        };
        g_inside_step = [] { inside(); };
        step(w);
        g_inside_step = nullptr;
        inside = nullptr;
        g_hit_inside = nullptr;
        CHECK_MESSAGE(result == KY_OK, game::last_refusal());
        CHECK(own == 0.0f);
        CHECK(other == 25.0f);
        CHECK(defenses.size() == 1);
        game::set_combat_defense_hooked_for_test(false);
        game::remove_world_step_hooks();
        game::force_primitive_for_test(game::Prim::world_step, -1);
        game::force_primitive_for_test(game::Prim::hit_defense, -1);
    }

    for (KyubuId id : subs) Events::get().unsubscribe(nullptr, id);
}

TEST_CASE("game-api: sim.world_step once per step, and creature_hit through hitCreature with the mod's stun and direction") {
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT), server = m.on(KY_SIDE_SERVER);
    game::on_world_enter();
    step(&g.gc->world);
    game::force_primitive_for_test(game::Prim::world_step, 1);
    REQUIRE(api->creature_hit != nullptr);
    cube_Creature* player = g.fake.creatures[0];
    cube_Creature* monster = g.fake.creatures[1];
    monster->data.hp = 50.0f;
    KyubuCreature attacker = 0, target = 0;
    REQUIRE(api->creature_find(server, (int64_t)player->id, &attacker) == KY_OK);
    REQUIRE(api->creature_find(server, (int64_t)monster->id, &target) == KY_OK);

    KyubuHit hit = {};
    hit.size = sizeof hit;
    hit.damage = 7.5f;
    hit.stun_ms = 300;
    hit.knock[0] = 1.0f;
    hit.knock[1] = -2.0f;
    hit.knock[2] = 3.0f;
    hit.flags = KY_HIT_MAGIC;

    // outside a step: refused, and hitCreature is not called
    std::vector<HitCall> calls;
    g_hit_calls = &calls;
    int landed = -1;
    CHECK(api->creature_hit(server, attacker, target, &hit, &landed) == KY_E_PHASE);
    CHECK(landed == 0);
    CHECK_MESSAGE(contains(game::last_refusal(), "not inside a World step"), game::last_refusal());
    CHECK(calls.empty());

    // the site's frame as cube::World::update lays it out: the World at [EBP-0x2B18], the output at [EBP-0x2B28], the zone set at
    // EBP-0x2BE8, dt at [EBP+8]
    static uint8_t frame[0x3000];
    const uintptr_t ebp = (uintptr_t)frame + 0x2C00;
    cube_StepOutput out = {};
    *(cube_World**)(ebp - 0x2B18) = &g.gc->world;
    *(void**)(ebp - 0x2B28) = &out;
    *(int32_t*)(ebp + 8) = 20;
    void* const zones = (void*)(ebp - 0x2BE8);

    std::vector<KyubuWorldStepData> seen_client, seen_server;
    std::vector<KyubuResult> results;
    std::vector<int> landings;
    const KyubuId sc = Events::get().subscribe_internal(
        "sim.world_step", KY_SIDE_CLIENT, 0, [&](KyubuEvent* ev) { seen_client.push_back(*(const KyubuWorldStepData*)ev->data); });
    const KyubuId ss = Events::get().subscribe_internal("sim.world_step", KY_SIDE_SERVER, 0, [&](KyubuEvent* ev) {
        seen_server.push_back(*(const KyubuWorldStepData*)ev->data);
        int l = -1;
        results.push_back(api->creature_hit(server, attacker, target, &hit, &l));
        landings.push_back(l);
    });
    static std::function<void()> inside;
    auto at_site = [ebp] {
        KyubuCpuContext ctx = {};
        ctx.ebp = (uint32_t)ebp;
        game::step_on_world_site(&ctx);
    };
    inside = at_site;
    g_inside_step = [] { inside(); };
    step(&g.gc->world);
    g_inside_step = nullptr;

    // single-player: one event per side, with the frame's pointers
    REQUIRE(seen_client.size() == 1);
    REQUIRE(seen_server.size() == 1);
    for (const KyubuWorldStepData* s : {&seen_client[0], &seen_server[0]}) {
        CHECK(s->world == &g.gc->world);
        CHECK(s->dt == 20);
        CHECK(s->step_out == &out);
        CHECK(s->effects == zones);
    }
    // the hit went through hitCreature with the step's pointers and chance 0, and the mod's stun and direction are in its Hit
    REQUIRE(results.size() == 1);
    CHECK(results[0] == KY_OK);
    CHECK(landings[0] == 1);
    REQUIRE(calls.size() == 1);
    const HitCall& c = calls[0];
    CHECK(c.world == &g.gc->world);
    CHECK(c.target == monster);
    CHECK(c.attacker == player);
    CHECK(c.damage == 7.5f);
    CHECK(c.chance == 0.0f);
    CHECK(c.critical == 0);
    CHECK(c.powered == 0);
    CHECK(c.magic == 1);
    CHECK(c.ability == 0);
    CHECK(c.projectile == nullptr);
    CHECK(c.allow_block == 1);
    CHECK(c.position == &player->data.pos);
    CHECK(c.direction.x == 1.0f);
    CHECK(c.direction.y == -2.0f);
    CHECK(c.direction.z == 3.0f);
    CHECK(c.out == &out);
    CHECK(c.zones == zones);
    CHECK(c.hit.stun_duration == 300);
    CHECK(c.hit.hit_dir.x == 1.0f);
    CHECK(c.hit.hit_dir.y == -2.0f);
    CHECK(c.hit.hit_dir.z == 3.0f);
    CHECK(c.hit.damage == 7.5f);

    // after the step, refused again
    CHECK(api->creature_hit(server, attacker, target, &hit, nullptr) == KY_E_PHASE);
    CHECK(calls.size() == 1);

    // the game's own hits pass the list site untouched
    {
        alignas(8) uint8_t stack[0xC4 + sizeof(cube_Hit)] = {};
        cube_Hit* h = (cube_Hit*)(stack + 0xC4);
        h->stun_duration = 900;
        h->hit_dir.z = 10.0f;
        KyubuCpuContext ctx = {};
        ctx.esp = (uint32_t)(uintptr_t)stack;
        game::step_on_list_site(&ctx);
        CHECK(h->stun_duration == 900);
        CHECK(h->hit_dir.z == 10.0f);
    }

    // inside a step: a bad hit is refused naming the reason; no stun, no knock and no attacker are fine; a dodged hit is false
    Events::get().unsubscribe(nullptr, ss);
    results.clear();
    landings.clear();
    calls.clear();
    std::vector<std::string> refusals;
    inside = [&] {
        at_site();
        struct Bad {
            void (*change)(KyubuHit&);
            const char* why;
        };
        const Bad bad[] = {
            {[](KyubuHit& b) { b.size = 8; }, "hit->size is 8, below 28"},
            {[](KyubuHit& b) { b.damage = NAN; }, "damage or knock is not a finite number"},
            {[](KyubuHit& b) { b.knock[2] = INFINITY; }, "damage or knock is not a finite number"},
            {[](KyubuHit& b) { b.stun_ms = -1; }, "stun_ms is -1, outside 0 to 60000"},
            {[](KyubuHit& b) { b.stun_ms = 60001; }, "stun_ms is 60001, outside 0 to 60000"},
            {[](KyubuHit& b) { b.flags = 4; }, "flags 0x4 has bits that are not defined"},
        };
        for (const Bad& b : bad) {
            KyubuHit x = hit;
            b.change(x);
            results.push_back(api->creature_hit(server, attacker, target, &x, nullptr));
            refusals.push_back(game::last_refusal());
        }
        results.push_back(api->creature_hit(server, attacker, target, nullptr, nullptr));
        KyubuHit plain = {};
        plain.size = sizeof plain;
        plain.damage = 2.0f;
        KyubuCreature tc = 0;
        api->creature_find(client, (int64_t)monster->id, &tc);
        g_hit_result = false;
        int l = -1;
        results.push_back(api->creature_hit(client, 0, tc, &plain, &l));
        landings.push_back(l);
        g_hit_result = true;
    };
    g_inside_step = [] { inside(); };
    step(&g.gc->world);
    g_inside_step = nullptr;
    REQUIRE(results.size() == 8);
    for (int i = 0; i < 7; ++i) CHECK(results[i] == KY_E_INVALID_ARG);
    CHECK(refusals == std::vector<std::string>{"hit->size is 8, below 28", "damage or knock is not a finite number",
                                               "damage or knock is not a finite number", "stun_ms is -1, outside 0 to 60000",
                                               "stun_ms is 60001, outside 0 to 60000", "flags 0x4 has bits that are not defined"});
    CHECK(results[7] == KY_OK);
    CHECK(landings == std::vector<int>{0});
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].attacker == nullptr);
    CHECK(calls[0].position == &monster->data.pos);   // no attacker: the target's own position
    CHECK(calls[0].magic == 0);
    CHECK(calls[0].hit.stun_duration == 0);           // the chance's stun is taken back: exactly the mod's 0
    CHECK(calls[0].hit.hit_dir.z == 0.0f);

    // a joined client: the event goes to the client side only
    seen_client.clear();
    seen_server.clear();
    const KyubuId ss2 = Events::get().subscribe_internal(
        "sim.world_step", KY_SIDE_SERVER, 0, [&](KyubuEvent* ev) { seen_server.push_back(*(const KyubuWorldStepData*)ev->data); });
    L().mode = KY_MODE_REMOTE_CLIENT;
    inside = at_site;
    g_inside_step = [] { inside(); };
    step(&g.gc->world);
    g_inside_step = nullptr;
    L().mode = KY_MODE_MENU_OR_SINGLEPLAYER;
    CHECK(seen_client.size() == 1);
    CHECK(seen_server.empty());

    Events::get().unsubscribe(nullptr, sc);
    Events::get().unsubscribe(nullptr, ss2);
    g_hit_calls = nullptr;
    inside = nullptr;
    game::remove_world_step_hooks();
    game::force_primitive_for_test(game::Prim::world_step, -1);
}

TEST_CASE("game-api: world_drop_item drops through dropItem with the step's set, inside a step on the server side only") {
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT), server = m.on(KY_SIDE_SERVER);
    game::on_world_enter();
    step(&g.gc->world);
    game::force_primitive_for_test(game::Prim::world_step, 1);
    game::force_primitive_for_test(game::Prim::world_drop, 1);
    REQUIRE(api->world_drop_item != nullptr);
    std::vector<DropCall> calls;
    g_drop_calls = &calls;
    g_loaded_zones = {{3, 5}, {-1, 0}};

    KyubuItem item = {};
    item.size = sizeof item;
    item.type = 1;
    item.sub_type = 64;
    item.level = 1;
    const int64_t at[3] = {(int64_t)3 * (1 << 24) + 100, (int64_t)5 * (1 << 24) + 7, 215 * 65536};

    // outside a step: refused, and nothing is dropped
    CHECK(api->world_drop_item(server, &item, at) == KY_E_PHASE);
    CHECK_MESSAGE(contains(game::last_refusal(), "not inside a World step"), game::last_refusal());
    CHECK(calls.empty());
    // the client side has no ground items of its own (server side only: a joined client has no server side)
    const uint64_t seq = Log::get().sequence();
    CHECK(api->world_drop_item(client, &item, at) == KY_E_SIDE);
    CHECK(logged_lines(seq, "world_drop_item refused", "server-only") == 1);

    static uint8_t frame[0x3000];
    const uintptr_t ebp = (uintptr_t)frame + 0x2C00;
    cube_StepOutput out = {};
    *(cube_World**)(ebp - 0x2B18) = &g.gc->world;
    *(void**)(ebp - 0x2B28) = &out;
    *(int32_t*)(ebp + 8) = 20;
    void* const zones = (void*)(ebp - 0x2BE8);

    std::vector<KyubuResult> results;
    static std::function<void()> drop_inside;
    g_inside_step = [] { drop_inside(); };
    drop_inside = [&] {
        KyubuCpuContext ctx = {};
        ctx.ebp = (uint32_t)ebp;
        game::step_on_world_site(&ctx);
        results.push_back(api->world_drop_item(server, &item, at));                                   // 0: dropped
        const int64_t west[3] = {-(int64_t)1 * (1 << 24) + 5, 0, 100};                                // zone -1, 0: floors, loaded
        results.push_back(api->world_drop_item(server, &item, west));                                 // 1: dropped
        const int64_t away[3] = {(int64_t)9 * (1 << 24), 0, 0};
        results.push_back(api->world_drop_item(server, &item, away));                                  // 2: zone not loaded
        results.push_back(api->world_drop_item(server, &item, nullptr));                              // 3: NULL pos
        results.push_back(api->world_drop_item(server, nullptr, at));                                 // 4: NULL item
        KyubuItem bad = item;
        bad.rarity = 9;
        results.push_back(api->world_drop_item(server, &bad, at));                                    // 5: bad rarity
        KyubuItem coins = item;
        coins.type = KY_ITEM_TYPE_COINS;
        coins.material = 3;
        results.push_back(api->world_drop_item(server, &coins, at));                                  // 6: coins need 10, 11 or 12
    };
    step(&g.gc->world);
    g_inside_step = nullptr;
    drop_inside = nullptr;

    REQUIRE(results.size() == 7);
    CHECK(results[0] == KY_OK);
    CHECK(results[1] == KY_OK);
    CHECK(results[2] == KY_E_NOT_FOUND);
    CHECK(results[3] == KY_E_INVALID_ARG);
    CHECK(results[4] == KY_E_INVALID_ARG);
    CHECK(results[5] == KY_E_INVALID_ARG);
    CHECK(results[6] == KY_E_INVALID_ARG);
    REQUIRE(calls.size() == 2);
    CHECK(calls[0].world == &g.gc->world);
    CHECK(calls[0].zones == zones);   // the step's own changed-zone set
    CHECK(calls[0].item.type == 1);
    CHECK(calls[0].item.sub_type == 64);
    CHECK(calls[0].pos[0] == at[0]);
    CHECK(calls[0].pos[1] == at[1]);
    CHECK(calls[0].pos[2] == at[2]);
    CHECK(calls[1].pos[0] == -(int64_t)(1 << 24) + 5);
    // after the step, refused again
    CHECK(api->world_drop_item(server, &item, at) == KY_E_PHASE);
    CHECK(calls.size() == 2);
    // a build without the mapping
    game::force_primitive_for_test(game::Prim::world_drop, 0);
    CHECK(api->world_drop_item(server, &item, at) == KY_E_UNAVAILABLE);

    g_drop_calls = nullptr;
    g_loaded_zones.clear();
    game::remove_world_step_hooks();
    game::force_primitive_for_test(game::Prim::world_step, -1);
    game::force_primitive_for_test(game::Prim::world_drop, -1);
}

// A creature's threat or hit_counts map with some entries: std::map<uint64_t, float> as the game lays it out (key at +0x10, value at +0x18),
// a chain through the right links, which the walk takes like any tree.
struct IdFloatMap {
    struct Node {
        std_tree_node n;
        uint64_t key;
        float value;
    };
    static_assert(offsetof(Node, key) == 0x10 && offsetof(Node, value) == 0x18, "the fake follows the game's node");
    Node head = {};
    std::vector<Node> nodes;
    void set(std_map* m, const std::vector<std::pair<uint64_t, float>>& entries) {
        nodes.assign(entries.size(), Node{});
        head = {};
        head.n.isnil = 1;
        for (size_t i = 0; i < nodes.size(); ++i) {
            nodes[i].key = entries[i].first;
            nodes[i].value = entries[i].second;
            nodes[i].n.parent = i ? &nodes[i - 1].n : &head.n;
            nodes[i].n.left = &head.n;
            nodes[i].n.right = i + 1 < nodes.size() ? &nodes[i + 1].n : &head.n;
        }
        head.n.parent = nodes.empty() ? &head.n : &nodes[0].n;
        head.n.left = head.n.right = &head.n;
        m->head = &head.n;
        m->size = (uint32_t)nodes.size();
    }
};

TEST_CASE("game-api: creature lists, threat, health factor, names, equipment and the 1.6 members") {
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle server = m.on(KY_SIDE_SERVER);
    game::on_world_enter();
    step(&g.gc->world);
    for (game::Prim p : {game::Prim::creature_detail, game::Prim::creature_threat, game::Prim::creature_name, game::Prim::pet_item,
                         game::Prim::creature_state})
        game::force_primitive_for_test(p, 1);
    cube_Creature* a = g.fake.creatures[0];   // id 1
    cube_Creature* b = g.fake.creatures[1];   // id 2
    a->data.pos = {0, 0, 0};
    b->data.pos = {65536LL * 10, 0, 0};
    a->data.hostile_type = 0;
    b->data.hostile_type = 1;
    KyubuCreature ha = 0, hb = 0;
    REQUIRE(api->creature_find(server, (int64_t)a->id, &ha) == KY_OK);
    REQUIRE(api->creature_find(server, (int64_t)b->id, &hb) == KY_OK);

    // creature_list: the count alone, then by hostile type and by distance
    uint32_t all = 0;
    REQUIRE(api->creature_list(server, nullptr, nullptr, 0, &all) == KY_OK);
    CHECK(all >= 2);
    std::vector<KyubuCreature> out(all, 0);
    KyubuCreatureQuery q = {};
    q.size = sizeof q;
    q.hostile_mask = 1u << 1;
    q.radius = 11.0f;
    uint32_t n = 0;
    REQUIRE(api->creature_list(server, &q, out.data(), all, &n) == KY_OK);
    REQUIRE(n == 1);
    KyubuCreatureInfo info = {};
    info.size = sizeof info;
    a->data.level = 3;
    REQUIRE(api->creature_get(server, out[0], &info) == KY_OK);
    CHECK(info.id == 2);
    q.radius = 5.0f;
    REQUIRE(api->creature_list(server, &q, out.data(), all, &n) == KY_OK);
    CHECK(n == 0);
    q.radius = -1.0f;
    CHECK(api->creature_list(server, &q, out.data(), all, &n) == KY_E_INVALID_ARG);
    CHECK(api->creature_list(server, nullptr, nullptr, 1, &n) == KY_E_INVALID_ARG);

    // threat: the list, the reverse list, set through the game's insert, erase through the game's erase
    IdFloatMap threat;
    threat.set(&b->threat, {{1, 4.0f}, {77, 2.0f}});
    KyubuThreat t[4] = {};
    REQUIRE(api->creature_threat_list(server, hb, t, 4, &n) == KY_OK);
    REQUIRE(n == 2);
    CHECK(t[0].id == 1);
    CHECK(t[0].value == 4.0f);
    CHECK(t[1].id == 77);
    REQUIRE(api->creature_threat_list(server, hb, t, 1, &n) == KY_OK);
    CHECK(n == 2);
    REQUIRE(api->creature_threats_on(server, ha, 0.0f, t, 4, &n) == KY_OK);
    REQUIRE(n == 1);
    CHECK(t[0].id == 2);
    CHECK(t[0].value == 4.0f);
    REQUIRE(api->creature_threats_on(server, ha, 5.0f, t, 4, &n) == KY_OK);
    CHECK(n == 0);
    const int before = g_slot_count;
    REQUIRE(api->creature_threat_set(server, hb, 5, 2.5f) == KY_OK);
    REQUIRE(g_slot_count == before + 1);
    CHECK(g_slot_map == &b->threat);
    float written = 0.0f;
    std::memcpy(&written, &g_slots[before % 256], sizeof written);
    CHECK(written == 2.5f);
    CHECK(api->creature_threat_set(server, hb, 5, std::numeric_limits<float>::quiet_NaN()) == KY_E_INVALID_ARG);
    REQUIRE(api->creature_threat_erase(server, hb, 77) == KY_OK);
    CHECK(g_erased_map == &b->threat);
    CHECK(g_erased_node == &threat.nodes[1].n);
    CHECK(api->creature_threat_erase(server, hb, 123) == KY_E_NOT_FOUND);

    // the health factor and the name
    REQUIRE(api->creature_hp_multiplier_set(server, hb, 2.0f) == KY_OK);
    CHECK(b->data.max_hp_multiplier == 2.0f);
    CHECK(api->creature_hp_multiplier_set(server, hb, 0.0f) == KY_E_INVALID_ARG);
    REQUIRE(api->creature_name_set(server, hb, "Rex") == KY_OK);
    char name[17] = {};
    REQUIRE(api->creature_name_get(server, hb, name, sizeof name) == KY_OK);
    CHECK(std::string(name) == "Rex");
    CHECK(api->creature_name_get(server, hb, name, 3) == KY_E_INVALID_ARG);
    CHECK(api->creature_name_set(server, hb, "0123456789abcdef") == KY_E_INVALID_ARG);
    std::memset(b->data.name, 'x', sizeof b->data.name);   // a full field has no terminator
    REQUIRE(api->creature_name_get(server, hb, name, sizeof name) == KY_OK);
    CHECK(std::string(name) == std::string(16, 'x'));

    // equipment
    b->data.equipment[3] = {};
    b->data.equipment[3].type = 4;
    b->data.equipment[3].level = 7;
    KyubuItem item = {};
    item.size = sizeof item;
    REQUIRE(api->creature_equipment_get(server, hb, 3, &item) == KY_OK);
    CHECK(item.type == 4);
    CHECK(item.level == 7);
    CHECK(api->creature_equipment_get(server, hb, 13, &item) == KY_E_INVALID_ARG);

    // creature_get's 1.6 members
    b->data.level = 3;
    b->data.current_xp = 42;
    b->data.parent_owner = 1;
    info = {};
    info.size = sizeof info;
    REQUIRE(api->creature_get(server, hb, &info) == KY_OK);
    CHECK(info.max_hp == 103.0f);   // the stand-in for maxHp: 100 + level
    CHECK(info.hp_multiplier == 2.0f);
    CHECK(info.xp == 42);
    CHECK(info.owner_id == 1);

    // the 1.6 state members: read, written only when named, and not by KY_STATE_ALL
    b->data.hp = 50.0f;
    b->data.mp = 0.5f;
    b->data.roll_time = 200;
    b->riding_stamina = 0.25f;
    b->data.accel = {1.0f, 2.0f, 3.0f};
    KyubuCreatureState s = {};
    s.size = sizeof s;
    REQUIRE(api->creature_state_get(server, hb, &s) == KY_OK);
    CHECK(s.fields == KY_STATE_ALL);
    CHECK(s.hp == 50.0f);
    CHECK(s.mp == 0.5f);
    CHECK(s.roll_ms == 200);
    CHECK(s.riding_stamina == 0.25f);
    CHECK(s.accel[2] == 3.0f);
    s.hp = 1.0f;
    REQUIRE(api->creature_state_set(server, hb, &s) == KY_OK);
    CHECK(b->data.hp == 50.0f);
    s.fields = KY_STATE_HP | KY_STATE_MP | KY_STATE_ROLL_MS | KY_STATE_RIDING_STAMINA | KY_STATE_ACCEL;
    s.mp = 0.75f;
    s.roll_ms = 0;
    s.riding_stamina = 1.0f;
    s.accel[0] = 9.0f;
    REQUIRE(api->creature_state_set(server, hb, &s) == KY_OK);
    CHECK(b->data.hp == 1.0f);
    CHECK(b->data.mp == 0.75f);
    CHECK(b->data.roll_time == 0);
    CHECK(b->riding_stamina == 1.0f);
    CHECK(b->data.accel.x == 9.0f);
    s.hp = -1.0f;
    CHECK(api->creature_state_set(server, hb, &s) == KY_E_INVALID_ARG);
    {   // a 1.5 caller's struct ends at `box`: it gets `box`, none of the new members, and cannot name one
        KyubuCreatureState old = {};
        old.size = (uint32_t)(offsetof(KyubuCreatureState, box) + sizeof old.box);
        old.hp = -5.0f;
        b->data.appearance.scale = {0.8f, 0.9f, 1.8f};
        REQUIRE(api->creature_state_get(server, hb, &old) == KY_OK);
        CHECK(old.box[2] == 1.8f);
        CHECK(old.hp == -5.0f);
        old.fields = KY_STATE_HP;
        CHECK(api->creature_state_set(server, hb, &old) == KY_E_INVALID_ARG);
    }
    for (game::Prim p : {game::Prim::creature_detail, game::Prim::creature_threat, game::Prim::creature_name, game::Prim::pet_item,
                         game::Prim::creature_state})
        game::force_primitive_for_test(p, -1);
}

TEST_CASE("game-api: creature_combat_target follows a pet's owner hits, else the threat map, on the server side only") {
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT), server = m.on(KY_SIDE_SERVER);
    game::on_world_enter();
    step(&g.gc->world);
    game::force_primitive_for_test(game::Prim::pet_combat, 1);
    REQUIRE(api->creature_combat_target != nullptr);
    cube_Creature* owner = g.fake.creatures[0];   // id 1
    cube_Creature* pet = g.fake.creatures[1];     // id 2
    KyubuCreature hp = 0, ho = 0;
    REQUIRE(api->creature_find(server, (int64_t)pet->id, &hp) == KY_OK);
    REQUIRE(api->creature_find(server, (int64_t)owner->id, &ho) == KY_OK);
    IdFloatMap threat, hits;
    int64_t id = -1;

    // a plain creature: the largest threat among creatures in the World, a tie to the later key; 0 for an empty map
    pet->data.hostile_type = 1;
    threat.set(&pet->threat, {});
    CHECK(api->creature_combat_target(server, hp, &id) == KY_OK);
    CHECK(id == 0);
    threat.set(&pet->threat, {{1, 4.0f}, {2, 4.0f}});
    CHECK(api->creature_combat_target(server, hp, &id) == KY_OK);
    CHECK(id == 2);
    threat.set(&pet->threat, {{1, 5.0f}, {2, 4.0f}});
    CHECK(api->creature_combat_target(server, hp, &id) == KY_OK);
    CHECK(id == 1);
    threat.set(&pet->threat, {{1, 1.0f}, {77, 9.0f}});   // the top is not in the World: no target, as the game's lookup finds none
    CHECK(api->creature_combat_target(server, hp, &id) == KY_OK);
    CHECK(id == 0);

    // a pet with its owner in the World: what the owner hit most, among creatures that exist; the first of a tie; the threat map is not read
    pet->data.hostile_type = 5;
    pet->data.parent_owner = 1;
    threat.set(&pet->threat, {{2, 50.0f}});
    hits.set(&owner->hit_counts, {{1, 2.0f}, {2, 3.0f}, {77, 9.0f}});
    CHECK(api->creature_combat_target(server, hp, &id) == KY_OK);
    CHECK(id == 2);
    hits.set(&owner->hit_counts, {{1, 3.0f}, {2, 3.0f}});
    CHECK(api->creature_combat_target(server, hp, &id) == KY_OK);
    CHECK(id == 1);
    hits.set(&owner->hit_counts, {});
    CHECK(api->creature_combat_target(server, hp, &id) == KY_OK);
    CHECK(id == 0);
    // rooted creatures answer too: the answer reads fields only
    pet->data.hostile_type = 5;
    CHECK(api->creature_combat_target(server, hp, &id) == KY_OK);
    // an owner that is gone: the pet falls back on its threat map
    pet->data.parent_owner = 99;
    CHECK(api->creature_combat_target(server, hp, &id) == KY_OK);
    CHECK(id == 2);

    // arguments, sides and an unmapped build
    CHECK(api->creature_combat_target(server, hp, nullptr) == KY_E_INVALID_ARG);
    CHECK(api->creature_combat_target(client, hp, &id) == KY_E_SIDE);
    CHECK(api->creature_combat_target(server, (KyubuCreature)0x7FFF1234, &id) != KY_OK);
    game::force_primitive_for_test(game::Prim::pet_combat, 0);
    CHECK(api->creature_combat_target(server, hp, &id) == KY_E_UNAVAILABLE);
    game::force_primitive_for_test(game::Prim::pet_combat, -1);
}

TEST_CASE("game-api: creature.pet_built is raised on the server side with the pet, its owner and the owner's pet item") {
    ClientGame g;
    TestMod m;
    game::on_world_enter();
    step(&g.gc->world);
    cube_Creature* owner = g.fake.creatures[0];
    cube_Creature* pet = g.fake.creatures[1];
    cube_ItemData& item = owner->data.equipment[12];
    memset(&item, 0, sizeof item);
    item.type = 19; item.sub_type = 101; item.material = 1; item.modifier = 700; item.level = 3;

    std::vector<KyubuPetBuiltData> seen_server;
    int client_calls = 0;
    const KyubuId ss = Events::get().subscribe_internal(
        "creature.pet_built", KY_SIDE_SERVER, 0, [&](KyubuEvent* ev) { seen_server.push_back(*(const KyubuPetBuiltData*)ev->data); });
    const KyubuId sc = Events::get().subscribe_internal("creature.pet_built", KY_SIDE_CLIENT, 0, [&](KyubuEvent*) { ++client_calls; });
    // the mid hook's frame: the caller at EBP+4, the owner id at EBP+8 and EBP+0xC, the World at EBP-0x14, the companion in EDI
    static uint8_t frame[0x100];
    const uintptr_t ebp = (uintptr_t)frame + 0x80;
    *(uint32_t*)(ebp + 4) = 0x1234;
    *(uint32_t*)(ebp + 8) = (uint32_t)owner->id;
    *(uint32_t*)(ebp + 0xC) = 0;
    *(cube_World**)(ebp - 0x14) = &g.gc->world;
    KyubuCpuContext ctx = {};
    ctx.ebp = (uint32_t)ebp;
    ctx.edi = (uint32_t)(uintptr_t)pet;
    game::pet_on_end_site(&ctx);
    REQUIRE(seen_server.size() == 1);
    CHECK(client_calls == 0);
    const KyubuPetBuiltData& d = seen_server[0];
    CHECK(d.creature != 0);
    CHECK(d.owner != 0);
    CHECK(d.creature != d.owner);
    CHECK(d.owner_id == (int64_t)owner->id);
    CHECK(d.creature_id == (int64_t)pet->id);
    CHECK(d.item.size == sizeof d.item);
    CHECK(d.item.type == 19);
    CHECK(d.item.sub_type == 101);
    CHECK(d.item.material == 1);
    CHECK(d.item.modifier == 700u);
    CHECK(d.item.level == 3);
    // an owner that is not in the World: the event still comes, without an owner handle
    *(uint32_t*)(ebp + 8) = 900;
    game::pet_on_end_site(&ctx);
    REQUIRE(seen_server.size() == 2);
    CHECK(seen_server[1].owner == 0);
    CHECK(seen_server[1].item.type == 0);
    Events::get().unsubscribe(nullptr, ss);
    Events::get().unsubscribe(nullptr, sc);
}

TEST_CASE("game-api: creature_box_set writes the hit box of a creature this side owns, within 0.05 to 64 blocks") {
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT), server = m.on(KY_SIDE_SERVER);
    game::on_world_enter();
    step(&g.gc->world);
    game::force_primitive_for_test(game::Prim::creature_state, 1);
    REQUIRE(api->creature_box_set != nullptr);
    cube_Creature* mob = g.fake.creatures[1];
    KyubuCreature h = 0, hc = 0;
    REQUIRE(api->creature_find(server, (int64_t)mob->id, &h) == KY_OK);
    REQUIRE(api->creature_find(client, (int64_t)mob->id, &hc) == KY_OK);
    const float box[3] = {1.2f, 1.25f, 1.0f};
    CHECK(api->creature_box_set(server, h, box) == KY_OK);
    CHECK(mob->data.appearance.scale.x == 1.2f);
    CHECK(mob->data.appearance.scale.y == 1.25f);
    CHECK(mob->data.appearance.scale.z == 1.0f);
    KyubuCreatureState s = {};
    s.size = sizeof s;
    REQUIRE(api->creature_state_get(server, h, &s) == KY_OK);   // the read side sees the write
    CHECK(s.box[0] == 1.2f);
    CHECK(s.box[2] == 1.0f);
    const float lo[3] = {0.05f, 0.05f, 0.05f}, hi[3] = {64.0f, 64.0f, 64.0f};
    CHECK(api->creature_box_set(server, h, lo) == KY_OK);
    CHECK(api->creature_box_set(server, h, hi) == KY_OK);
    // refused: nothing written
    const float bad[][3] = {{0.0f, 1, 1}, {1, -1.0f, 1}, {1, 1, 64.5f}, {1, 1, std::numeric_limits<float>::quiet_NaN()},
                            {std::numeric_limits<float>::infinity(), 1, 1}};
    for (const auto& b : bad) CHECK(api->creature_box_set(server, h, b) == KY_E_INVALID_ARG);
    CHECK(mob->data.appearance.scale.x == 64.0f);
    CHECK(api->creature_box_set(server, h, nullptr) == KY_E_INVALID_ARG);
    CHECK(api->creature_box_set(client, hc, box) == KY_E_SIDE);   // the creature belongs to the server side
    CHECK(api->creature_box_set(server, (KyubuCreature)0x7FFF1234, box) != KY_OK);
    game::force_primitive_for_test(game::Prim::creature_state, 0);
    CHECK(api->creature_box_set(server, h, box) == KY_E_UNAVAILABLE);
    game::force_primitive_for_test(game::Prim::creature_state, -1);
}

TEST_CASE("game-api: Lua c:combat_target(), kyubu.game.creature_combat_target and the creature.pet_built fields") {
    ClientGame g;
    TestMod m;
    game::on_world_exit();
    Loader& l = L();
    const std::string saved_kyubu = l.kyubu_dir, saved_mods = l.mods_dir;
    const auto saved_phase = l.phase.load();
    const std::string game_dir = temp_dir("lua-pet-built");
    l.kyubu_dir = game_dir + "/kyubu";
    l.mods_dir = game_dir + "/mods";
    l.phase = KY_PHASE_PREINIT;
    const std::string mod = l.mods_dir + "/fx_pet_built";
    REQUIRE(make_dirs(mod + "/scripts"));
    REQUIRE(write_text(mod + "/mod.toml", "id = \"fx_pet_built\"\nname = \"Game API: pet_built from Lua\"\n"
                                          "version = \"1.0.0\"\nkyubu = \"^1.0\"\nsides = [\"server\"]\n"
                                          "trust = \"full\"\ndescription = \"Unit test: combat_target and creature.pet_built.\"\n\n"
                                          "[scripts]\nserver = \"scripts/server.lua\"\n"));
    REQUIRE(write_text(mod + "/scripts/server.lua", R"(
local game = kyubu.game
local function say(s) kyubu.info("fx_pet_built: " .. s) end
kyubu.on("creature.pet_built", function(e)
  local pet = e.creature
  say(("built owner_id=%d creature_id=%d has_owner=%s item=%d/%d/%d/%d/%d"):format(e.owner_id, e.creature_id,
    tostring(e.owner ~= nil), e.item.type, e.item.sub_type, e.item.material, e.item.modifier, e.item.level))
  say("method " .. tostring(pet:combat_target()) .. " function " .. tostring(game.creature_combat_target(pet)))
  say("box " .. tostring(pet:set_box(1.5, 1.5, 1.25)) .. " " .. tostring(game.creature_box_set(pet, 0, 1, 1)))
  local ok, err = pcall(game.creature_combat_target, 7)
  say("bad=" .. tostring(ok) .. "/" .. tostring(err))
  say("equip " .. tostring(pet:equip_pet{type = 19, sub_type = 101}) .. " " .. tostring(game.creature_pet_item_equip(pet, {type = 19})))
  local ok2, err2 = pcall(game.creature_pet_item_equip, pet, {})
  say("equip_bad=" .. tostring(ok2) .. "/" .. tostring(err2))
end)
)"));

    game::force_primitive_for_test(game::Prim::pet_combat, 1);
    Events::get().set_unavailable("creature.pet_built", "");   // the test map has no initCompanionEndSite: the test drives pet_on_end_site itself
    const uint64_t seq = Log::get().sequence();
    auto& mm = ModManager::get();
    mm.discover_and_resolve();
    mm.load_native();
    LuaRuntime::get().load_all();
    Mod* fx = mm.find("fx_pet_built");
    REQUIRE(fx);
    CHECK(fx->state == ModState::Loaded);

    game::on_world_enter();
    step(&g.gc->world);
    cube_Creature* owner = g.fake.creatures[0];
    cube_Creature* pet = g.fake.creatures[1];
    cube_ItemData& item = owner->data.equipment[12];
    memset(&item, 0, sizeof item);
    item.type = 19; item.sub_type = 101; item.material = 1; item.modifier = 700; item.level = 3;
    IdFloatMap threat;
    pet->data.hostile_type = 1;                 // a plain creature: the largest threat, here the later key
    threat.set(&pet->threat, {{1, 4.0f}, {2, 4.0f}});
    static uint8_t frame[0x100];
    const uintptr_t ebp = (uintptr_t)frame + 0x80;
    *(uint32_t*)(ebp + 4) = 0x1234;
    *(uint32_t*)(ebp + 8) = (uint32_t)owner->id;
    *(uint32_t*)(ebp + 0xC) = 0;
    *(cube_World**)(ebp - 0x14) = &g.gc->world;
    KyubuCpuContext ctx = {};
    ctx.ebp = (uint32_t)ebp;
    ctx.edi = (uint32_t)(uintptr_t)pet;
    game::pet_on_end_site(&ctx);

    std::vector<std::string> lines;
    for (auto& entry : Log::get().since(seq)) {
        const size_t at = entry.text.find("fx_pet_built: ");
        if (at != std::string::npos) lines.push_back(entry.text.substr(at + strlen("fx_pet_built: ")));
    }
    std::string all;
    for (auto& s : lines) all += s + "\n";
    auto has = [&](const std::string& s) { return std::find(lines.begin(), lines.end(), s) != lines.end(); };
    CHECK_MESSAGE(has(fmt("built owner_id=%lld creature_id=%lld has_owner=true item=19/101/1/700/3", (long long)owner->id,
                          (long long)pet->id)), all);
    CHECK_MESSAGE(has("method 2 function 2"), all);
    CHECK_MESSAGE(has("box true nil"), all);
    CHECK_MESSAGE(has("equip nil nil"), all);   // a server-side mod: the call is client-only
    CHECK_MESSAGE(contains(all, "equip_bad=false/"), all);
    CHECK_MESSAGE(contains(all, "'type' must be an integer"), all);
    CHECK_MESSAGE(has("bad=false/kyubu.game.creature_combat_target: expected a creature, got number"), all);

    game::force_primitive_for_test(game::Prim::pet_combat, -1);
    game::on_world_exit();
    l.mods_dir = temp_dir("lua-pet-built-empty");
    mm.discover_and_resolve();
    l.kyubu_dir = saved_kyubu;
    l.mods_dir = saved_mods;
    l.phase = saved_phase;
}

TEST_CASE("game-api: creature_pet_item_get reads equipment slot 12 of any creature on both sides") {
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT), server = m.on(KY_SIDE_SERVER);
    game::on_world_enter();
    step(&g.gc->world);
    game::force_primitive_for_test(game::Prim::pet_item, 1);
    REQUIRE(api->creature_pet_item_get != nullptr);
    cube_Creature* other = g.fake.creatures[0];
    cube_Creature* mob = g.fake.creatures[1];
    KyubuCreature ho = 0, hm = 0;
    REQUIRE(api->creature_find(client, (int64_t)other->id, &ho) == KY_OK);
    REQUIRE(api->creature_find(server, (int64_t)mob->id, &hm) == KY_OK);

    KyubuItem item;
    item.size = sizeof item;
    // an empty slot: type 0, the rest zero
    memset(&other->data.equipment[12], 0, sizeof other->data.equipment[12]);
    memset(&item.type, 0xAB, 4);
    CHECK(api->creature_pet_item_get(client, ho, &item) == KY_OK);
    CHECK(item.size == sizeof item);
    CHECK(item.type == 0);
    CHECK(item.material == 0);
    CHECK(item.level == 0);
    // a Dragon pet item, read on both sides, the neighbouring slot untouched
    cube_ItemData& pet = other->data.equipment[12];
    pet.type = 19; pet.sub_type = 64; pet.rarity = 2; pet.material = 1; pet.modifier = 0xCAFEu; pet.level = 31;
    other->data.equipment[11].type = 3;
    CHECK(api->creature_pet_item_get(client, ho, &item) == KY_OK);
    CHECK(item.type == 19);
    CHECK(item.sub_type == 64);
    CHECK(item.rarity == 2);
    CHECK(item.material == 1);
    CHECK(item.modifier == 0xCAFEu);
    CHECK(item.level == 31);
    memset(&pet, 0, sizeof pet);
    pet.type = 19; pet.sub_type = 65; pet.level = 2;
    mob->data.equipment[12] = pet;
    CHECK(api->creature_pet_item_get(server, hm, &item) == KY_OK);   // a creature this side does not own: a read
    CHECK(item.sub_type == 65);
    // bad arguments and an unmapped build
    CHECK(api->creature_pet_item_get(client, ho, nullptr) == KY_E_INVALID_ARG);
    KyubuItem small = {};
    small.size = 8;
    CHECK(api->creature_pet_item_get(client, ho, &small) == KY_E_INVALID_ARG);
    CHECK(api->creature_pet_item_get(client, (KyubuCreature)0x7FFF1234, &item) != KY_OK);
    game::force_primitive_for_test(game::Prim::pet_item, 0);
    CHECK(api->creature_pet_item_get(client, ho, &item) == KY_E_UNAVAILABLE);
    game::force_primitive_for_test(game::Prim::pet_item, -1);
}

TEST_CASE("game-api: creature_pet_item_equip bags the old pet item whole and writes the new one, on the client side for a creature it owns") {
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT), server = m.on(KY_SIDE_SERVER);
    game::on_world_enter();
    step(&g.gc->world);
    game::force_primitive_for_test(game::Prim::pet_equip, 1);
    REQUIRE(api->creature_pet_item_equip != nullptr);
    std::vector<InvAddCall> calls;
    g_inv_calls = &calls;
    cube_Creature* me = g.fake.creatures[0];
    cube_Creature* mob = g.fake.creatures[1];
    KyubuCreature h = 0, hm = 0;
    REQUIRE(api->creature_find(client, (int64_t)me->id, &h) == KY_OK);
    REQUIRE(api->creature_find(server, (int64_t)mob->id, &hm) == KY_OK);

    KyubuItem dragon = {};
    dragon.size = sizeof dragon;
    dragon.type = 19; dragon.sub_type = 101; dragon.level = 1; dragon.material = 1; dragon.modifier = 0;

    // an empty slot: written, nothing bagged
    memset(&me->data.equipment[12], 0, sizeof me->data.equipment[12]);
    CHECK(api->creature_pet_item_equip(client, h, &dragon) == KY_OK);
    CHECK(calls.empty());
    CHECK(me->data.equipment[12].type == 19);
    CHECK(me->data.equipment[12].sub_type == 101);
    CHECK(me->data.equipment[12].material == 1);
    CHECK(me->data.equipment[12].level == 1);

    // a pet in the slot with upgrades: bagged whole (the insert gets the slot's ItemData, upgrades and all, tab -1), then replaced
    cube_ItemData& slot = me->data.equipment[12];
    memset(&slot, 0, sizeof slot);
    slot.type = 19; slot.sub_type = 7; slot.level = 12; slot.modifier = 0x55u; slot.upgrade_count = 5;
    memset(&slot.items[0], 0x5A, sizeof slot.items[0]);
    cube_ItemData old = slot;
    me->data.equipment[11].type = 3;
    CHECK(api->creature_pet_item_equip(client, h, &dragon) == KY_OK);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].inventory == &me->inventory);
    CHECK(calls[0].tab == -1);
    CHECK(memcmp(&calls[0].item, &old, sizeof old) == 0);
    CHECK(slot.sub_type == 101);
    CHECK(slot.level == 1);
    CHECK(slot.modifier == 0);
    CHECK(slot.upgrade_count == 0);   // the new item has no upgrades of the old one's
    CHECK(me->data.equipment[11].type == 3);   // the neighbouring slot is untouched

    // refused, with nothing changed: a non-pet type, a bad item, NULL, the other side's creature, an unknown handle
    calls.clear();
    const cube_ItemData before = slot;
    KyubuItem cookie = dragon;
    cookie.type = 1;
    CHECK(api->creature_pet_item_equip(client, h, &cookie) == KY_E_INVALID_ARG);
    KyubuItem bad = dragon;
    bad.level = 0;
    CHECK(api->creature_pet_item_equip(client, h, &bad) == KY_E_INVALID_ARG);
    CHECK(api->creature_pet_item_equip(client, h, nullptr) == KY_E_INVALID_ARG);
    CHECK(api->creature_pet_item_equip(server, hm, &dragon) == KY_E_SIDE);
    CHECK(api->creature_pet_item_equip(client, (KyubuCreature)0x7FFF1234, &dragon) != KY_OK);
    CHECK(calls.empty());
    CHECK(memcmp(&slot, &before, sizeof slot) == 0);
    // an unmapped build
    game::force_primitive_for_test(game::Prim::pet_equip, 0);
    CHECK(api->creature_pet_item_equip(client, h, &dragon) == KY_E_UNAVAILABLE);
    CHECK(memcmp(&slot, &before, sizeof slot) == 0);
    game::force_primitive_for_test(game::Prim::pet_equip, -1);
    g_inv_calls = nullptr;
}

TEST_CASE("game-api: shot_take gives the projectile packets the receive site copied, and projectile_push puts one in the World") {
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle server = m.on(KY_SIDE_SERVER);
    game::on_world_enter();
    step(&g.gc->world);
    game::force_primitive_for_test(game::Prim::world_step, 1);
    game::force_primitive_for_test(game::Prim::player_shots, 1);
    game::reset_shots_for_test();
    REQUIRE(api->shot_take != nullptr);
    REQUIRE(api->projectile_push != nullptr);

    // the receive site's frame: the projectile at EBP-0x110; EDI the closure, whose connection vector holds the player's connection
    static uint8_t frame[0x200];
    const uintptr_t ebp = (uintptr_t)frame + 0x180;
    cube_Projectile* sent = (cube_Projectile*)(ebp - 0x110);
    memset(sent, 0, sizeof *sent);
    sent->entity_id = 7;
    sent->velocity.x = 100.0f;
    alignas(8) static uint8_t conn[sizeof(cube_Connection)] = {};
    *(int64_t*)(conn + offsetof(cube_Connection, creature_id)) = 7;
    void* conns[2] = {nullptr, conn};
    void* vec[3] = {&conns[0], &conns[2], &conns[2]};
    uint8_t closure[0x24] = {};
    *(void**)(closure + 4) = vec;
    *(uint32_t*)(closure + 8) = 1;
    KyubuCpuContext ctx = {};
    ctx.ebp = (uint32_t)ebp;
    ctx.edi = (uint32_t)(uintptr_t)closure;

    // nothing is copied before a mod's first take
    game::shots_on_receive_site(&ctx);
    KyubuShot out[4];
    for (auto& o : out) o.size = sizeof o;
    uint32_t n = 99;
    CHECK(api->shot_take(server, out, 4, &n) == KY_OK);
    CHECK(n == 0);
    // then each packet, with its connection (creature id + 1), byte for byte, once
    game::shots_on_receive_site(&ctx);
    sent->entity_id = 8;
    game::shots_on_receive_site(&ctx);
    CHECK(sent->entity_id == 8);   // the game's packet is left as it was
    CHECK(api->shot_take(server, out, 1, &n) == KY_OK);
    REQUIRE(n == 1);
    CHECK(out[0].connection == 8);
    CHECK(((cube_Projectile*)out[0].data)->entity_id == 7);
    CHECK(((cube_Projectile*)out[0].data)->velocity.x == 100.0f);
    CHECK(api->shot_take(server, out, 4, &n) == KY_OK);
    REQUIRE(n == 1);
    CHECK(((cube_Projectile*)out[0].data)->entity_id == 8);
    CHECK(api->shot_take(server, out, 4, &n) == KY_OK);
    CHECK(n == 0);
    // refusals
    CHECK(api->shot_take(server, out, 4, nullptr) == KY_E_INVALID_ARG);
    CHECK(api->shot_take(server, nullptr, 4, &n) == KY_E_INVALID_ARG);
    out[1].size = 8;
    CHECK(api->shot_take(server, out, 4, &n) == KY_E_INVALID_ARG);
    CHECK_MESSAGE(contains(game::last_refusal(), "out[1].size is 8"), game::last_refusal());
    out[1].size = sizeof out[1];
    // the queue keeps the newest 256
    for (int i = 0; i < 300; ++i) {
        sent->entity_id = i;
        game::shots_on_receive_site(&ctx);
    }
    std::vector<int64_t> ids;
    for (;;) {
        CHECK(api->shot_take(server, out, 4, &n) == KY_OK);
        for (uint32_t i = 0; i < n; ++i) ids.push_back(((cube_Projectile*)out[i].data)->entity_id);
        if (n < 4) break;
    }
    REQUIRE(ids.size() == 256);
    CHECK(ids.front() == 44);
    CHECK(ids.back() == 299);

    // projectile_push: outside a step refused; inside, one copy onto World+0x14 with the game's push
    std::vector<ProjectilePush> pushes;
    g_projectile_pushes = &pushes;
    uint8_t data[KY_SHOT_DATA_SIZE] = {};
    ((cube_Projectile*)data)->entity_id = 7;
    ((cube_Projectile*)data)->kind = 1;
    CHECK(api->projectile_push(server, data, sizeof data) == KY_E_PHASE);
    CHECK(api->projectile_push(server, data, 0x6F) == KY_E_INVALID_ARG);
    CHECK(api->projectile_push(server, nullptr, sizeof data) == KY_E_INVALID_ARG);
    static uint8_t sframe[0x3000];
    const uintptr_t sebp = (uintptr_t)sframe + 0x2C00;
    cube_StepOutput sout = {};
    *(cube_World**)(sebp - 0x2B18) = &g.gc->world;
    *(void**)(sebp - 0x2B28) = &sout;
    *(int32_t*)(sebp + 8) = 20;
    static std::function<void()> inside;
    std::vector<KyubuResult> results;
    inside = [&] {
        KyubuCpuContext c = {};
        c.ebp = (uint32_t)sebp;
        game::step_on_world_site(&c);
        results.push_back(api->projectile_push(server, data, sizeof data));
    };
    g_inside_step = [] { inside(); };
    step(&g.gc->world);
    g_inside_step = nullptr;
    REQUIRE(results.size() == 1);
    CHECK(results[0] == KY_OK);
    REQUIRE(pushes.size() == 1);
    CHECK(pushes[0].list == (char*)&g.gc->world + 0x14);
    CHECK(pushes[0].p.entity_id == 7);
    CHECK(pushes[0].p.kind == 1);

    g_projectile_pushes = nullptr;
    inside = nullptr;
    game::remove_world_step_hooks();
    game::reset_shots_for_test();
    game::force_primitive_for_test(game::Prim::player_shots, -1);
    game::force_primitive_for_test(game::Prim::world_step, -1);
}

namespace {
int g_applied = 0;
void __fastcall fake_apply_hit(cube_World*, void*, const cube_Hit*, void*, void*) { ++g_applied; }
}  // namespace

TEST_CASE("game-api: server_hits drops applyHit's second push of hitCreature's hit on a player, and passes every other call") {
    cube_World* w = alloc_zeroed<cube_World>();
    FakeWorld fake;
    fake.init(w);
    w->local_player = nullptr;                      // Server.exe's World
    fake.creatures[0]->data.hostile_type = 0;       // creature 1, a player
    fake.creatures[1]->data.hostile_type = 2;       // creature 2, a monster
    game::remove_server_hit_hooks();
    game::set_server_hits_next_for_test(fake_apply_hit);
    g_applied = 0;

    // hitCreature's Hit sits at ESP+0xC4 at the list site
    static uint8_t frame[0x200];
    KyubuCpuContext ctx = {};
    ctx.esp = (uint32_t)(uintptr_t)frame;
    cube_Hit* hit = (cube_Hit*)(frame + 0xC4);
    memset(hit, 0, sizeof *hit);
    hit->entity_id = 2;

    // a hit on the player: listed, then the applyHit call on the same Hit is dropped
    hit->target_id = 1;
    game::server_hits_on_list_site(&ctx);
    game::server_hits_apply_detour(w, nullptr, hit, nullptr, nullptr);
    CHECK(g_applied == 0);
    CHECK(game::server_hits_dropped() == 1);
    // the same Hit again without the list site (a later call): passed on
    game::server_hits_apply_detour(w, nullptr, hit, nullptr, nullptr);
    CHECK(g_applied == 1);

    // a hit on the monster: listed and applied
    hit->entity_id = 1;
    hit->target_id = 2;
    game::server_hits_on_list_site(&ctx);
    game::server_hits_apply_detour(w, nullptr, hit, nullptr, nullptr);
    CHECK(g_applied == 2);

    // a client's hit on the player, from the step's received list (another address): passed on
    hit->target_id = 1;
    game::server_hits_on_list_site(&ctx);
    cube_Hit received = *hit;
    game::server_hits_apply_detour(w, nullptr, &received, nullptr, nullptr);
    CHECK(g_applied == 3);
    // an unknown target: passed on, the game's applyHit returns by itself
    hit->target_id = 99;
    game::server_hits_on_list_site(&ctx);
    game::server_hits_apply_detour(w, nullptr, hit, nullptr, nullptr);
    CHECK(g_applied == 4);
    CHECK(game::server_hits_dropped() == 1);

    game::remove_server_hit_hooks();
    DeleteCriticalSection((CRITICAL_SECTION*)&w->lock);
    VirtualFree(w, 0, MEM_RELEASE);
}

// ------------------------------------------------------------------------------------- structures

namespace {

const std::string kStructDir = KYUBU_SOURCE_DIR "/tests/fixtures/structgen/";

structgen::Structure load_fixture(const char* name) {
    structgen::Structure s;
    std::string err;
    REQUIRE_MESSAGE(structgen::load_structure(kStructDir + name, &s, &err), err);
    return s;
}

// The tower of tests/unit/test_structgen_build.cpp, laid through the C builder calls: the base on the anchor, five floors, the roof.
struct TowerCtx {
    const KyubuApi* api = nullptr;
    int calls = 0;
    uint32_t last_attempt = 99;
    KyubuStructureBuilder* kept = nullptr;
    bool fail = false;
};
void KYUBU_CALL tower_gen(KyubuModHandle self, KyubuStructureBuilder* b, void* user) {
    auto* c = static_cast<TowerCtx*>(user);
    const KyubuApi* api = c->api;
    ++c->calls;
    c->kept = b;
    KyubuStructureAttempt at = {};
    at.size = sizeof at;
    REQUIRE(api->structure_builder_attempt(self, b, &at) == KY_OK);
    c->last_attempt = at.attempt;
    int32_t base = -1, floor = -1, up = -1, down = -1, top = -1;
    REQUIRE(api->structure_builder_piece(self, b, "tower_base", &base) == KY_OK);
    REQUIRE(api->structure_builder_piece(self, b, "tower_floor", &floor) == KY_OK);
    CHECK(api->structure_builder_piece(self, b, "no_such_piece", &top) == KY_E_NOT_FOUND);
    uint32_t fits = 0;
    REQUIRE(api->structure_builder_fits(self, b, uint32_t(base), at.anchor[0] - 2, at.anchor[1] - 2, at.anchor[2], 0, &fits) == KY_OK);
    CHECK(fits == (KY_FITS_FREE | KY_FITS_LIMITS));
    REQUIRE(api->structure_builder_place(self, b, uint32_t(base), at.anchor[0] - 2, at.anchor[1] - 2, at.anchor[2], 0, &top) == KY_OK);
    REQUIRE(api->structure_builder_fits(self, b, uint32_t(base), at.anchor[0] - 2, at.anchor[1] - 2, at.anchor[2], 0, &fits) == KY_OK);
    CHECK(fits == KY_FITS_LIMITS);   // it would overlap the base
    REQUIRE(api->structure_builder_connector(self, b, uint32_t(base), "up", &up) == KY_OK);
    for (int i = 0; i < 5; ++i) {
        uint32_t r = 9;
        REQUIRE(api->structure_builder_random(self, b, 4, &r) == KY_OK);
        CHECK(r < 4);
        REQUIRE(api->structure_builder_connector(self, b, uint32_t(floor), "down", &down) == KY_OK);
        REQUIRE(api->structure_builder_attach(self, b, uint32_t(top), uint32_t(up), uint32_t(floor), uint32_t(down), int32_t(r), &top) ==
                KY_OK);
        REQUIRE(api->structure_builder_connector(self, b, uint32_t(floor), "up", &up) == KY_OK);
    }
    uint32_t pairs[8] = {}, n = 0;
    REQUIRE(api->structure_builder_open(self, b, pairs, 4, &n) == KY_OK);
    CHECK(n == 1);
    CHECK(pairs[0] == uint32_t(top));
    CHECK(pairs[1] == uint32_t(up));
    CHECK(api->structure_builder_attach(self, b, uint32_t(top), uint32_t(up), uint32_t(floor), uint32_t(up), 0, nullptr) == KY_E_REFUSED);
    CHECK(api->structure_builder_cap(self, b, 99, 0, nullptr) == KY_E_NOT_FOUND);
    REQUIRE(api->structure_builder_cap(self, b, uint32_t(top), uint32_t(up), nullptr) == KY_OK);
    const KyubuBlock stone = {{90, 90, 90}, 1};
    REQUIRE(api->structure_builder_fill(self, b, at.anchor[0] - 3, at.anchor[1] - 3, at.anchor[2] - 1, at.anchor[0] + 3,
                                        at.anchor[1] + 3, at.anchor[2], &stone) == KY_OK);
    const char* params[] = {"light", "lantern"};
    KyubuStructureProp p = {};
    p.size = sizeof p;
    p.kind = "torch";
    p.pos[0] = at.anchor[0];
    p.pos[1] = at.anchor[1];
    p.pos[2] = at.anchor[2] + 1;
    p.box[0] = p.box[1] = p.box[2] = 1;
    p.params = params;
    p.param_count = 1;
    REQUIRE(api->structure_builder_prop(self, b, &p) == KY_OK);
    p.facing = 6;
    CHECK(api->structure_builder_prop(self, b, &p) == KY_E_INVALID_ARG);
    if (c->fail) api->structure_builder_fail(self, b, "asked to");
}

int32_t flat_ground(int32_t, int32_t) { return 40; }

}  // namespace

TEST_CASE("structures: props become objects, lights and spawns") {
    const structgen::Structure s = load_fixture("grow_set.structure.toml");
    const structgen::PropTable* chest = s.prop_table("chest");
    REQUIRE(chest);
    structgen::Prop p;
    p.kind = "chest";
    p.pos = {10, 20, 30};
    p.size = {1, 2, 1};
    p.facing = structgen::Dir::YPos;
    KyubuWorldgenObject o = {};
    std::string why;
    REQUIRE_MESSAGE(game::prop_to_object(p, chest, &o, &why), why);   // object = "chest" from the table
    CHECK(o.size == sizeof o);
    CHECK(o.type == 10);
    CHECK(o.state == 1);
    CHECK(o.rotation == 1);
    CHECK(o.box[0] == 2.0f);   // the cells are turned, the box is not
    CHECK(o.box[1] == 1.0f);
    CHECK(o.box[2] == 1.0f);
    CHECK(o.pos[0] == 10 * 65536 + 32768);
    CHECK(o.pos[1] == 21 * 65536);
    CHECK(o.pos[2] == 30 * 65536);
    p.params = {{"object", "door"}, {"state", "0"}, {"box", "2 1 3"}};
    REQUIRE(game::prop_to_object(p, chest, &o, &why));   // the prop's own params win
    CHECK(o.type == 1);
    CHECK(o.state == 0);
    CHECK(o.box[2] == 3.0f);
    p.params = {{"object", "sofa"}};
    CHECK_FALSE(game::prop_to_object(p, chest, &o, &why));
    CHECK_MESSAGE(contains(why, "sofa"), why);
    p.params = {{"object", "24"}, {"box", "1 1"}};
    CHECK_FALSE(game::prop_to_object(p, chest, &o, &why));
    // a light: the yellow torch by default
    p.params = {};
    p.facing = structgen::Dir::XNeg;
    KyubuWorldgenLight l = {};
    REQUIRE(game::prop_to_light(p, nullptr, &l, &why));
    CHECK(l.type == 54);
    CHECK(l.scale == 0.0625f);
    CHECK(l.flags == (KY_WG_LIGHT_LIT | KY_WG_LIGHT_SUPPORT));
    CHECK(l.rotation == 180.0f);
    p.params = {{"light", "red_torch"}, {"color", "1 0.5 0"}, {"support", "false"}};
    REQUIRE(game::prop_to_light(p, nullptr, &l, &why));
    CHECK(l.type == 51);
    CHECK(l.color[1] == 0.5f);
    CHECK(l.flags == KY_WG_LIGHT_LIT);
    p.params = {{"color", "5 0 0"}};
    CHECK_FALSE(game::prop_to_light(p, nullptr, &l, &why));
    // a spawn: the zone's level and +N unless given
    KyubuWorldgenSpawn sp = {};
    p.params = {{"entity", "52"}, {"dungeon", "true"}};
    p.facing = structgen::Dir::ZPos;
    REQUIRE(game::prop_to_spawn(p, nullptr, game::PropZone{KY_SIDE_SERVER, 7, 2}, &sp, &why));
    CHECK(sp.entity_type == 52);
    CHECK(sp.hostile_type == 1);
    CHECK(sp.level == 7);
    CHECK(sp.power_base == 2);
    CHECK(sp.appearance_flags == 0x1000);
    CHECK(sp.rotation == 0.0f);
    p.params = {{"entity", "52"}, {"level", "3"}, {"power", "4"}, {"elite", "true"}, {"hostile", "2"}};
    REQUIRE(game::prop_to_spawn(p, nullptr, game::PropZone{KY_SIDE_SERVER, 0, 0}, &sp, &why));
    CHECK(sp.level == 3);
    CHECK(sp.power_base == 4);
    CHECK(sp.appearance_flags == 0x200);
    CHECK(sp.hostile_type == 2);
    p.params = {{"entity", "52"}};
    REQUIRE(game::prop_to_spawn(p, nullptr, game::PropZone{KY_SIDE_SERVER, 0, 0}, &sp, &why));
    CHECK(sp.level == 1);   // a zone of level 0 gives 1
    // a model: 1/16 a voxel, lit by its blocks, the facing's quarter turns added to its yaw
    KyubuModelProp mp = {};
    std::string model;
    p.params = {{"model", "kd:banner"}};
    p.facing = structgen::Dir::XNeg;
    REQUIRE_MESSAGE(game::prop_to_model(p, nullptr, &mp, &model, &why), why);
    CHECK(model == "kd:banner");
    CHECK(std::string(mp.model) == "kd:banner");
    CHECK(mp.size == sizeof mp);
    CHECK(mp.scale == 0.0625f);
    CHECK(mp.flags == KY_PROP_BLOCK_LIGHT);
    CHECK(mp.opacity == 1.0f);
    CHECK(mp.yaw == doctest::Approx(3.14159265f));
    CHECK(mp.pos[0] == 10 * 65536 + 32768);
    CHECK(mp.pos[1] == 21 * 65536);
    CHECK(mp.pos[2] == 30 * 65536);
    p.params = {{"model", "kd:banner"}, {"scale", "0.15"}, {"yaw", "0.5"}, {"pivot", "1 2 3"}, {"glow", "true"}, {"shininess", "1"}};
    p.facing = structgen::Dir::ZPos;
    REQUIRE(game::prop_to_model(p, nullptr, &mp, &model, &why));
    CHECK(mp.scale == 0.15f);
    CHECK(mp.yaw == 0.5f);
    CHECK(mp.flags == (KY_PROP_PIVOT | KY_PROP_GLOW));
    CHECK(mp.pivot[2] == 3.0f);
    CHECK(mp.shininess == 1.0f);
    p.params = {{"model", "kd:banner"}, {"block_light", "false"}};
    REQUIRE(game::prop_to_model(p, nullptr, &mp, &model, &why));
    CHECK(mp.flags == 0u);
    p.params = {};
    CHECK_FALSE(game::prop_to_model(p, nullptr, &mp, &model, &why));
    CHECK(why == "no 'model' param");
    p.params = {{"model", "kd:banner"}, {"scale", "0"}};
    CHECK_FALSE(game::prop_to_model(p, nullptr, &mp, &model, &why));
    p.params = {{"model", "kd:banner"}, {"pivot", "1 2"}};
    CHECK_FALSE(game::prop_to_model(p, nullptr, &mp, &model, &why));
    p.params = {};
    CHECK_FALSE(game::prop_to_spawn(p, nullptr, game::PropZone{}, &sp, &why));
    p.params = {{"entity", "52"}, {"power", "5"}};
    CHECK_FALSE(game::prop_to_spawn(p, nullptr, game::PropZone{}, &sp, &why));
}

TEST_CASE("structures: a custom generator lays the tower through the builder calls") {
    TestMod m;
    const KyubuApi* api = api_table();
    game::StructureRegistry& reg = game::StructureRegistry::get();
    reg.clear();
    std::string err;
    REQUIRE_MESSAGE(reg.add(&m.mod, load_fixture("tower.structure.toml"), &err), err);
    CHECK_FALSE(reg.add(&m.mod, load_fixture("tower.structure.toml"), &err));   // the name is taken
    CHECK_MESSAGE(contains(err, "game-test:tower"), err);
    REQUIRE(reg.find("game-test:tower") == 0);
    const KyubuModHandle self = m.on(KY_SIDE_SERVER);
    TowerCtx ctx;
    ctx.api = api;
    CHECK(api->structure_register(self, "castle", tower_gen, &ctx) == KY_E_NOT_FOUND);
    CHECK(api->structure_register(self, nullptr, tower_gen, &ctx) == KY_E_INVALID_ARG);
    REQUIRE(api->structure_register(self, "tower", tower_gen, &ctx) == KY_OK);
    CHECK(reg.has_generator(0));
    game::LayoutInfo info;
    auto l = reg.layout(0, 77, 1000, 2000, flat_ground, nullptr, &info);
    REQUIRE(l);
    CHECK_FALSE(l->failed);
    CHECK_FALSE(info.cached);
    CHECK(info.attempts == 1);
    CHECK(ctx.calls == 1);
    CHECK(ctx.last_attempt == 0);
    CHECK(l->pieces.size() == 7);   // base, five floors, roof
    const structgen::Structure& s = reg.entry(0)->s;
    CHECK(structgen::validate_layout(s, *l).empty());
    for (size_t i = 1; i < l->pieces.size(); ++i) CHECK(l->pieces[i].pos.z > l->pieces[i - 1].pos.z);
    REQUIRE_FALSE(l->props.empty());
    const structgen::Prop& added = l->props.back();   // the generator's own prop comes last
    REQUIRE(game::prop_param(added, nullptr, "light"));
    CHECK(*game::prop_param(added, nullptr, "light") == "lantern");
    CHECK(game::prop_param(added, s.prop_table("torch"), "radius"));   // the table's params fill in
    // the same instance again: the cache, the generator not called
    auto again = reg.layout(0, 77, 1000, 2000, flat_ground, nullptr, &info);
    CHECK(info.cached);
    CHECK(again == l);
    CHECK(ctx.calls == 1);
    // the builder is good for its call only
    CHECK(api->structure_builder_fail(self, ctx.kept, "late") == KY_E_PHASE);
    uint32_t r = 0;
    CHECK(api->structure_builder_random(self, ctx.kept, 4, &r) == KY_E_PHASE);
    // a generator that fails every attempt: tried growth.layout_tries times (3), then failed
    ctx.fail = true;
    REQUIRE(api->structure_register(self, "tower", tower_gen, &ctx) == KY_OK);   // drops the cache
    CHECK(reg.cached() == 0);
    ctx.calls = 0;
    l = reg.layout(0, 77, 1000, 2000, flat_ground, nullptr, &info);
    REQUIRE(l);
    CHECK(l->failed);
    CHECK(ctx.calls == 3);
    CHECK(ctx.last_attempt == 2);
    // NULL: the grower again
    REQUIRE(api->structure_register(self, "tower", nullptr, nullptr) == KY_OK);
    CHECK_FALSE(reg.has_generator(0));
    reg.clear();
}

TEST_CASE("structures: a Lua generator lays the tower through the builder object") {
    Loader& l = L();
    const std::string saved_kyubu = l.kyubu_dir, saved_mods = l.mods_dir;
    const auto saved_host = l.host.host;
    const auto saved_mode = l.mode;
    const auto saved_phase = l.phase.load();
    const bool saved_dev = l.dev_mode;
    const std::string game_dir = temp_dir("lua-structures");
    l.kyubu_dir = game_dir + "/kyubu";
    l.mods_dir = game_dir + "/mods";
    l.host.host = KY_HOST_CLIENT;
    l.mode = KY_MODE_MENU_OR_SINGLEPLAYER;
    l.phase = KY_PHASE_PREINIT;
    const std::string mod = l.mods_dir + "/fx_struct_lua";
    REQUIRE(make_dirs(mod + "/scripts"));
    REQUIRE(make_dirs(mod + "/assets/structures/set_c"));
    std::error_code ec;
    std::filesystem::copy_file(kStructDir + "tower.structure.toml", mod + "/assets/structures/tower.structure.toml", ec);
    REQUIRE_FALSE(ec);
    for (const char* f : {"tower_base", "tower_floor", "tower_roof"})
        for (const char* ext : {".cub", ".piece.toml"}) {
            std::filesystem::copy_file(kStructDir + "set_c/" + f + ext, mod + "/assets/structures/set_c/" + f + ext, ec);
            REQUIRE_FALSE(ec);
        }
    REQUIRE(write_text(mod + "/mod.toml", "id = \"fx_struct_lua\"\nname = \"Structures from Lua\"\nversion = \"1.0.0\"\n"
                                          "kyubu = \"^1.0\"\nsides = [\"server\"]\ntrust = \"restricted\"\n"
                                          "description = \"Unit test: kyubu.structure_register.\"\n\n[scripts]\n"
                                          "server = \"scripts/server.lua\"\n"));
    REQUIRE(write_text(mod + "/scripts/server.lua", R"(
local function say(s) kyubu.info("fx_struct_lua: " .. s) end
local calls, kept, mode = 0, nil, "tower"
local function tower(b)
  calls = calls + 1
  kept = b
  local at = b:attempt()
  local r = {}
  local base, floor = b:piece("tower_base"), b:piece("tower_floor")
  local none, none_why = b:piece("no_such_piece")
  r[#r + 1] = "attempt=" .. at.attempt .. " anchor=" .. at.x .. "," .. at.y .. "," .. at.z
  r[#r + 1] = "missing=" .. tostring(none) .. "/" .. tostring(none_why)
  local free, within = b:fits(base, at.x - 2, at.y - 2, at.z)
  r[#r + 1] = "fits=" .. tostring(free) .. "," .. tostring(within)
  local top = b:place(base, at.x - 2, at.y - 2, at.z, 0)
  free, within = b:fits(base, at.x - 2, at.y - 2, at.z)
  r[#r + 1] = "again=" .. tostring(free) .. "," .. tostring(within)
  local up = b:connector(base, "up")
  local ranged = true
  for _ = 1, 5 do
    local turn = b:random(4)
    ranged = ranged and turn >= 0 and turn < 4 and turn == math.floor(turn)
    top = b:attach(top, up, floor, b:connector(floor, "down"), turn)
    up = b:connector(floor, "up")
  end
  r[#r + 1] = "ranged=" .. tostring(ranged)
  local open = b:open()
  r[#r + 1] = "open=" .. #open .. " match=" .. tostring(open[1].placed == top and open[1].connector == up)
  local no, no_why = b:attach(top, up, floor, up, 0)
  r[#r + 1] = "refused=" .. tostring(no) .. "/" .. tostring(no_why)
  local roof = b:cap(top, up)
  r[#r + 1] = "cap=" .. tostring(roof == top + 1)
  r[#r + 1] = "fill=" .. tostring(b:fill(at.x - 3, at.y - 3, at.z - 1, at.x + 3, at.y + 3, at.z, 1, 90, 90, 90))
  r[#r + 1] = "prop=" .. tostring(b:prop{kind = "torch", pos = {at.x, at.y, at.z + 1}, params = {light = "lantern"}})
  local bad = pcall(b.prop, b, {kind = "torch", pos = {at.x, at.y, at.z + 1}, facing = 6})
  r[#r + 1] = "bad_facing_raises=" .. tostring(not bad)
  if mode == "fail" then b:fail("asked to") end
  say("call " .. calls .. " " .. table.concat(r, " "))
  if mode == "error" then error("generator broke") end
end
local ok, why = kyubu.structure_register("castle", tower)
say("unknown=" .. tostring(ok) .. "/" .. tostring(why))
say("register=" .. tostring(kyubu.structure_register("tower", tower)))
kyubu.on("fx_struct_lua:late", function()
  local ok2, err = pcall(kept.fail, kept, "late")
  local text = tostring(err):gsub("^.-builder:", "builder:")
  say("late=" .. tostring(ok2) .. "/" .. text)
end)
local cycle = {tower = "fail", fail = "error", error = "grower", grower = "grower"}
kyubu.on("fx_struct_lua:mode", function()
  mode = cycle[mode]
  calls = 0
  if mode == "grower" then say("grower=" .. tostring(kyubu.structure_register("tower", nil)))
  else say("mode " .. mode .. " " .. tostring(kyubu.structure_register("tower", tower))) end
end)
)"));
    const uint64_t seq = Log::get().sequence();
    auto& mm = ModManager::get();
    mm.discover_and_resolve();
    game::structures_scan_begin();   // as the boot: each mod's structures as its package opens, then its script
    mm.load_native([](Mod* m) { game::structures_scan_mod(m); });
    game::structures_scan_end();
    LuaRuntime::get().load_all();
    Mod* m = mm.find("fx_struct_lua");
    REQUIRE(m);
    CHECK(m->state == ModState::Loaded);
    auto lines = [&](uint64_t from) {
        std::vector<std::string> v;
        for (auto& e : Log::get().since(from))
            if (contains(e.text, "fx_struct_lua: ") && !contains(e.text, "structures: fx_struct_lua"))   // the script's own lines
                v.push_back(e.text.substr(e.text.find("fx_struct_lua: ") + 15));
        return v;
    };
    std::vector<std::string> log = lines(seq);
    REQUIRE(log.size() == 2);
    CHECK_MESSAGE(log[0] == "unknown=nil/not found", log[0]);
    CHECK_MESSAGE(log[1] == "register=true", log[1]);
    game::StructureRegistry& reg = game::StructureRegistry::get();
    const int i = reg.find("fx_struct_lua:tower");
    REQUIRE(i >= 0);
    CHECK(reg.has_generator(size_t(i)));
    // a layout: the generator runs in the server VM
    uint64_t at = Log::get().sequence();
    game::LayoutInfo info;
    auto lay = reg.layout(size_t(i), 77, 1000, 2000, flat_ground, nullptr, &info);
    REQUIRE(lay);
    CHECK_FALSE(lay->failed);
    CHECK(info.attempts == 1);
    CHECK(lay->pieces.size() == 7);
    const structgen::Structure& s = reg.entry(size_t(i))->s;
    CHECK(structgen::validate_layout(s, *lay).empty());
    REQUIRE_FALSE(lay->props.empty());
    REQUIRE(game::prop_param(lay->props.back(), nullptr, "light"));
    CHECK(*game::prop_param(lay->props.back(), nullptr, "light") == "lantern");
    log = lines(at);
    REQUIRE(log.size() == 1);
    CHECK_MESSAGE(contains(log[0], "call 1 attempt=0 anchor=1000,2000,"), log[0]);
    CHECK_MESSAGE(contains(log[0], " missing=nil/not found fits=true,true again=false,true ranged=true open=1 match=true "
                                   "refused=nil/the connectors cannot meet cap=true fill=true prop=true bad_facing_raises=true"),
                  log[0]);
    // the builder after its call raises
    at = Log::get().sequence();
    Events::get().emit("fx_struct_lua:late", KY_SIDE_SERVER);
    log = lines(at);
    REQUIRE(log.size() == 1);
    CHECK_MESSAGE(contains(log[0], "late=false/builder:fail: the builder is good only inside its generator call"), log[0]);
    // b:fail on every attempt: tried growth.layout_tries times (3), then failed
    Events::get().emit("fx_struct_lua:mode", KY_SIDE_SERVER);
    CHECK(reg.cached() == 0);
    at = Log::get().sequence();
    lay = reg.layout(size_t(i), 77, 1000, 2000, flat_ground, nullptr, &info);
    REQUIRE(lay);
    CHECK(lay->failed);
    CHECK(info.attempts == 3);
    log = lines(at);
    REQUIRE(log.size() == 3);
    CHECK(contains(log[2], "call 3 attempt=2 "));
    // a Lua error fails the attempt (and is logged), as a fault would
    Events::get().emit("fx_struct_lua:mode", KY_SIDE_SERVER);
    at = Log::get().sequence();
    lay = reg.layout(size_t(i), 77, 1000, 2000, flat_ground, nullptr, &info);
    REQUIRE(lay);
    CHECK(lay->failed);
    bool error_logged = false;
    for (auto& e : Log::get().since(at)) error_logged = error_logged || contains(e.text, "generator broke");
    CHECK(error_logged);
    // nil: the grower again
    Events::get().emit("fx_struct_lua:mode", KY_SIDE_SERVER);
    CHECK_FALSE(reg.has_generator(size_t(i)));
    // a reload: the new script registers its own function
    l.dev_mode = true;
    CHECK(contains(LuaRuntime::get().reload(m), "reloaded fx_struct_lua"));
    CHECK(reg.has_generator(size_t(i)));
    lay = reg.layout(size_t(i), 78, 1000, 2000, flat_ground, nullptr, &info);
    REQUIRE(lay);
    CHECK_FALSE(lay->failed);
    CHECK(lay->pieces.size() == 7);

    reg.clear();
    l.mods_dir = temp_dir("lua-structures-empty");
    mm.discover_and_resolve();
    l.kyubu_dir = saved_kyubu;
    l.mods_dir = saved_mods;
    l.host.host = saved_host;
    l.mode = saved_mode;
    l.phase = saved_phase;
    l.dev_mode = saved_dev;
}

TEST_CASE("structures: a zone builds its instances before worldgen.zone; structure_find and structure_layout") {
    // test_structgen_stamp.cpp's), worldgen-api/Zone generation event (the order)
    ClientGame g;
    TestMod m;
    TerrainRig t;
    const KyubuApi* api = api_table();
    std::vector<WgWrite> writes;
    g_wg_writes = &writes;
    game::worldgen_set_block_for_test(wg_set);
    game::worldgen_terrain_fn_for_test(wt_height);
    g_wt_height = 20.5f;   // the ground at z 21
    game::force_primitive_for_test(game::Prim::structures, 1);
    t.w->seed = 26879;
    t.zone->zone_x = TerrainRig::zx;
    t.zone->zone_y = TerrainRig::zy;
    game::StructureRegistry& reg = game::StructureRegistry::get();
    reg.clear();
    structgen::Structure s = load_fixture("grow_set.structure.toml");
    s.def.placement.spacing = 1;   // one instance in every zone's square
    s.def.placement.chance_ppm = 1000000;
    std::string err;
    REQUIRE_MESSAGE(reg.add(&m.mod, std::move(s), &err), err);
    const KyubuSide side = game::worldgen_side();
    const KyubuModHandle self = m.on(side);
    // what the registry finds for the zone, with the rig's one region
    bool unsure = false;
    const auto ground = game::structures_ground(t.w, &unsure);
    const auto site = game::structures_site(t.w, &unsure);
    uint32_t skipped = 0;
    const auto list = reg.zone_instances(26879, TerrainRig::zx, TerrainRig::zy, ground, site, &unsure, &skipped);
    CHECK(skipped == 0);
    REQUIRE(list.size() >= 1);
    bool own = false;
    for (const auto& in : list) own = own || (in.anchor.x / 256 == TerrainRig::zx && in.anchor.y / 256 == TerrainRig::zy);
    CHECK(own);
    // a settlement record over the zone's square of 8 by 8 zones: no anchor in those zones
    cube_MissionData& rec = t.region->records[(TerrainRig::zx / 8 % 8) * 8 + TerrainRig::zy / 8 % 8];
    rec.place_category_id = 1;
    for (const auto& in : reg.zone_instances(26879, TerrainRig::zx, TerrainRig::zy, ground, site, &unsure, &skipped))
        CHECK((in.anchor.x / 256 / 8 != TerrainRig::zx / 8 || in.anchor.y / 256 / 8 != TerrainRig::zy / 8));
    rec.place_category_id = 0;
    // the build: structure.built for each instance, then worldgen.zone
    std::vector<std::string> order;
    std::vector<KyubuStructureBuiltData> built;
    const KyubuId b = Events::get().subscribe_internal("structure.built", side, 0, [&](KyubuEvent* ev) {
        REQUIRE(ev->data_size == sizeof(KyubuStructureBuiltData));
        built.push_back(*(KyubuStructureBuiltData*)ev->data);
        CHECK(std::string(built.back().id) == "game-test:grow_set");
        CHECK(game::in_worldgen());
        order.push_back("built");
    });
    const KyubuId z = Events::get().subscribe_internal("worldgen.zone", side, 0, [&](KyubuEvent*) { order.push_back("zone"); });
    game::worldgen_raise(t.w, t.zone);
    Events::get().unsubscribe(nullptr, b);
    Events::get().unsubscribe(nullptr, z);
    REQUIRE(built.size() == list.size());
    REQUIRE(order.size() == list.size() + 1);
    CHECK(order.back() == "zone");
    uint64_t blocks = 0;
    for (size_t i = 0; i < built.size(); ++i) {
        CHECK(built[i].anchor[0] == list[i].anchor.x);
        CHECK(built[i].anchor[1] == list[i].anchor.y);
        CHECK(built[i].zone_x == TerrainRig::zx);
        CHECK(built[i].zone == t.zone);
        blocks += built[i].blocks;
    }
    CHECK(blocks == writes.size());
    REQUIRE(!writes.empty());
    for (const WgWrite& w : writes) {
        CHECK(w.x >= t.bx(0));
        CHECK(w.x < t.bx(256));
        CHECK(w.y >= t.by(0));
        CHECK(w.y < t.by(256));
        CHECK(w.zone == t.zone);
    }
    // the layouts are kept: the same zone again writes the same blocks from the cache
    CHECK(reg.cached() == list.size());
    const std::vector<WgWrite> first = writes;
    writes.clear();
    game::worldgen_raise(t.w, t.zone);
    REQUIRE(writes.size() == first.size());
    for (size_t i = 0; i < writes.size(); ++i) CHECK((writes[i].x == first[i].x && writes[i].y == first[i].y && writes[i].z == first[i].z));
    game::LayoutInfo info;
    reg.layout(list[0].structure, 26879, list[0].anchor.x, list[0].anchor.y, ground, &unsure, &info);
    CHECK(info.cached);
    // structure_find and structure_layout, inside the event
    game::worldgen_scope_for_test(t.w, t.zone, [&] {
        KyubuStructureInstance out[64] = {};
        for (auto& o : out) o.size = sizeof o;
        uint32_t n = 0;
        const int32_t cx = t.bx(128), cy = t.by(128);
        REQUIRE(api->structure_find(self, nullptr, cx, cy, 600, out, 64, &n) == KY_OK);
        REQUIRE(n >= 9);
        CHECK(n <= 64);
        int64_t last = -1;
        for (uint32_t i = 0; i < n; ++i) {
            CHECK(std::string(out[i].id) == "game-test:grow_set");
            CHECK(out[i].flags == 0);
            CHECK(out[i].anchor[2] == 21);   // surface: the ground
            const int64_t dx = out[i].anchor[0] - cx, dy = out[i].anchor[1] - cy;
            CHECK(dx * dx + dy * dy >= last);
            last = dx * dx + dy * dy;
        }
        CHECK(api->structure_find(self, "game-test:nothing", cx, cy, 600, out, 64, &n) == KY_E_NOT_FOUND);
        CHECK(api->structure_find(self, nullptr, cx, cy, -1, out, 64, &n) == KY_E_INVALID_ARG);
        CHECK(api->structure_find(self, nullptr, cx, cy, 600, out, 64, nullptr) == KY_E_INVALID_ARG);
        // at the region's edge: the neighbour region is not loaded, its anchors are unchecked
        REQUIRE(api->structure_find(self, nullptr, 32768 * 256, t.by(128), 300, out, 64, &n) == KY_OK);
        bool unchecked = false, checked = false;
        for (uint32_t i = 0; i < n && i < 64; ++i) {
            if (out[i].anchor[0] < 32768 * 256) {
                CHECK(out[i].flags == KY_INSTANCE_UNCHECKED);
                CHECK(out[i].anchor[2] == 0);
                unchecked = true;
            } else {
                checked = checked || out[i].flags == 0;
            }
        }
        CHECK(unchecked);
        CHECK(checked);
        // the layout of the nearest
        REQUIRE(api->structure_find(self, "game-test:grow_set", cx, cy, 600, out, 1, &n) == KY_OK);
        KyubuStructureLayout lay = {};
        lay.size = sizeof lay;
        KyubuStructurePiece pieces[32];
        for (auto& p : pieces) p.size = sizeof p;
        uint32_t count = 0;
        REQUIRE(api->structure_layout(self, "game-test:grow_set", out[0].anchor[0], out[0].anchor[1], &lay, pieces, 32, &count) == KY_OK);
        auto l = reg.layout(0, 26879, out[0].anchor[0], out[0].anchor[1], ground, &unsure, nullptr);
        REQUIRE(l);
        CHECK(count == l->pieces.size());
        CHECK(lay.piece_count == l->pieces.size());
        CHECK(lay.prop_count == l->props.size());
        CHECK(lay.box_min[2] == l->bounds.min.z);
        CHECK(std::string(pieces[0].name) == reg.entry(0)->s.pieces[l->pieces[0].piece].name);
        CHECK(api->structure_layout(self, "game-test:grow_set", out[0].anchor[0] + 1, out[0].anchor[1], &lay, pieces, 32, &count) ==
              KY_E_NOT_FOUND);
        lay.size = 4;
        CHECK(api->structure_layout(self, "game-test:grow_set", out[0].anchor[0], out[0].anchor[1], &lay, pieces, 32, &count) ==
              KY_E_INVALID_ARG);
    });
    reg.clear();
    game::force_primitive_for_test(game::Prim::structures, -1);
    game::worldgen_terrain_fn_for_test(nullptr);
    game::worldgen_set_block_for_test(nullptr);
    g_wg_writes = nullptr;
}

TEST_CASE("structures: props that become models are one group a structure instance and zone, drawn on Cube.exe only") {
    PropRig r;
    TerrainRig t;
    std::vector<WgWrite> writes;
    g_wg_writes = &writes;
    game::worldgen_set_block_for_test(wg_set);
    game::worldgen_terrain_fn_for_test(wt_height);
    g_wt_height = 20.5f;
    game::force_primitive_for_test(game::Prim::structures, 1);
    t.w->seed = 26879;
    t.zone->zone_x = TerrainRig::zx;
    t.zone->zone_y = TerrainRig::zy;
    game::StructureRegistry& reg = game::StructureRegistry::get();
    auto build = [&](const char* model) {
        reg.clear();
        structgen::Structure s = load_fixture("grow_set.structure.toml");
        s.def.placement.spacing = 1;
        s.def.placement.chance_ppm = 1000000;
        for (structgen::PropTable& pt : s.def.props)
            if (pt.kind == "chest") {
                pt.becomes = structgen::PropBecomes::Model;
                pt.params = {{"model", model}, {"scale", "0.1"}};
                pt.choices.clear();
            }
        std::string err;
        REQUIRE_MESSAGE(reg.add(&r.m.mod, std::move(s), &err), err);
    };
    build("game-test:box");
    game::worldgen_raise(t.w, t.zone);
    const unsigned first = game::model_prop_count_for_test();
    CHECK(first > 0);
    game::worldgen_raise(t.w, t.zone);   // the zone made again: its groups replaced, not added to
    CHECK(game::model_prop_count_for_test() == first);
    // a model the registry does not hold: the structure still builds, the log names it, nothing is drawn
    game::model_props_world_exit();
    build("game-test:never-added");
    const uint64_t seq = Log::get().sequence();
    game::worldgen_raise(t.w, t.zone);
    CHECK(game::model_prop_count_for_test() == 0);
    bool named = false;
    for (auto& e : Log::get().since(seq)) named = named || (contains(e.text, "game-test:grow_set") && contains(e.text, "game-test:never-added"));
    CHECK(named);
    CHECK_FALSE(writes.empty());
    // Server.exe: skipped
    build("game-test:box");
    const auto saved = L().host.host;
    L().host.host = KY_HOST_SERVER;
    game::worldgen_raise(t.w, t.zone);
    L().host.host = saved;
    CHECK(game::model_prop_count_for_test() == 0);

    reg.clear();
    game::force_primitive_for_test(game::Prim::structures, -1);
    game::worldgen_terrain_fn_for_test(nullptr);
    game::worldgen_set_block_for_test(nullptr);
    g_wg_writes = nullptr;
}

// The climate the claim tests give every zone, instead of the game's (worldgen_climate_fn_for_test); `g_climate_known` false: the
// records are not made.
structgen::SiteClimate g_climate;
bool g_climate_known = true;
bool test_climate(cube_World*, int32_t, int32_t, structgen::SiteClimate* out) {
    *out = g_climate;
    return g_climate_known;
}

TEST_CASE("structures: a vanilla_dungeon structure takes a dungeon site: the game's dungeon skipped, the instance built") {
    // replay worldgen-claim-0720)
    ClientGame g;
    TestMod m;
    TerrainRig t;
    const KyubuApi* api = api_table();
    std::vector<WgWrite> writes;
    g_wg_writes = &writes;
    game::worldgen_set_block_for_test(wg_set);
    game::worldgen_terrain_fn_for_test(wt_height);
    g_wt_height = 20.5f;
    g_climate = {};   // temperature 0.5: normal
    g_climate_known = true;
    game::worldgen_climate_fn_for_test(test_climate);
    game::force_primitive_for_test(game::Prim::structures, 1);
    game::force_primitive_for_test(game::Prim::worldgen_site, 1);
    t.w->seed = 26879;
    const int32_t zx = TerrainRig::zx, zy = TerrainRig::zy;
    t.zone->zone_x = zx;
    t.zone->zone_y = zy;
    cube_RegionCell& cell = t.region->cells[(zx % 64) * 64 + zy % 64];
    cell.kind = 3;
    cell.style = 2;   // catacombs
    cell.level = 7;
    cell.rarity = 2;
    game::StructureRegistry& reg = game::StructureRegistry::get();
    reg.clear();
    // no claimer: the game builds its dungeon
    CHECK_FALSE(reg.has_claimers());
    CHECK_FALSE(game::claim_skips_for_test(t.w, t.zone, t.bx(32), t.by(32), false));
    structgen::Structure s = load_fixture("grow_set.structure.toml");
    s.def.placement = structgen::Placement{};
    s.def.placement.mode = structgen::PlacementMode::VanillaDungeon;
    constexpr uint32_t kNormal = 1u << structgen::kBiomeNormal;
    s.def.placement.biomes = kNormal;
    s.def.placement.weight = structgen::kMaxPoolWeight;   // 100 against the game's 4: it takes this zone
    s.def.growth.reach = 200;   // into the zones around the dungeon zone
    std::string err;
    REQUIRE_MESSAGE(reg.add(&m.mod, std::move(s), &err), err);
    CHECK(reg.has_claimers());
    auto& placement = const_cast<structgen::Structure&>(reg.entry(0)->s).def.placement;
    // the detour's decision: kind 3 with large 0 is skipped; the palace call, another cell kind, a filtered style are not
    CHECK(game::claim_skips_for_test(t.w, t.zone, t.bx(32), t.by(32), false));
    CHECK_FALSE(game::claim_skips_for_test(t.w, t.zone, t.bx(32), t.by(32), true));
    cell.kind = 5;
    CHECK_FALSE(game::claim_skips_for_test(t.w, t.zone, t.bx(32), t.by(32), false));
    cell.kind = 3;
    placement.biomes = 1u << structgen::kBiomeSnow;   // the site is normal
    CHECK_FALSE(game::claim_skips_for_test(t.w, t.zone, t.bx(32), t.by(32), false));
    g_climate.temperature = 0.1f;   // a snow site
    CHECK(game::claim_skips_for_test(t.w, t.zone, t.bx(32), t.by(32), false));
    g_climate = {};
    placement.biomes = kNormal;
    g_climate_known = false;   // no climate records: the game builds its dungeon
    CHECK_FALSE(game::claim_skips_for_test(t.w, t.zone, t.bx(32), t.by(32), false));
    g_climate_known = true;
    // a zone of a region that is not loaded: no claim
    CHECK_FALSE(game::claim_skips_for_test(t.w, t.zone, (zx + 64) * 256 + 32, t.by(32), false));
    const game::StructureEntry* e = game::structures_claimed(t.w, zx, zy);
    REQUIRE(e);
    CHECK(e->id == "game-test:grow_set");
    // the claim the zone finds: its own, anchored at its centre, with the cell's level and +N
    bool unsure = false;
    const auto cells = game::structures_cells(t.w, &unsure);
    const auto here = reg.zone_claims(26879, zx, zy, cells);
    REQUIRE(here.size() == 1);
    CHECK(here[0].claim.zx == zx);
    CHECK(here[0].claim.x == zx * 256 + 128);
    CHECK(here[0].claim.y == zy * 256 + 128);
    CHECK(here[0].claim.cell.level == 7);
    CHECK(here[0].claim.cell.rarity == 2);
    CHECK_FALSE(unsure);
    // the grid instances list none of it
    const auto ground = game::structures_ground(t.w, &unsure);
    const auto site = game::structures_site(t.w, &unsure);
    CHECK(reg.zone_instances(26879, zx, zy, ground, site, &unsure, nullptr).empty());
    // the build at the zone site: structure.built for the claimed instance, its blocks in the zone
    const KyubuSide side = game::worldgen_side();
    std::vector<KyubuStructureBuiltData> built;
    const KyubuId b = Events::get().subscribe_internal("structure.built", side, 0, [&](KyubuEvent* ev) {
        built.push_back(*(KyubuStructureBuiltData*)ev->data);
    });
    game::worldgen_raise(t.w, t.zone);
    REQUIRE(built.size() == 1);
    CHECK(built[0].anchor[0] == zx * 256 + 128);
    CHECK(built[0].anchor[1] == zy * 256 + 128);
    CHECK(built[0].anchor[2] == 21);
    CHECK(std::string(built[0].id) == "game-test:grow_set");
    CHECK(built[0].level == 7);   // the claimed dungeon's
    // structure_find lists the claim at the anchor structure.built gave, so the mods that find a den (its lights, its commands)
    // find it at the same place
    game::worldgen_scope_for_test(t.w, t.zone, [&] {
        const KyubuModHandle self_h = m.on(game::worldgen_side());
        KyubuStructureInstance out[4] = {};
        for (auto& o : out) o.size = sizeof o;
        uint32_t n = 0;
        REQUIRE(api->structure_find(self_h, "game-test:grow_set", zx * 256 + 128, zy * 256 + 128, 4, out, 4, &n) == KY_OK);
        REQUIRE(n == 1);
        CHECK(out[0].anchor[0] == zx * 256 + 128);
        CHECK(out[0].anchor[1] == zy * 256 + 128);
        CHECK(out[0].anchor[2] == built[0].anchor[2]);
        CHECK(out[0].flags == 0);
    });
    REQUIRE(!writes.empty());
    CHECK(built[0].blocks == writes.size());
    for (const WgWrite& w : writes) CHECK((w.x >= t.bx(0) && w.x < t.bx(256) && w.y >= t.by(0) && w.y < t.by(256)));
    // the zones around it (one region) build their part from the same layout; the nine write the whole layout once
    const auto l = reg.layout(0, 26879, zx * 256 + 128, zy * 256 + 128, ground, &unsure, nullptr);
    REQUIRE(l);
    REQUIRE_FALSE(l->failed);
    uint64_t total = 0;
    for (int32_t dx = -1; dx <= 1; ++dx)
        for (int32_t dy = -1; dy <= 1; ++dy) {
            writes.clear();
            built.clear();
            t.zone->zone_x = zx + dx;
            t.zone->zone_y = zy + dy;
            game::worldgen_raise(t.w, t.zone);
            const structgen::Area a = structgen::zone_area(zx + dx, zy + dy);
            CHECK(built.size() == 1);   // reach 200 from the centre: the area overlaps all nine
            for (const WgWrite& w : writes) CHECK((w.x >= a.x0 && w.x < a.x1 && w.y >= a.y0 && w.y < a.y1));
            total += writes.size();
        }
    // two zones away: nothing
    built.clear();
    t.zone->zone_x = zx + 2;
    game::worldgen_raise(t.w, t.zone);
    CHECK(built.empty());
    Events::get().unsubscribe(nullptr, b);
    uint64_t whole = 0;
    const structgen::Area all{int64_t(zx - 1) * 256, int64_t(zy - 1) * 256, int64_t(zx + 2) * 256, int64_t(zy + 2) * 256};
    structgen::stamp_area(reg.entry(0)->s, *l, all, [&](int32_t, int32_t, int32_t, structgen::Block) { ++whole; }, nullptr);
    CHECK(total == whole);
    t.zone->zone_x = zx;
    t.zone->zone_y = zy;
    // worldgen_site reports the claim, not the game's dungeon
    const KyubuModHandle self = m.on(side);
    game::worldgen_scope_for_test(t.w, t.zone, [&] {
        KyubuWorldgenSite ws = {};
        ws.size = sizeof ws;
        REQUIRE(api->worldgen_site(self, &ws) == KY_OK);
        CHECK((ws.flags & KY_SITE_DUNGEON) == 0);
        CHECK((ws.flags & KY_SITE_STRUCTURE) != 0);
        REQUIRE(ws.structure);
        CHECK(std::string(ws.structure) == "game-test:grow_set");
        CHECK(ws.cell_kind == 3);
        CHECK(ws.cell_level == 7);
        CHECK(ws.cell_power == 2);
        placement.biomes = 1u << structgen::kBiomeDesert;   // the site is normal: it stays the game's
        ws = {};
        ws.size = sizeof ws;
        REQUIRE(api->worldgen_site(self, &ws) == KY_OK);
        CHECK(ws.flags == KY_SITE_DUNGEON);
        CHECK(ws.structure == nullptr);
    });
    // a claimed dungeon's spawn: the cell's level and +N, the dungeon flag by default
    structgen::Prop p;
    p.kind = "guard";
    p.params = {{"entity", "52"}};
    KyubuWorldgenSpawn sp = {};
    std::string why;
    REQUIRE(game::prop_to_spawn(p, nullptr, game::PropZone{KY_SIDE_SERVER, 7, 2, true}, &sp, &why));
    CHECK(sp.level == 7);
    CHECK(sp.power_base == 2);
    CHECK(sp.appearance_flags == 0x1000u);
    p.params.push_back({"dungeon", "false"});
    REQUIRE(game::prop_to_spawn(p, nullptr, game::PropZone{KY_SIDE_SERVER, 7, 2, true}, &sp, &why));
    CHECK(sp.appearance_flags == 0u);
    // site titles: from the dungeon's area record alone (the map's copy, any region): kind 14, centred on the dungeon zone, with the
    // cell's style and level; only a claimer with a title, and its filters
    cube_MissionData rec = {};
    rec.place_category_id = 14;
    rec.origin_x = uint64_t(zx * 256 + 128) << 16;
    rec.origin_y = uint64_t(zy * 256 + 128) << 16;
    rec.style = 2;   // catacombs, as the cell
    rec.area_level = 7;
    rec.seed = 1602;
    int32_t rzx = 0, rzy = 0;
    REQUIRE(game::structures_record_zone(&rec, &rzx, &rzy));
    CHECK(rzx == zx);
    CHECK(rzy == zy);
    placement.biomes = kNormal;
    CHECK(game::structures_titled(t.w, &rec) == nullptr);   // no title
    placement.title = "@ Cellar";
    CHECK(game::structures_titled(t.w, &rec) == reg.entry(0));
    cube_MissionData distant = rec;   // a region that is not loaded: the record is enough
    distant.origin_x = uint64_t((zx + 64) * 256 + 128) << 16;
    CHECK(game::structures_titled(t.w, &distant) == reg.entry(0));
    cube_MissionData other = rec;
    other.place_category_id = 1;   // a settlement
    CHECK(game::structures_titled(t.w, &other) == nullptr);
    CHECK_FALSE(game::structures_record_zone(&other, &rzx, &rzy));
    other = rec;
    other.origin_x = uint64_t(0x1000000) << 16;   // past the world's edge
    CHECK_FALSE(game::structures_record_zone(&other, &rzx, &rzy));
    placement.biomes = 1u << structgen::kBiomeDesert;   // the site is normal: it stays the game's
    CHECK(game::structures_titled(t.w, &rec) == nullptr);
    placement.biomes = kNormal;
    g_climate_known = false;
    CHECK(game::structures_titled(t.w, &rec) == nullptr);
    g_climate_known = true;
    placement.has_level = true;
    placement.level_min = 10;
    placement.level_max = 20;
    CHECK(game::structures_titled(t.w, &rec) == nullptr);   // level 7
    placement.has_level = false;
    CHECK(game::structures_title_text("@ Cellar", L"Andar") == L"Andar Cellar");
    CHECK(game::structures_title_text("Crypt of @", L"Andar") == L"Crypt of Andar");
    CHECK(game::structures_title_text("The Pit", L"Andar") == L"The Pit");
    CHECK(game::structures_title_text("K\xc3\xb6nig @", L"Andar") == L"K\u00f6nig Andar");
    {
        // site names in sentences: a sentence's variables, as a game std::map<wstring, wstring>; the forms that
        // start with '@scenery_' and hold the random name are found in key order, a form without it and another variable are not
        struct Node {
            std_tree_node n;
            std_wstring key;
            std_wstring value;
        };
        static_assert(offsetof(Node, key) == game::kTreeElementOffset, "a tree node's element follows its 0x10-byte header");
        std::wstring long_key = L"@scenery_singular", long_value = L"Catacombs of Kurmi";
        auto set = [](std_wstring& s, const std::wstring& text) {
            s = {};
            s.size = uint32_t(text.size());
            if (text.size() < 8) {
                s.capacity = 7;
                std::copy(text.begin(), text.end(), s.bx.buf);
            } else {
                s.capacity = uint32_t(text.size());
                s.bx.ptr = const_cast<wchar_t*>(text.c_str());
            }
        };
        Node head = {}, a = {}, b = {}, c = {}, d = {};
        head.n.isnil = 1;
        head.n.color = 1;
        set(a.key, L"@name");
        set(a.value, L"Kurmi");             // the leader's name: not a scenery form
        set(b.key, L"@scenery_a");
        set(b.value, L"Kurmi");             // a form whose text is only the name
        set(c.key, long_key);
        set(c.value, long_value);
        set(d.key, L"@scenery_z");
        set(d.value, L"castle");            // no '@' in the dictionary's form
        // b is the root, a its left, c its right, d the right of c
        for (Node* x : {&a, &b, &c, &d}) x->n.left = x->n.right = &head.n;
        b.n.parent = &head.n;
        b.n.left = &a.n;
        b.n.right = &c.n;
        a.n.parent = c.n.parent = &b.n;
        c.n.right = &d.n;
        d.n.parent = &c.n;
        head.n.parent = &b.n;
        head.n.left = &a.n;
        head.n.right = &d.n;
        std_map vars = {&head.n, 4};
        bool bad = false;
        std::vector<std_wstring*> forms = game::structures_scenery_forms(&vars, L"@scenery_", L"Kurmi", &bad);
        CHECK(!bad);
        CHECK(forms.size() == 2);
        CHECK((forms.size() == 2 && forms[0] == &b.value && forms[1] == &c.value));
        CHECK(game::structures_scenery_forms(&vars, L"@scenery_", L"Andar", &bad).empty());
        CHECK(!bad);
        Node empty = {};
        empty.n.isnil = 1;
        empty.n.left = empty.n.right = empty.n.parent = &empty.n;
        std_map none = {&empty.n, 0};
        CHECK(game::structures_scenery_forms(&none, L"@scenery_", L"Kurmi", &bad).empty());
        CHECK(!bad);
        c.n.right = nullptr;                // a broken node: nothing is returned, and the walk says so
        CHECK(game::structures_scenery_forms(&vars, L"@scenery_", L"Kurmi", &bad).empty());
        CHECK(bad);
        c.n.right = &d.n;
        bad = false;
        d.n.parent = &d.n;                  // a cycle: d's successor search climbs from d to itself forever
        d.n.right = &head.n;
        CHECK(game::structures_scenery_forms(&vars, L"@scenery_", L"Kurmi", &bad).empty());
        CHECK(bad);
        CHECK(game::structures_scenery_forms(nullptr, L"@scenery_", L"Kurmi", &bad).empty());
    }
    // site areas: after region_generate, the claimed site's record (in the region's 8 x 8, its square's slot)
    // is widened so its footprint lies where the quest tag shows; another record, or a site the game keeps, is left alone
    cube_MissionData& area = t.region->records[(zx / 8 % 8) * 8 + zy / 8 % 8];
    area = rec;
    area.size = 150.0f;
    cube_MissionData& town = t.region->records[0];
    town.place_category_id = 1;
    town.size = 600.0f;
    placement.area = 330;
    CHECK(game::structures_widen_areas(t.w, zx / 64, zy / 64) == 1);
    CHECK(area.size == 400.0f);
    CHECK(town.size == 600.0f);
    CHECK(game::structures_widen_areas(t.w, zx / 64, zy / 64) == 0);   // already wide: once is enough
    area.size = 150.0f;
    cell.kind = 5;   // the palace stays the game's
    CHECK(game::structures_widen_areas(t.w, zx / 64, zy / 64) == 0);
    CHECK(area.size == 150.0f);
    cell.kind = 3;
    placement.biomes = 1u << structgen::kBiomeOcean;   // a site no structure's pool holds
    CHECK(game::structures_widen_areas(t.w, zx / 64, zy / 64) == 0);
    placement.biomes = kNormal;
    placement.area = 0;   // unset: the corner of the reach square, 200 x sqrt(2) = 283, so ceil(283 / 0.8269) = 343
    CHECK(game::structures_widen_areas(t.w, zx / 64, zy / 64) == 1);
    CHECK(area.size == 343.0f);
    CHECK(game::structures_widen_areas(t.w, zx / 64 + 1, zy / 64) == 0);   // a region that is not loaded
    reg.clear();
    game::force_primitive_for_test(game::Prim::worldgen_site, -1);
    game::force_primitive_for_test(game::Prim::structures, -1);
    game::worldgen_terrain_fn_for_test(nullptr);
    game::worldgen_climate_fn_for_test(nullptr);
    game::worldgen_set_block_for_test(nullptr);
    g_wg_writes = nullptr;
}

TEST_CASE("game-api: item_define takes consumable and pet item keys, refuses the game's own and a model of another mod") {
    ClientGame g;
    TestMod m, other;
    other.mod.id = "game-test-other";
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT), server = m.on(KY_SIDE_SERVER), client2 = other.on(KY_SIDE_CLIENT);
    game::on_world_enter();
    game::force_primitive_for_test(game::Prim::mod_items, 1);
    game::mod_items_no_hooks_for_test(true);
    game::mod_items().clear();

    KyubuItemDef d = {};
    d.size = sizeof d;
    d.type = 1;
    d.sub_type = 64;
    d.material = KY_ITEM_MATERIAL_ANY;
    d.name = "Red Dragon Egg";
    d.model = "game-test:egg-red";

    const uint64_t seq = Log::get().sequence();
    CHECK(api->item_define(server, &d) == KY_E_SIDE);
    CHECK(logged_lines(seq, "item_define refused", "client-only") == 1);
    CHECK(game::mod_items().empty());

    CHECK(api->item_define(client, &d) == KY_OK);
    const auto def = game::mod_items().find(1, 64, 0);
    REQUIRE(def.has_value());
    CHECK(def->name == "Red Dragon Egg");
    CHECK(def->model == "game-test:egg-red");
    CHECK(def->mod == "game-test");
    CHECK(api->item_define(client, &d) == KY_OK);   // the same mod again replaces
    CHECK(game::mod_items().size() == 1);

    // the game's own consumable and another type are refused
    KyubuItemDef bomb = d;
    bomb.sub_type = 5;
    CHECK(api->item_define(client, &bomb) == KY_E_INVALID_ARG);
    CHECK(logged_lines(seq, "item_define refused", "the game names consumable sub_type 5") == 1);
    bomb.type = 3;
    bomb.sub_type = 64;
    CHECK(api->item_define(client, &bomb) == KY_E_INVALID_ARG);
    bomb.type = 25;
    CHECK(api->item_define(client, &bomb) == KY_E_INVALID_ARG);
    CHECK(game::mod_items().size() == 1);

    // a pet item: any sub_type, with a material, and a name only
    KyubuItemDef pet = {};
    pet.size = sizeof pet;
    pet.type = 19;
    pet.sub_type = 101;
    pet.material = 1;
    pet.name = "Black Dragon";
    CHECK(api->item_define(client, &pet) == KY_OK);
    CHECK(game::mod_items().find(19, 101, 1).has_value());
    CHECK(!game::mod_items().find(19, 101, 0).has_value());
    pet.sub_type = 24;   // the game's own Egg pet
    CHECK(api->item_define(client, &pet) == KY_OK);

    // a bad name, a missing name and model, a model of another namespace, a short def, a null def
    KyubuItemDef bad = d;
    bad.sub_type = 66;
    bad.name = "";
    CHECK(api->item_define(client, &bad) == KY_E_INVALID_ARG);
    bad.name = "caf\xC3\xA9";
    CHECK(api->item_define(client, &bad) == KY_E_INVALID_ARG);
    bad.name = nullptr;
    bad.model = nullptr;
    CHECK(api->item_define(client, &bad) == KY_E_INVALID_ARG);
    bad.model = "someone-else:egg";
    CHECK(api->item_define(client, &bad) == KY_E_NAMESPACE);
    bad.model = "game-test:egg";
    bad.size = 4;
    CHECK(api->item_define(client, &bad) == KY_E_INVALID_ARG);
    CHECK(api->item_define(client, nullptr) == KY_E_INVALID_ARG);
    CHECK(!game::mod_items().find(1, 66, 0).has_value());

    // another mod cannot take a key that is held
    KyubuItemDef taken = d;
    taken.model = "game-test-other:egg-red";
    CHECK(api->item_define(client2, &taken) == KY_E_CONFLICT);
    // a build without the mapping
    game::force_primitive_for_test(game::Prim::mod_items, 0);
    CHECK(api->item_define(client, &d) == KY_E_UNAVAILABLE);

    game::mod_items().clear();
    game::mod_items_no_hooks_for_test(false);
    game::force_primitive_for_test(game::Prim::mod_items, -1);
}

namespace {
int32_t KYUBU_CALL use_test_fn(const KyubuItemUse*, void*) { return 1; }
}  // namespace

TEST_CASE("game-api: item_on_use sets the callback of a key the mod defined and refuses the rest") {
    ClientGame g;
    TestMod m, other;
    other.mod.id = "game-test-other";
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT), server = m.on(KY_SIDE_SERVER), client2 = other.on(KY_SIDE_CLIENT);
    game::on_world_enter();
    game::force_primitive_for_test(game::Prim::mod_items, 1);
    game::force_primitive_for_test(game::Prim::item_use, 1);
    game::mod_items_no_hooks_for_test(true);
    game::mod_items().clear();

    KyubuItemDef d = {};
    d.size = sizeof d;
    d.type = 1;
    d.sub_type = 64;
    d.material = KY_ITEM_MATERIAL_ANY;
    d.name = "Red Dragon Egg";
    REQUIRE(api->item_define(client, &d) == KY_OK);

    const uint64_t seq = Log::get().sequence();
    CHECK(api->item_on_use(server, 1, 64, KY_ITEM_MATERIAL_ANY, use_test_fn, nullptr) == KY_E_SIDE);
    CHECK(logged_lines(seq, "item_on_use refused", "client-only") == 1);
    CHECK(api->item_on_use(client, 1, 64, KY_ITEM_MATERIAL_ANY, use_test_fn, nullptr) == KY_OK);
    CHECK(game::mod_items().find(1, 64, 0)->on_use == use_test_fn);
    // a key this mod did not define, another mod's key, a type that is not used from the bags
    CHECK(api->item_on_use(client, 1, 65, KY_ITEM_MATERIAL_ANY, use_test_fn, nullptr) == KY_E_NOT_FOUND);
    CHECK(api->item_on_use(client, 1, 64, 0, use_test_fn, nullptr) == KY_E_NOT_FOUND);
    CHECK(api->item_on_use(client2, 1, 64, KY_ITEM_MATERIAL_ANY, use_test_fn, nullptr) == KY_E_CONFLICT);
    CHECK(api->item_on_use(client, 19, 101, KY_ITEM_MATERIAL_ANY, use_test_fn, nullptr) == KY_E_INVALID_ARG);
    CHECK(api->item_on_use(client, 1, 64, 300, use_test_fn, nullptr) == KY_E_INVALID_ARG);
    CHECK(game::mod_items().find(1, 64, 0)->on_use == use_test_fn);
    // fn NULL removes it
    CHECK(api->item_on_use(client, 1, 64, KY_ITEM_MATERIAL_ANY, nullptr, nullptr) == KY_OK);
    CHECK(game::mod_items().find(1, 64, 0)->on_use == nullptr);
    // a build without the mapping
    game::force_primitive_for_test(game::Prim::item_use, 0);
    CHECK(api->item_on_use(client, 1, 64, KY_ITEM_MATERIAL_ANY, use_test_fn, nullptr) == KY_E_UNAVAILABLE);

    game::mod_items().clear();
    game::mod_items_no_hooks_for_test(false);
    game::force_primitive_for_test(game::Prim::mod_items, -1);
    game::force_primitive_for_test(game::Prim::item_use, -1);
}

// ---- the rider flags, the ride rule and the riding bar (the in-game checks are probes flag-flying, flag-disarmed,
// flag-unseen, pet-ride-rule and riding-bar)

TEST_CASE("game-api: creature_set_flags takes the rider flags, UNSEEN from the server side only, and each side keeps the other's bits") {
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT), server = m.on(KY_SIDE_SERVER);
    game::on_world_enter();
    step(&g.gc->world);
    for (game::Prim p : {game::Prim::creature_flying, game::Prim::creature_disarmed, game::Prim::creature_unseen}) game::force_primitive_for_test(p, 1);
    game::creature_flags_world_exit();

    cube_Creature* player = g.fake.creatures[0];   // the client side owns it
    KyubuCreature hc = 0, hs = 0;
    REQUIRE(api->creature_find(client, (int64_t)player->id, &hc) == KY_OK);
    REQUIRE(api->creature_find(server, (int64_t)player->id, &hs) == KY_OK);

    CHECK(api->creature_set_flags(client, hc, KY_CREATURE_FLYING | KY_CREATURE_DISARMED) == KY_OK);
    CHECK(game::creature_flags_of(player->id) == (uint32_t)(KY_CREATURE_FLYING | KY_CREATURE_DISARMED));
    KyubuCreatureInfo info = {};
    info.size = sizeof info;
    REQUIRE(api->creature_get(client, hc, &info) == KY_OK);
    CHECK(info.flags == (uint32_t)(KY_CREATURE_FLYING | KY_CREATURE_DISARMED));
    // UNSEEN is the server side's: the client side is refused, with the rest of its flags untouched
    CHECK(api->creature_set_flags(client, hc, KY_CREATURE_FLYING | KY_CREATURE_UNSEEN) == KY_E_SIDE);
    CHECK(game::creature_flags_of(player->id) == (uint32_t)(KY_CREATURE_FLYING | KY_CREATURE_DISARMED));
    // the server side sets UNSEEN on a creature the client side owns, and only that bit
    CHECK(api->creature_set_flags(server, hs, KY_CREATURE_UNSEEN) == KY_OK);
    CHECK(game::creature_flags_of(player->id) == (uint32_t)(KY_CREATURE_FLYING | KY_CREATURE_DISARMED | KY_CREATURE_UNSEEN));
    CHECK(api->creature_set_flags(server, hs, KY_CREATURE_UNSEEN | KY_CREATURE_FLYING) == KY_E_SIDE);
    // the client side replaces its own bits and leaves UNSEEN; the server side clears UNSEEN and leaves the rest
    CHECK(api->creature_set_flags(client, hc, KY_CREATURE_FLYING) == KY_OK);
    CHECK(game::creature_flags_of(player->id) == (uint32_t)(KY_CREATURE_FLYING | KY_CREATURE_UNSEEN));
    CHECK(api->creature_set_flags(server, hs, 0) == KY_OK);
    CHECK(game::creature_flags_of(player->id) == (uint32_t)KY_CREATURE_FLYING);
    // the server side may not clear what is not there on a creature it does not own
    CHECK(api->creature_set_flags(server, hs, 0) == KY_E_SIDE);
    CHECK(api->creature_set_flags(client, hc, 0) == KY_OK);
    CHECK(game::creature_flags_of(player->id) == 0u);
    // a bit whose primitive is unavailable is refused, the others still work
    game::force_primitive_for_test(game::Prim::creature_flying, 0);
    CHECK(api->creature_set_flags(client, hc, KY_CREATURE_FLYING) == KY_E_UNAVAILABLE);
    CHECK(api->creature_set_flags(client, hc, KY_CREATURE_DISARMED) == KY_OK);
    CHECK(api->creature_set_flags(client, hc, 0) == KY_OK);
    game::creature_flags_world_exit();
    for (game::Prim p : {game::Prim::creature_flying, game::Prim::creature_disarmed, game::Prim::creature_unseen}) game::force_primitive_for_test(p, -1);
}

TEST_CASE("game-api: KY_CREATURE_FLYING keeps the vertical velocity the mod wrote across the step's gravity, and the fall start follows the height") {
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT);
    game::on_world_enter();
    step(&g.gc->world);
    game::force_primitive_for_test(game::Prim::creature_flying, 1);
    game::creature_flags_world_exit();
    cube_Creature* player = g.fake.creatures[0];
    cube_Creature* other = g.fake.creatures[1];
    KyubuCreature h = 0;
    REQUIRE(api->creature_find(client, (int64_t)player->id, &h) == KY_OK);
    REQUIRE(api->creature_set_flags(client, h, KY_CREATURE_FLYING) == KY_OK);
    auto at = [](cube_Creature* c) { return (uint32_t)(uintptr_t)c; };

    player->data.velocity = {1.0f, 2.0f, 5.0f};
    player->data.pos = {0, 0, (int64_t)(12.5 * 65536)};
    player->fall_start_height = 99.0f;
    // gravityStartSite reads the creature from the frame; ESI is only the creature from there on (gravityEndSite)
    alignas(8) uint8_t frame[0x2C00] = {};
    uint8_t* const ebp = frame + sizeof frame - 16;
    uint32_t* const slot = (uint32_t*)(ebp - 0x2B14);
    KyubuCpuContext ctx = {};
    ctx.ebp = (uint32_t)(uintptr_t)ebp;
    ctx.esi = 0xDEAD0000;
    *slot = at(player);
    game::flying_on_gravity_site(&ctx);
    ctx.esi = at(player);
    player->data.velocity.z = 5.0f - 30.0f * 0.016f;   // the game's gravity of the step
    game::flying_on_gravity_end_site(&ctx);
    CHECK(player->data.velocity.z == 5.0f);
    CHECK(player->data.velocity.x == 1.0f);
    CHECK(player->fall_start_height == 12.5f);
    // a second end site without a start does nothing
    player->data.velocity.z = 1.0f;
    game::flying_on_gravity_end_site(&ctx);
    CHECK(player->data.velocity.z == 1.0f);

    // a creature without the flag falls as the game says
    other->data.velocity.z = 5.0f;
    *slot = at(other);
    ctx.esi = at(other);
    game::flying_on_gravity_site(&ctx);
    other->data.velocity.z = 4.0f;
    game::flying_on_gravity_end_site(&ctx);
    CHECK(other->data.velocity.z == 4.0f);

    // the flag cleared: the next step's gravity stands
    REQUIRE(api->creature_set_flags(client, h, 0) == KY_OK);
    player->data.velocity.z = 5.0f;
    *slot = at(player);
    ctx.esi = at(player);
    game::flying_on_gravity_site(&ctx);
    player->data.velocity.z = 4.5f;
    game::flying_on_gravity_end_site(&ctx);
    CHECK(player->data.velocity.z == 4.5f);
    game::creature_flags_world_exit();
    game::force_primitive_for_test(game::Prim::creature_flying, -1);
}

TEST_CASE("game-api: KY_CREATURE_NO_DESPAWN raises the despawn distance and clearing it puts the old one back") {
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT);
    game::on_world_enter();
    step(&g.gc->world);
    for (game::Prim p : {game::Prim::creature_flags, game::Prim::creature_no_despawn}) game::force_primitive_for_test(p, 1);
    game::creature_flags_world_exit();

    cube_Creature* player = g.fake.creatures[0];   // the client side owns it
    player->despawn_distance = 200.0f;
    KyubuCreature h = 0;
    REQUIRE(api->creature_find(client, (int64_t)player->id, &h) == KY_OK);
    CHECK(api->creature_set_flags(client, h, KY_CREATURE_NO_DESPAWN) == KY_OK);
    CHECK(player->despawn_distance > 1.0e8f);
    // set again with another bit: the old distance is still the one kept
    CHECK(api->creature_set_flags(client, h, KY_CREATURE_NO_DESPAWN | KY_CREATURE_UNSTOPPABLE) == KY_OK);
    CHECK(api->creature_set_flags(client, h, KY_CREATURE_UNSTOPPABLE) == KY_OK);
    CHECK(player->despawn_distance == 200.0f);
    // clearing a creature that never had the bit leaves the field alone
    player->despawn_distance = 50.0f;
    CHECK(api->creature_set_flags(client, h, 0) == KY_OK);
    CHECK(player->despawn_distance == 50.0f);
    // unavailable: refused, nothing written
    game::force_primitive_for_test(game::Prim::creature_no_despawn, 0);
    CHECK(api->creature_set_flags(client, h, KY_CREATURE_NO_DESPAWN) == KY_E_UNAVAILABLE);
    CHECK(player->despawn_distance == 50.0f);
    game::creature_flags_world_exit();
    for (game::Prim p : {game::Prim::creature_flags, game::Prim::creature_no_despawn}) game::force_primitive_for_test(p, -1);
}

TEST_CASE("game-api: KY_CREATURE_DISARMED sets the build-mode byte for the attacks block and puts it back at the block's end") {
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT);
    game::on_world_enter();
    step(&g.gc->world);
    game::force_primitive_for_test(game::Prim::creature_disarmed, 1);
    game::creature_flags_world_exit();
    cube_Creature* player = g.fake.creatures[0];
    g.gc->player = player;
    KyubuCreature h = 0;
    REQUIRE(api->creature_find(client, (int64_t)player->id, &h) == KY_OK);
    KyubuCpuContext ctx = {};
    ctx.edi = (uint32_t)(uintptr_t)g.gc;

    // not flagged: the byte is not touched
    g.gc->build_mode = 0;
    game::disarmed_on_attack_site(&ctx);
    CHECK(g.gc->build_mode == 0);
    game::disarmed_on_attack_end_site(&ctx);
    CHECK(g.gc->build_mode == 0);
    // flagged: 1 through the block, then what it was
    REQUIRE(api->creature_set_flags(client, h, KY_CREATURE_DISARMED) == KY_OK);
    game::disarmed_on_attack_site(&ctx);
    CHECK(g.gc->build_mode == 1);
    game::disarmed_on_attack_end_site(&ctx);
    CHECK(g.gc->build_mode == 0);
    // a player already in build mode stays in it
    g.gc->build_mode = 1;
    game::disarmed_on_attack_site(&ctx);
    game::disarmed_on_attack_end_site(&ctx);
    CHECK(g.gc->build_mode == 1);
    // an end site without a start does nothing
    g.gc->build_mode = 0;
    game::disarmed_on_attack_end_site(&ctx);
    CHECK(g.gc->build_mode == 0);
    game::creature_flags_world_exit();
    game::force_primitive_for_test(game::Prim::creature_disarmed, -1);
}

namespace {
struct EraseLog {
    std::vector<std::pair<void*, void*>> calls;   // (map, node)
};
EraseLog* g_erase_log = nullptr;
void* __fastcall test_map_erase(void* map, void*, void** out, void* node) {
    if (g_erase_log) g_erase_log->calls.push_back({map, node});
    if (out) *out = nullptr;
    return nullptr;
}
}  // namespace

TEST_CASE("game-api: KY_CREATURE_UNSEEN cuts the first-target scan and erases the entry from each living hostile creature's threat map") {
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle server = m.on(KY_SIDE_SERVER);
    game::on_world_enter();
    step(&g.gc->world);
    game::force_primitive_for_test(game::Prim::creature_unseen, 1);
    game::creature_flags_world_exit();
    cube_Creature* player = g.fake.creatures[0];
    cube_Creature* wolf = g.fake.creatures[1];
    wolf->data.hostile_type = cube_HostileType_HOSTILE;
    wolf->data.hp = 100.0f;
    KyubuCreature hs = 0;
    REQUIRE(api->creature_find(server, (int64_t)player->id, &hs) == KY_OK);
    auto at = [](cube_Creature* c) { return (uint32_t)(uintptr_t)c; };

    // the scan: a candidate with the flag gets a squared distance no scan accepts; another is untouched
    KyubuCpuContext ctx = {};
    ctx.ebx = at(player);
    ctx.xmm[2].f32[0] = 25.0f;
    game::unseen_on_scan_site(&ctx);
    CHECK(ctx.xmm[2].f32[0] == 25.0f);
    REQUIRE(api->creature_set_flags(server, hs, KY_CREATURE_UNSEEN) == KY_OK);
    game::unseen_on_scan_site(&ctx);
    CHECK(ctx.xmm[2].f32[0] >= 1.0e29f);
    ctx.xmm[2].f32[0] = 25.0f;
    ctx.ebx = at(wolf);
    game::unseen_on_scan_site(&ctx);
    CHECK(ctx.xmm[2].f32[0] == 25.0f);

    // the pass: the wolf's map holds the player (id 1) and another id; only the player's node is erased
    IdFloatMap threat;
    threat.set(&wolf->threat, {{1, 3.5f}, {7, 1.0f}});
    EraseLog log;
    g_erase_log = &log;
    CHECK(game::unseen_erase_pass(&g.gc->world, test_map_erase) == 1u);
    REQUIRE(log.calls.size() == 1);
    CHECK(log.calls[0].first == (void*)&wolf->threat);
    CHECK(log.calls[0].second == (void*)&threat.nodes[0]);
    // a dead wolf, a friendly creature, and no entry: nothing is erased
    log.calls.clear();
    wolf->data.hp = 0.0f;
    CHECK(game::unseen_erase_pass(&g.gc->world, test_map_erase) == 0u);
    wolf->data.hp = 100.0f;
    wolf->data.hostile_type = cube_HostileType_FRIENDLY;
    CHECK(game::unseen_erase_pass(&g.gc->world, test_map_erase) == 0u);
    wolf->data.hostile_type = cube_HostileType_HOSTILE;
    threat.set(&wolf->threat, {{7, 1.0f}});
    CHECK(game::unseen_erase_pass(&g.gc->world, test_map_erase) == 0u);
    // the flag cleared: no pass at all
    threat.set(&wolf->threat, {{1, 3.5f}});
    REQUIRE(api->creature_set_flags(server, hs, 0) == KY_OK);
    CHECK(game::unseen_erase_pass(&g.gc->world, test_map_erase) == 0u);
    CHECK(log.calls.empty());
    g_erase_log = nullptr;
    game::creature_flags_world_exit();
    game::force_primitive_for_test(game::Prim::creature_unseen, -1);
}

namespace {
int g_rule_calls = 0;
KyubuRideQuery g_rule_last = {};
int32_t g_rule_answer = 1;
int32_t KYUBU_CALL test_ride_rule(const KyubuRideQuery* q, void*) {
    ++g_rule_calls;
    g_rule_last = *q;
    return g_rule_answer;
}
}  // namespace

TEST_CASE("game-api: pet_ride_rule lets a mod say yes to the game's ride test for a race, told the local player's companion") {
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT), server = m.on(KY_SIDE_SERVER);
    TestMod other;
    other.mod.id = "game-test-2";
    const KyubuModHandle client2 = other.on(KY_SIDE_CLIENT);
    game::on_world_enter();
    step(&g.gc->world);
    game::force_primitive_for_test(game::Prim::pet_ride, 1);
    REQUIRE(api->pet_ride_rule != nullptr);
    game::riding_drop_mod("game-test");
    game::riding_drop_mod("game-test-2");
    g_rule_calls = 0;

    CHECK(api->pet_ride_rule(server, 101, test_ride_rule, nullptr) == KY_E_SIDE);
    CHECK(api->pet_ride_rule(client, 5, test_ride_rule, nullptr) == KY_E_INVALID_ARG);
    CHECK(api->pet_ride_rule(client, 300, test_ride_rule, nullptr) == KY_E_INVALID_ARG);
    CHECK(!game::ride_rule_exists(101));
    // no rule: no answer
    CHECK(!game::ride_allows(101));
    CHECK(api->pet_ride_rule(client, 101, test_ride_rule, nullptr) == KY_OK);
    CHECK(game::ride_rule_exists(101));
    CHECK(api->pet_ride_rule(client2, 101, test_ride_rule, nullptr) == KY_E_CONFLICT);

    // the local player's companion of race 101: a pet whose owner is the player (the fake player is creatures[0], id 1)
    cube_Creature* player = g.fake.creatures[0];
    cube_Creature* pet = g.fake.creatures[1];
    g.gc->world.local_player = player;
    pet->data.hostile_type = cube_HostileType_PET;
    pet->data.parent_owner = player->id;
    pet->data.entity_type = 101;
    g_rule_answer = 1;
    CHECK(game::ride_allows(101));
    CHECK(g_rule_calls == 1);
    CHECK(g_rule_last.race == 101);
    CHECK(g_rule_last.pet_id == (int64_t)pet->id);
    CHECK(g_rule_last.pet != 0);
    // a no is no
    g_rule_answer = 0;
    CHECK(!game::ride_allows(101));
    CHECK(g_rule_calls == 2);
    // another race has no rule: nothing is asked
    CHECK(!game::ride_allows(55));
    CHECK(g_rule_calls == 2);
    // no companion of that race (another owner, or another race): still asked, with no pet
    g_rule_answer = 1;
    pet->data.parent_owner = player->id + 1;
    CHECK(game::ride_allows(101));
    CHECK(g_rule_last.pet == 0);
    CHECK(g_rule_last.pet_id == 0);
    pet->data.parent_owner = player->id;
    pet->data.entity_type = 19;
    CHECK(game::ride_allows(101));
    CHECK(g_rule_last.pet == 0);

    // fn NULL removes it; another mod may then take the type; a mod's rules end with it
    CHECK(api->pet_ride_rule(client, 101, nullptr, nullptr) == KY_OK);
    CHECK(!game::ride_rule_exists(101));
    CHECK(!game::ride_allows(101));
    CHECK(api->pet_ride_rule(client2, 101, test_ride_rule, nullptr) == KY_OK);
    game::riding_drop_mod("game-test-2");
    CHECK(!game::ride_rule_exists(101));
    // a build without the mapping
    game::force_primitive_for_test(game::Prim::pet_ride, 0);
    CHECK(api->pet_ride_rule(client, 101, test_ride_rule, nullptr) == KY_E_UNAVAILABLE);
    game::force_primitive_for_test(game::Prim::pet_ride, -1);
    g_rule_calls = 0;
}

TEST_CASE("game-api: creature_stamina_get and _set read and write the player's stamina bar, on the client side") {
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT), server = m.on(KY_SIDE_SERVER);
    game::on_world_enter();
    step(&g.gc->world);
    game::force_primitive_for_test(game::Prim::creature_stamina, 1);
    REQUIRE(api->creature_stamina_get != nullptr);
    REQUIRE(api->creature_stamina_set != nullptr);
    cube_Creature* player = g.fake.creatures[0];
    KyubuCreature hc = 0, hs = 0;
    REQUIRE(api->creature_find(client, (int64_t)player->id, &hc) == KY_OK);
    REQUIRE(api->creature_find(server, (int64_t)player->id, &hs) == KY_OK);
    player->stamina = 0.75f;
    player->riding_stamina = 0.5f;

    float v = -1.0f;
    CHECK(api->creature_stamina_get(client, hc, &v) == KY_OK);
    CHECK(v == 0.75f);
    CHECK(api->creature_stamina_get(client, hc, nullptr) == KY_E_INVALID_ARG);
    CHECK(api->creature_stamina_set(client, hc, 0.25f) == KY_OK);
    CHECK(player->stamina == 0.25f);
    CHECK(player->riding_stamina == 0.5f);   // the drops under the pet are another value
    CHECK(api->creature_stamina_set(client, hc, 0.0f) == KY_OK);
    CHECK(player->stamina == 0.0f);
    CHECK(api->creature_stamina_set(client, hc, 1.0f) == KY_OK);
    CHECK(player->stamina == 1.0f);
    for (float bad : {1.5f, -0.1f, std::nanf("")}) CHECK(api->creature_stamina_set(client, hc, bad) == KY_E_INVALID_ARG);
    CHECK(player->stamina == 1.0f);
    CHECK(api->creature_stamina_get(server, hs, &v) == KY_E_SIDE);
    CHECK(api->creature_stamina_set(server, hs, 0.5f) == KY_E_SIDE);
    CHECK(player->stamina == 1.0f);

    game::force_primitive_for_test(game::Prim::creature_stamina, 0);
    CHECK(api->creature_stamina_set(client, hc, 0.3f) == KY_E_UNAVAILABLE);
    game::force_primitive_for_test(game::Prim::creature_stamina, -1);
}

namespace {
float __fastcall section4_hp_twice(cube_Creature* c, void*) { return 100.0f + (float)c->data.level; }
float KYUBU_CALL section4_double_slimes(const KyubuMaxHpQuery* q, float hp, void* user) {
    ++*static_cast<int*>(user);
    return q->hostile_type == 1 ? hp * 2.0f : hp;
}
float KYUBU_CALL section4_bad_rule(const KyubuMaxHpQuery*, float, void*) { return -1.0f; }
int KYUBU_CALL section4_tag(const KyubuNameTagQuery* q, const char* text, char* out, uint32_t cap, void*) {
    snprintf(out, cap, "%s (%d)", text, (int)q->id);
    return 1;
}
}  // namespace

TEST_CASE("game-api: creature stats, enmity, experience, the max hp rule, the name tag rule and the 1.6 motion members") {
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle server = m.on(KY_SIDE_SERVER);
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT);
    game::on_world_enter();
    step(&g.gc->world);
    const game::Prim prims[] = {game::Prim::creature_stats, game::Prim::creature_enemy, game::Prim::creature_xp,
                                game::Prim::creature_max_hp, game::Prim::creature_name_tag, game::Prim::creature_detail,
                                game::Prim::creature_state};
    for (game::Prim p : prims) game::force_primitive_for_test(p, 1);
    cube_Creature* a = g.fake.creatures[0];
    cube_Creature* b = g.fake.creatures[1];
    KyubuCreature ha = 0, hb = 0;
    REQUIRE(api->creature_find(server, (int64_t)a->id, &ha) == KY_OK);
    REQUIRE(api->creature_find(server, (int64_t)b->id, &hb) == KY_OK);

    // stats and enmity: the game's functions (stand-ins here)
    b->data.level = 4;
    b->data.skills[1] = 3;
    KyubuCreatureStats st = {};
    st.size = sizeof st;
    REQUIRE(api->creature_stats_get(server, hb, &st) == KY_OK);
    CHECK(st.damage == 14.0f);
    CHECK(st.armor == 24.0f);
    CHECK(st.resistance == 34.0f);
    CHECK(st.riding_speed == 3.0f);
    st.size = 4;
    CHECK(api->creature_stats_get(server, hb, &st) == KY_E_INVALID_ARG);
    a->data.hostile_type = 0;
    b->data.hostile_type = 1;
    int32_t enemy = -1;
    REQUIRE(api->creature_is_enemy(server, ha, hb, &enemy) == KY_OK);
    CHECK(enemy == 1);
    REQUIRE(api->creature_is_enemy(server, ha, ha, &enemy) == KY_OK);
    CHECK(enemy == 0);
    CHECK(api->creature_is_enemy(server, ha, hb, nullptr) == KY_E_INVALID_ARG);

    // experience: added, then the game's level-up
    b->data.current_xp = 10;
    REQUIRE(api->creature_xp_add(server, hb, 150) == KY_OK);
    CHECK(b->data.level == 5);
    CHECK(b->data.current_xp == 60);
    CHECK(api->creature_xp_add(server, hb, 0) == KY_E_INVALID_ARG);
    CHECK(api->creature_xp_add(server, hb, std::numeric_limits<int32_t>::max()) == KY_E_INVALID_ARG);

    // the motion members
    b->data.physics_flags = 0x25;   // ground, wall and a bit that is not told
    b->data.flags = 0x11;           // climbing and gliding
    b->hit_flash = 0.5f;
    b->stealth = 0.25f;
    b->data.body_roll = 7.0f;
    b->pet_id = 1;
    KyubuCreatureState s = {};
    s.size = sizeof s;
    REQUIRE(api->creature_state_get(server, hb, &s) == KY_OK);
    CHECK(s.contact == (KY_CONTACT_GROUND | KY_CONTACT_WALL));
    CHECK(s.moves == (KY_MOVE_CLIMBING | KY_MOVE_GLIDING));
    CHECK(s.hit_flash == 0.5f);
    CHECK(s.stealth == 0.25f);
    CHECK(s.body_roll == 7.0f);
    s.fields = KY_STATE_HIT_FLASH | KY_STATE_STEALTH | KY_STATE_BODY_ROLL;
    s.hit_flash = 1.0f;
    s.stealth = 0.0f;
    s.body_roll = -3.0f;
    REQUIRE(api->creature_state_set(server, hb, &s) == KY_OK);
    CHECK(b->hit_flash == 1.0f);
    CHECK(b->stealth == 0.0f);
    CHECK(b->data.body_roll == -3.0f);
    s.stealth = 2.0f;
    CHECK(api->creature_state_set(server, hb, &s) == KY_E_INVALID_ARG);
    KyubuCreatureInfo info = {};
    info.size = sizeof info;
    REQUIRE(api->creature_get(server, hb, &info) == KY_OK);
    CHECK(info.pet_id == 1);

    // the max hp rule: applied once per mod, a bad result ignored, gone with NULL
    game::set_max_hp_next_for_test(&section4_hp_twice);
    int calls = 0;
    b->data.level = 3;
    CHECK(game::max_hp_detour(b, nullptr) == 103.0f);
    REQUIRE(api->creature_max_hp_rule(server, section4_double_slimes, &calls) == KY_OK);
    REQUIRE(api->creature_max_hp_rule(client, section4_double_slimes, &calls) == KY_OK);
    CHECK(game::max_hp_detour(b, nullptr) == 206.0f);
    CHECK(calls == 1);
    REQUIRE(api->creature_max_hp_rule(server, section4_bad_rule, nullptr) == KY_OK);
    CHECK(game::max_hp_detour(b, nullptr) == 103.0f);
    REQUIRE(api->creature_max_hp_rule(server, nullptr, nullptr) == KY_OK);
    REQUIRE(api->creature_max_hp_rule(client, nullptr, nullptr) == KY_OK);
    CHECK(game::max_hp_detour(b, nullptr) == 103.0f);
    game::set_max_hp_next_for_test(nullptr);

    // the name tag rule: client only; the site's string argument is replaced
    CHECK(api->creature_name_tag_rule(server, section4_tag, nullptr) == KY_E_SIDE);
    REQUIRE(api->creature_name_tag_rule(client, section4_tag, nullptr) == KY_OK);
    std_wstring line = {};
    std::memcpy(line.bx.buf, L"Dog", 4 * sizeof(wchar_t));
    line.size = 3;
    line.capacity = 7;
    cube_Creature* holder = b;
    uintptr_t stack[32] = {};
    stack[1] = (uintptr_t)&line;
    stack[0x38 / 4] = (uintptr_t)&holder;
    KyubuCpuContext ctx = {};
    ctx.esp = (uint32_t)(uintptr_t)stack;
    game::name_tag_on_site(&ctx);
    const std_wstring* shown = reinterpret_cast<const std_wstring*>(stack[1]);
    REQUIRE(shown != &line);
    REQUIRE(shown->capacity >= 8);
    CHECK(std::wstring(shown->bx.ptr, shown->size) == L"Dog (" + std::to_wstring((int)b->id) + L")");
    REQUIRE(api->creature_name_tag_rule(client, nullptr, nullptr) == KY_OK);
    stack[1] = (uintptr_t)&line;
    game::name_tag_on_site(&ctx);
    CHECK(stack[1] == (uintptr_t)&line);

    for (game::Prim p : prims) game::force_primitive_for_test(p, 0);
    CHECK(api->creature_stats_get(server, hb, &st) == KY_E_UNAVAILABLE);
    CHECK(api->creature_max_hp_rule(server, nullptr, nullptr) == KY_E_UNAVAILABLE);
    for (game::Prim p : prims) game::force_primitive_for_test(p, -1);
}

// ---- drawing ----------------------------------------------------------------------

namespace {

struct AfterLog {
    int calls = 0;
    uint32_t flags = 0;
    KyubuResult model = KY_OK;
    const KyubuApi* api = nullptr;
    KyubuModHandle h = nullptr;
};
void KYUBU_CALL after_cb(const KyubuDrawFrame* f, void* user) {
    AfterLog* d = static_cast<AfterLog*>(user);
    ++d->calls;
    d->flags = f->flags;
    const float w[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    d->model = d->api->render_model_draw(d->h, f, 3, w, 1.0f);
}

void CW_FASTCALL fake_lighting(cube_World*, void*, const cube_LongVector3*, float* s0, float* s1, float* s2, float* front, float* back, float* fog) {
    float* const out[6] = {s0, s1, s2, front, back, fog};
    for (int i = 0; i < 6; ++i)
        for (int k = 0; k < 4; ++k) out[i][k] = 0.1f * (i + 1);
}
void CW_FASTCALL fake_render(void*, void*) {}
std::vector<cube_ParticleData> g_pushed;
void CW_FASTCALL fake_push(void*, void*, const cube_ParticleData* p) { g_pushed.push_back(*p); }

struct VisualLog {
    int draws = 0;
    float matrix[16] = {};
    float colour[4] = {};
    uint8_t mode = 0;
    uint32_t time = 0;
    std::vector<float> opacity;
    std::vector<bool> zwrite;
    const cube_Creature* creature = nullptr;
    int model = 0;
    int slot = -1;
} g_vis;
void vis_draw(void* record, const uint32_t* args) {
    ++g_vis.draws;
    std::memcpy(g_vis.matrix, reinterpret_cast<const void*>(args[1]), sizeof g_vis.matrix);
    std::memcpy(g_vis.colour, reinterpret_cast<const void*>(args[5]), sizeof g_vis.colour);
    g_vis.mode = g_vis.creature->data.current_mode;
    g_vis.time = reinterpret_cast<const uint32_t*>(record)[1];
    reinterpret_cast<uint32_t*>(record)[8] = 77;   // the draw eases the record: it must be put back
}
void vis_opacity(void*, float o) { g_vis.opacity.push_back(o); }
void vis_zwrite(bool on) { g_vis.zwrite.push_back(on); }
void* vis_model(int32_t slot) {
    g_vis.slot = slot;
    return &g_vis.model;
}

}  // namespace

TEST_CASE("game-api: render_draw_register_at draws after the world, once a frame, with the map screen's flag") {
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT);
    game::on_world_enter();
    step(&g.gc->world);
    game::force_primitive_for_test(game::Prim::render_draw, 1);
    const game::DrawFnsForTest fakes = {fake_get, fake_opacity, fake_colour, fake_mats, fake_draw};
    game::set_draw_fns_for_test(&fakes);
    AfterLog log;
    log.api = api;
    log.h = client;

    KyubuId id = 0;
    CHECK(api->render_draw_register_at(client, 2, after_cb, &log, &id) == KY_E_INVALID_ARG);
    REQUIRE(api->render_draw_register_at(client, KY_DRAW_AFTER_WORLD, after_cb, &log, &id) == KY_OK);
    const float view[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const float proj[16] = {};
    const float tint[4] = {1, 1, 1, 1};
    game::run_after_world_callbacks();   // no plant pass yet
    CHECK(log.calls == 0);
    const uintptr_t gc = reinterpret_cast<uintptr_t>(g.gc);
    game::run_draw_callbacks(gc, view, proj, tint);
    CHECK(log.calls == 0);   // not at the plant pass
    game::run_after_world_callbacks();
    game::run_after_world_callbacks();
    CHECK(log.calls == 1);   // once a frame
    CHECK(log.flags == 0u);
    CHECK(log.model == KY_E_PHASE);
    *reinterpret_cast<uint8_t*>(gc + 0x8006E4) = 1;
    game::run_draw_callbacks(gc, view, proj, tint);
    game::run_after_world_callbacks();
    CHECK(log.calls == 2);
    CHECK(log.flags == KY_DRAW_FRAME_MAP);

    CHECK(api->render_draw_unregister(client, id) == KY_OK);
    game::run_draw_callbacks(gc, view, proj, tint);
    game::run_after_world_callbacks();
    CHECK(log.calls == 2);
    game::set_draw_fns_for_test(nullptr);
    game::force_primitive_for_test(game::Prim::render_draw, -1);
}

TEST_CASE("game-api: render.lighting hands the frame's colours and time to the handlers, and the time is put back after the draw") {
    ClientGame g;
    cube_World* w = &g.gc->world;
    game::set_draw_event_nexts_for_test(fake_lighting, fake_render, fake_push);
    float s0[4], s1[4], s2[4], front[4], back[4], fog[4];
    const cube_LongVector3 at = {10, 20, 30};
    w->time = 1000;
    auto call = [&] { game::lighting_detour(w, nullptr, &at, s0, s1, s2, front, back, fog); };
    call();   // nobody listens: the game's values
    CHECK(fog[0] == doctest::Approx(0.6f));
    CHECK(w->time == 1000);

    int calls = 0;
    const KyubuId id = Events::get().subscribe_internal("render.lighting", KY_SIDE_CLIENT, 0, [&](KyubuEvent* ev) {
        auto* d = static_cast<KyubuLightingData*>(ev->data);
        ++calls;
        CHECK(d->time_ms == 1000);
        CHECK(d->pos[2] == 30);
        CHECK(d->sky[1][3] == doctest::Approx(0.2f));
        d->sky[0][0] = 0.9f;
        d->fog[1] = std::nanf("");   // not taken
        d->sky[2][2] = 0.5f;
        d->time_ms = 5000;
    });
    call();
    CHECK(calls == 1);
    CHECK(s0[0] == doctest::Approx(0.9f));
    CHECK(s2[2] == doctest::Approx(0.5f));
    CHECK(front[2] == doctest::Approx(0.4f));
    CHECK(fog[1] == doctest::Approx(0.6f));
    CHECK(w->time == 5000);
    game::render_detour(nullptr, nullptr);
    CHECK(w->time == 1000);
    Events::get().unsubscribe(nullptr, id);
    game::set_draw_event_nexts_for_test(nullptr, nullptr, nullptr);
}

TEST_CASE("game-api: render.lighting's daylight is written into render's two places, and only a good value") {
    ClientGame g;
    cube_World* w = &g.gc->world;
    game::set_draw_event_nexts_for_test(fake_lighting, fake_render, fake_push);
    float s0[4], s1[4], s2[4], front[4], back[4], fog[4];
    const cube_LongVector3 at = {10, 20, 30};
    std::vector<uint8_t> stack(0x800);
    KyubuCpuContext ctx = {};
    ctx.esp = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(stack.data()));
    auto* local = reinterpret_cast<float*>(stack.data() + 0xC4);
    auto* alpha = reinterpret_cast<float*>(stack.data() + 0x748);
    auto frame = [&] {
        *local = *alpha = 0.75f;
        game::lighting_detour(w, nullptr, &at, s0, s1, s2, front, back, fog);
        game::daylight_on_site(&ctx);
    };

    bool write = false, there = false;
    float value = 0.0f, seen = -1.0f;
    const KyubuId id = Events::get().subscribe_internal("render.lighting", KY_SIDE_CLIENT, 0, [&](KyubuEvent* ev) {
        auto* d = static_cast<KyubuLightingData*>(ev->data);
        CHECK(ev->data_size == d->size);
        there = d->size >= offsetof(KyubuLightingData, daylight) + sizeof d->daylight;
        if (!there) {
            CHECK(d->size == offsetof(KyubuLightingData, daylight));
            return;
        }
        seen = d->daylight;
        if (write) d->daylight = value;
    });

    w->time = 43200000;
    game::set_sky_events_for_test(nullptr, false);   // no site: the data stops before the member
    frame();
    CHECK(!there);
    CHECK(*local == 0.75f);

    game::set_sky_events_for_test(nullptr, true);
    frame();
    CHECK(there);
    CHECK(seen == doctest::Approx(1.0f));   // noon
    CHECK(*local == 0.75f);                 // not changed: render keeps its own
    CHECK(*alpha == 0.75f);
    w->time = 21600000;
    frame();
    CHECK(seen == doctest::Approx(0.72420f));
    w->time = 0;
    frame();
    CHECK(seen == doctest::Approx(0.0f));

    w->time = 43200000;
    write = true;
    value = 0.4f;
    frame();
    CHECK(*local == 0.4f);
    CHECK(*alpha == 0.4f);
    value = 0.0f;
    frame();
    CHECK(*local == 0.0f);
    for (float bad : {-0.1f, 1.5f, std::nanf(""), HUGE_VALF}) {
        value = bad;
        frame();
        CHECK(*local == 0.75f);
        CHECK(*alpha == 0.75f);
    }

    value = 0.4f;
    *local = *alpha = 0.75f;
    game::lighting_detour(w, nullptr, &at, s0, s1, s2, front, back, fog);
    write = false;
    frame();   // a value that never reached its site does not reach the next frame's
    CHECK(*local == 0.75f);

    Events::get().unsubscribe(nullptr, id);
    game::set_draw_event_nexts_for_test(nullptr, nullptr, nullptr);
    game::set_sky_events_for_test(nullptr, false);
}

// Stand-ins for the two Direct3D objects the haze uses, with only the vtable slots it calls.
namespace haze_fakes {
struct Shader {
    void* const* vtable;
    std::vector<DWORD> code;
};
struct Device {
    void* const* vtable;
    std::vector<Shader*> made;
};
static void* g_shader_slots[8];
static HRESULT WINAPI get_function(Shader* s, void* out, UINT* size) {
    *size = static_cast<UINT>(s->code.size() * sizeof(DWORD));
    if (out) std::memcpy(out, s->code.data(), *size);
    return 0;
}
static ULONG WINAPI release(Shader*) { return 0; }
static size_t g_words = 0;
static HRESULT WINAPI create(Device* d, const DWORD* code, Shader** out) {
    auto* s = new Shader{g_shader_slots, std::vector<DWORD>(code, code + g_words)};
    d->made.push_back(s);
    *out = s;
    return 0;
}
static DWORD bits(float v) {
    DWORD d;
    std::memcpy(&d, &v, sizeof d);
    return d;
}
static float number(DWORD d) {
    float v;
    std::memcpy(&v, &d, sizeof v);
    return v;
}
static Shader* g_during = nullptr;
static uint8_t* g_object = nullptr;
static cube_World* g_world = nullptr;
static void CW_FASTCALL render(void*, void*) {
    cube_LongVector3 at = {};
    float a[4] = {}, b[4] = {}, c[4] = {}, d[4] = {}, e[4] = {}, f[4] = {};
    game::lighting_detour(g_world, nullptr, &at, a, b, c, d, e, f);
    g_during = *reinterpret_cast<Shader**>(g_object + 0x08);
}
}  // namespace haze_fakes

TEST_CASE("game-api: render.lighting's haze is a copy of the world's pixel shader for that draw only") {
    using namespace haze_fakes;
    ClientGame g;
    g_shader_slots[2] = reinterpret_cast<void*>(&release);
    g_shader_slots[4] = reinterpret_cast<void*>(&get_function);
    static void* device_slots[110];
    device_slots[106] = reinterpret_cast<void*>(&create);
    Shader game_shader{g_shader_slots, {0xFFFF0300, 0x05000051, 0xA00F0009, bits(0.8f), bits(0.2f), bits(0.75f), bits(0.0f), 0x0000FFFF}};
    Device device{device_slots, {}};
    g_words = game_shader.code.size();
    std::vector<uint8_t> object(0x80);
    *reinterpret_cast<Shader**>(object.data() + 0x08) = &game_shader;
    *reinterpret_cast<Device**>(object.data() + 0x1C) = &device;
    *reinterpret_cast<uint8_t**>(reinterpret_cast<uint8_t*>(g.gc) + offsetof(cube_GameController, shader)) = object.data();
    g_object = object.data();
    g_world = &g.gc->world;
    auto now = [&] { return *reinterpret_cast<Shader**>(object.data() + 0x08); };

    bool write = false;
    float value = 0.0f, seen = -1.0f;
    const KyubuId id = Events::get().subscribe_internal("render.lighting", KY_SIDE_CLIENT, 0, [&](KyubuEvent* ev) {
        auto* d = static_cast<KyubuLightingData*>(ev->data);
        REQUIRE(d->size >= offsetof(KyubuLightingData, haze) + sizeof d->haze);
        seen = d->haze;
        if (write) d->haze = value;
    });
    game::set_draw_event_nexts_for_test(nullptr, render, nullptr);
    game::set_sky_events_for_test(nullptr, true, true);
    auto draw = [&] { game::render_detour(g.gc, nullptr); };

    draw();   // read, not written
    CHECK(seen == 0.75f);
    CHECK(g_during == &game_shader);
    write = true;
    value = 0.35f;
    draw();
    REQUIRE(device.made.size() == 1);
    CHECK(g_during == device.made[0]);
    CHECK(number(device.made[0]->code[5]) == doctest::Approx(0.35f));
    CHECK(number(device.made[0]->code[3]) == 0.8f);
    CHECK(now() == &game_shader);   // taken out again
    draw();
    CHECK(device.made.size() == 1);   // the copy is kept
    value = 2.0f;
    draw();
    CHECK(g_during == &game_shader);   // out of range
    value = 0.75f;
    draw();
    CHECK(g_during == &game_shader);   // the game's own
    CHECK(device.made.size() == 1);

    // a shader without the constant: no haze to read, and nothing is swapped
    Shader other{g_shader_slots, {0xFFFF0300, 0x0000FFFF}};
    *reinterpret_cast<Shader**>(object.data() + 0x08) = &other;
    value = 0.35f;
    draw();
    CHECK(seen == 0.0f);
    CHECK(g_during == &other);

    Events::get().unsubscribe(nullptr, id);
    game::set_draw_event_nexts_for_test(nullptr, nullptr, nullptr);
    game::set_sky_events_for_test(nullptr, false);
    for (Shader* s : device.made) delete s;
}

namespace sky_fakes {
// 1000 + state for a render state; the stage 1 state as it is; 2000 + state for stage 0.
static std::vector<std::pair<uint32_t, DWORD>> g_set;
static HRESULT WINAPI render_state(void*, D3DRENDERSTATETYPE state, DWORD value) {
    g_set.push_back({1000u + static_cast<uint32_t>(state), value});
    return 0;
}
static HRESULT WINAPI get_stage_state(void*, DWORD stage, D3DTEXTURESTAGESTATETYPE state, DWORD* value) {
    CHECK(stage == 0);
    *value = 500u + static_cast<DWORD>(state);   // what the game had
    return 0;
}
static HRESULT WINAPI stage_state(void*, DWORD stage, D3DTEXTURESTAGESTATETYPE state, DWORD value) {
    CHECK(stage <= 1);
    g_set.push_back({(stage == 0 ? 2000u : 0u) + static_cast<uint32_t>(state), value});
    return 0;
}
static std::vector<std::pair<uint32_t, DWORD>> g_stars;   // as they are drawn: before the sun's site
static cube_World* g_world = nullptr;
static KyubuCpuContext g_ctx = {};
static void CW_FASTCALL render(void*, void*) {
    cube_LongVector3 at = {};
    float a[4] = {}, b[4] = {}, c[4] = {}, d[4] = {}, e[4] = {}, f[4] = {};
    game::lighting_detour(g_world, nullptr, &at, a, b, c, d, e, f);
    game::night_sky_on_site(&g_ctx);
    g_stars = g_set;
    game::sun_start_on_site(&g_ctx);
    game::sun_end_on_site(&g_ctx);
}
}  // namespace sky_fakes

TEST_CASE("game-api: render.lighting's sun_and_stars fades only the stretch that draws them") {
    using namespace sky_fakes;
    ClientGame g;
    static void* device_slots[110];
    device_slots[57] = reinterpret_cast<void*>(&render_state);
    device_slots[66] = reinterpret_cast<void*>(&get_stage_state);
    device_slots[67] = reinterpret_cast<void*>(&stage_state);
    struct {
        void* const* vtable;
    } device{device_slots};
    std::vector<uint8_t> object(0x80);
    *reinterpret_cast<void**>(object.data() + 0x1C) = &device;
    *reinterpret_cast<uint8_t**>(reinterpret_cast<uint8_t*>(g.gc) + offsetof(cube_GameController, shader)) = object.data();
    g_world = &g.gc->world;
    g_ctx.edi = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(g.gc));

    bool write = false;
    float value = 0.0f, seen = -1.0f;
    const KyubuId id = Events::get().subscribe_internal("render.lighting", KY_SIDE_CLIENT, 0, [&](KyubuEvent* ev) {
        auto* d = static_cast<KyubuLightingData*>(ev->data);
        REQUIRE(d->size >= offsetof(KyubuLightingData, sun_and_stars) + sizeof d->sun_and_stars);
        seen = d->sun_and_stars;
        if (write) d->sun_and_stars = value;
    });
    game::set_draw_event_nexts_for_test(nullptr, render, nullptr);
    game::set_sky_events_for_test(nullptr, true, false, true);
    auto draw = [&] {
        g_set.clear();
        game::render_detour(g.gc, nullptr);
    };
    auto last = [&](uint32_t state) {
        DWORD v = 0xDEAD;
        for (const auto& s : g_set)
            if (s.first == state) v = s.second;
        return v;
    };

    draw();
    CHECK(seen == 1.0f);
    CHECK(g_set.empty());   // not written: nothing touched
    write = true;
    value = 0.2f;
    draw();
    REQUIRE(!g_set.empty());
    CHECK(g_set.front().first == 1000u + D3DRS_TEXTUREFACTOR);
    CHECK((g_set.front().second >> 24) == 51);
    // the stars, which have no texture: the first stage takes the share itself
    auto stars = [&](uint32_t state) {
        DWORD v = 0xDEAD;
        for (const auto& s : g_stars)
            if (s.first == 2000u + state) v = s.second;
        return v;
    };
    CHECK(stars(D3DTSS_COLORARG1) == D3DTA_DIFFUSE);
    CHECK(stars(D3DTSS_ALPHAOP) == D3DTOP_MODULATE);
    CHECK(stars(D3DTSS_ALPHAARG1) == D3DTA_DIFFUSE);
    CHECK(stars(D3DTSS_ALPHAARG2) == D3DTA_TFACTOR);
    for (uint32_t s : {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2})
        CHECK(last(2000u + s) == 500u + s);   // the game's own again for the sun
    CHECK(last(D3DTSS_COLOROP) == D3DTOP_DISABLE);   // off again after the sun
    CHECK(last(D3DTSS_ALPHAOP) == D3DTOP_DISABLE);
    CHECK(last(1000u + D3DRS_TEXTUREFACTOR) == 0xFFFFFFFF);
    value = 2.0f;
    draw();
    CHECK(g_set.empty());
    write = false;
    draw();   // the next frame is the game's own
    CHECK(g_set.empty());

    Events::get().unsubscribe(nullptr, id);
    game::set_draw_event_nexts_for_test(nullptr, nullptr, nullptr);
    game::set_sky_events_for_test(nullptr, false);
}

static int g_clouds_drawn = 0;
static void CW_FASTCALL fake_cloud_draw(void*, void*) { ++g_clouds_drawn; }

TEST_CASE("game-api: render.cloud hands each cloud's place, and a cancelled one is not drawn") {
    ClientGame g;
    g.gc->mesh_radius = 100.0f;
    std::vector<uint8_t> stack(0x1500), model(0x60);
    const int32_t voxels[3] = {10, 20, 4};
    std::memcpy(model.data() + 0x44, voxels, sizeof voxels);
    *reinterpret_cast<const uint8_t**>(stack.data() + 0x94) = model.data();
    reinterpret_cast<float*>(stack.data() + 0x14A4)[0] = 2.0f;   // the matrix's first column: the scale
    KyubuCpuContext ctx = {};
    ctx.esp = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(stack.data()));
    ctx.edi = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(g.gc));
    g_clouds_drawn = 0;
    game::set_sky_events_for_test(fake_cloud_draw, false);
    auto cloud = [&](int64_t x) {
        const int64_t place[3] = {x, 2 * 65536, 3 * 65536};
        std::memcpy(stack.data() + 0xCBC, place, sizeof place);
        game::cloud_on_site(&ctx);
        game::cloud_draw(model.data(), nullptr);
    };

    cloud(1000);   // nobody listens
    CHECK(g_clouds_drawn == 1);

    std::vector<int64_t> seen;
    const KyubuId id = Events::get().subscribe_internal("render.cloud", KY_SIDE_CLIENT, 0, [&](KyubuEvent* ev) {
        auto* d = static_cast<KyubuCloudData*>(ev->data);
        CHECK(ev->cancellable == 1);
        CHECK(d->size == sizeof *d);
        CHECK(d->pos[1] == 2 * 65536);
        CHECK(d->pos[2] == 3 * 65536);
        CHECK(d->hidden_distance == doctest::Approx(150.0f + std::sqrt(10.0f * 10 + 20.0f * 20 + 8.0f * 8)));
        seen.push_back(d->pos[0]);
        if (d->pos[0] < 5000) ev->cancelled = 1;
    });
    cloud(1000);
    CHECK(g_clouds_drawn == 1);
    cloud(9000);
    CHECK(g_clouds_drawn == 2);
    cloud(2000);
    CHECK(g_clouds_drawn == 2);
    CHECK(seen == std::vector<int64_t>{1000, 9000, 2000});
    game::cloud_draw(model.data(), nullptr);   // a skip holds for one draw
    CHECK(g_clouds_drawn == 3);
    Events::get().unsubscribe(nullptr, id);
    game::set_sky_events_for_test(nullptr, false);
}

TEST_CASE("game-api: the Lua forms of render.lighting's daylight and of render.cloud") {
    ClientGame g;
    Loader& l = L();
    const std::string saved_kyubu = l.kyubu_dir, saved_mods = l.mods_dir;
    const auto saved_phase = l.phase.load();
    const std::string game_dir = temp_dir("lua-sky");
    l.kyubu_dir = game_dir + "/kyubu";
    l.mods_dir = game_dir + "/mods";
    l.phase = KY_PHASE_PREINIT;
    const std::string mod = l.mods_dir + "/fx_sky";
    REQUIRE(make_dirs(mod + "/scripts"));
    REQUIRE(write_text(mod + "/mod.toml", "id = \"fx_sky\"\nname = \"Sky events from Lua\"\nversion = \"1.0.0\"\n"
                                          "kyubu = \"^1.7\"\nsides = [\"client\"]\ndescription = \"Unit test.\"\n\n"
                                          "[scripts]\nclient = \"scripts/client.lua\"\n"));
    REQUIRE(write_text(mod + "/scripts/client.lua", R"(
kyubu.on("render.lighting", function(ev)
  if ev.daylight then ev.daylight = ev.daylight * 0.5 end
end)
kyubu.on("render.cloud", function(ev)
  if ev.pos[1] < 5000 and ev.hidden_distance > 100 then ev:cancel() end
end)
)"));
    game::remove_draw_event_hooks();   // this process has no game to bind: forget that the events were refused
    auto& mm = ModManager::get();
    mm.discover_and_resolve();
    mm.load_native();
    LuaRuntime::get().load_all();
    REQUIRE(mm.find("fx_sky"));
    CHECK(mm.find("fx_sky")->state == ModState::Loaded);

    claim_main_thread_for_test(true);
    game::set_draw_event_nexts_for_test(fake_lighting, fake_render, fake_push);
    g_clouds_drawn = 0;
    game::set_sky_events_for_test(fake_cloud_draw, true);
    g.gc->mesh_radius = 100.0f;
    g.gc->world.time = 43200000;
    std::vector<uint8_t> stack(0x1500), model(0x60);
    *reinterpret_cast<const uint8_t**>(stack.data() + 0x94) = model.data();
    KyubuCpuContext ctx = {};
    ctx.esp = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(stack.data()));
    ctx.edi = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(g.gc));
    float s0[4], s1[4], s2[4], front[4], back[4], fog[4];
    const cube_LongVector3 at = {10, 20, 30};
    game::lighting_detour(&g.gc->world, nullptr, &at, s0, s1, s2, front, back, fog);
    game::daylight_on_site(&ctx);
    CHECK(*reinterpret_cast<float*>(stack.data() + 0xC4) == 0.5f);
    CHECK(*reinterpret_cast<float*>(stack.data() + 0x748) == 0.5f);
    for (int64_t x : {int64_t(1000), int64_t(9000)}) {
        std::memcpy(stack.data() + 0xCBC, &x, sizeof x);
        game::cloud_on_site(&ctx);
        game::cloud_draw(model.data(), nullptr);
    }
    CHECK(g_clouds_drawn == 1);

    game::set_draw_event_nexts_for_test(nullptr, nullptr, nullptr);
    game::set_sky_events_for_test(nullptr, false);
    claim_main_thread_for_test(false);
    l.mods_dir = temp_dir("lua-sky-empty");
    mm.discover_and_resolve();
    l.kyubu_dir = saved_kyubu;
    l.mods_dir = saved_mods;
    l.phase = saved_phase;
}

TEST_CASE("game-api: particle.push can change or cancel an effect") {
    ClientGame g;
    claim_main_thread_for_test(true);
    game::set_draw_event_nexts_for_test(fake_lighting, fake_render, fake_push);
    g_pushed.clear();
    cube_ParticleData p = {};
    p.pos.x = 100;
    p.scale = 0.25f;
    p.count = 8;
    p.particle_type = 1;
    p.spreading = 3.0f;
    game::particle_pushed(nullptr, &p, 1234, true);
    REQUIRE(g_pushed.size() == 1);

    int mode = 0;
    const KyubuId id = Events::get().subscribe_internal("particle.push", KY_SIDE_CLIENT, 0, [&](KyubuEvent* ev) {
        auto* d = static_cast<KyubuParticlePushData*>(ev->data);
        CHECK(d->from_game == 1);
        CHECK(d->caller == 1234);
        CHECK(d->particle.count == 8);
        CHECK(ev->cancellable == 1);
        if (mode == 0) {
            d->particle.count = 2;
            d->particle.color[0] = 0.5f;
            d->particle.scale = -1.0f;   // refused: the game's size stays
        } else
            ev->cancelled = 1;
    });
    game::particle_pushed(nullptr, &p, 1234, true);
    REQUIRE(g_pushed.size() == 2);
    CHECK(g_pushed[1].count == 2);
    CHECK(g_pushed[1].color[0] == doctest::Approx(0.5f));
    CHECK(g_pushed[1].scale == doctest::Approx(0.25f));
    CHECK(g_pushed[1].pos.x == 100);
    mode = 1;
    game::particle_pushed(nullptr, &p, 1234, true);
    CHECK(g_pushed.size() == 2);
    Events::get().unsubscribe(nullptr, id);
    game::set_draw_event_nexts_for_test(nullptr, nullptr, nullptr);
    claim_main_thread_for_test(false);
}

TEST_CASE("game-api: creature visuals: tint, marker, frozen pose, copy and part transform") {
    ClientGame g;
    TestMod m;
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT), server = m.on(KY_SIDE_SERVER);
    game::on_world_enter();
    step(&g.gc->world);
    const game::Prim prims[] = {game::Prim::creature_tint, game::Prim::creature_marker, game::Prim::creature_pose_freeze,
                                game::Prim::creature_copy, game::Prim::creature_parts};
    for (game::Prim p : prims) game::force_primitive_for_test(p, 1);
    game::creature_visuals_world_exit();
    const game::VisualFnsForTest fns = {vis_draw, vis_opacity, vis_zwrite, vis_model};
    game::set_visual_fns_for_test(&fns);
    g_vis = VisualLog();

    cube_Creature* c = g.fake.creatures[0];
    g_vis.creature = c;
    const uintptr_t addr = reinterpret_cast<uintptr_t>(c);
    uint32_t* record = reinterpret_cast<uint32_t*>(addr + 0x1498);
    KyubuCreature h = 0;
    REQUIRE(api->creature_find(client, (int64_t)c->id, &h) == KY_OK);
    c->data.pos.x = 100 * 65536;
    c->data.current_mode = 3;

    float matrix[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    float colour[4] = {0.8f, 0.6f, 0.4f, 1.0f};
    uint32_t args[10] = {};
    args[1] = reinterpret_cast<uint32_t>(matrix);
    args[5] = reinterpret_cast<uint32_t>(colour);
    KyubuCpuContext ctx = {};
    ctx.esi = (uint32_t)addr;
    ctx.esp = reinterpret_cast<uint32_t>(args);

    // tint: the draw's colour argument points at a multiplied copy; the game's colour is not changed
    const float rgb[3] = {0.5f, 1.0f, 2.0f}, bad[3] = {-1.0f, 0, 0};
    CHECK(api->creature_set_tint(server, h, rgb) == KY_E_SIDE);
    CHECK(api->creature_set_tint(client, h, bad) == KY_E_INVALID_ARG);
    REQUIRE(api->creature_set_tint(client, h, rgb) == KY_OK);
    game::visual_on_draw_site(&ctx);
    const float* drawn = reinterpret_cast<const float*>(args[5]);
    CHECK(drawn != colour);
    CHECK(drawn[0] == doctest::Approx(0.4f));
    CHECK(drawn[2] == doctest::Approx(0.8f));
    CHECK(colour[0] == doctest::Approx(0.8f));
    args[5] = reinterpret_cast<uint32_t>(colour);
    REQUIRE(api->creature_set_tint(client, h, nullptr) == KY_OK);
    game::visual_on_draw_site(&ctx);
    CHECK(args[5] == reinterpret_cast<uint32_t>(colour));

    // copy: one more draw, moved, in another pose; the record, the mode and the shader put back
    KyubuCreatureCopy look = {};
    look.size = sizeof look;
    look.pos[0] = 102 * 65536;
    look.mode = 90;
    look.mode_ms = 250;
    KyubuId copy = 0;
    look.opacity = 2.0f;
    CHECK(api->creature_copy_set(client, h, &look, &copy) == KY_E_INVALID_ARG);
    look.opacity = 0.5f;
    REQUIRE(api->creature_copy_set(client, h, &look, &copy) == KY_OK);
    REQUIRE(copy != 0);
    record[1] = 40;
    record[8] = 5;
    game::visual_on_draw_site(&ctx);
    CHECK(g_vis.draws == 1);
    CHECK(g_vis.matrix[12] == doctest::Approx(2.0f));
    CHECK(g_vis.colour[0] == doctest::Approx(0.0f));
    CHECK(g_vis.mode == 90);
    CHECK(g_vis.time == 250);
    CHECK(c->data.current_mode == 3);
    CHECK(record[1] == 40);
    CHECK(record[8] == 5);
    CHECK(g_vis.opacity == std::vector<float>{0.5f, 1.0f});
    CHECK(g_vis.zwrite == std::vector<bool>{false, true});
    CHECK(matrix[12] == doctest::Approx(0.0f));
    CHECK(api->creature_copy_remove(client, copy + 1) == KY_E_NOT_FOUND);
    CHECK(api->creature_copy_remove(client, copy) == KY_OK);
    game::visual_on_draw_site(&ctx);
    CHECK(g_vis.draws == 1);

    // frozen pose: the record's pose of the first draw is written back at every later one
    record[0] = (uint32_t)addr;
    KyubuCpuContext join = {};
    join.edi = reinterpret_cast<uint32_t>(record);
    REQUIRE(api->creature_pose_freeze(client, h, 1) == KY_OK);
    record[8] = 11;
    game::visual_on_join_site(&join);
    record[8] = 22;
    game::visual_on_join_site(&join);
    CHECK(record[8] == 11);
    REQUIRE(api->creature_pose_freeze(client, h, 0) == KY_OK);
    record[8] = 33;
    game::visual_on_join_site(&join);
    CHECK(record[8] == 33);

    // marker: a stun faked at the gate and put back at the model site, where the model is swapped; the size capped
    c->data.stun_time = -4000;
    game::visual_on_mark_gate(&ctx);
    CHECK(c->data.stun_time == -4000);   // no mark
    REQUIRE(api->creature_marker_set(client, h, 7, 0.5f) == KY_OK);
    game::visual_on_mark_gate(&ctx);
    CHECK(c->data.stun_time == 1);
    game::visual_on_mark_model(&ctx);
    CHECK(c->data.stun_time == -4000);
    CHECK(g_vis.slot == 7);
    CHECK(ctx.eax == reinterpret_cast<uint32_t>(&g_vis.model));
    ctx.xmm[0].f32[0] = 2.0f;
    game::visual_on_mark_scale(&ctx);
    CHECK(ctx.xmm[0].f32[0] == doctest::Approx(0.5f));
    REQUIRE(api->creature_marker_set(client, h, -1, 0.0f) == KY_OK);

    // part transform: from the record's matrices, in world units; stale and absent parts refused
    KyubuCreaturePart part = {};
    part.size = sizeof part;
    record[0] = 0;
    CHECK(api->creature_part_transform(client, h, KY_PART_HEAD, &part) == KY_E_PHASE);
    record[0] = (uint32_t)addr;
    CHECK(api->creature_part_transform(client, h, KY_PART_COUNT, &part) == KY_E_INVALID_ARG);
    float* mats = reinterpret_cast<float*>(addr + 0x1498 + 0xEC);
    std::memset(mats, 0, 17 * 64);
    const int64_t origin[2] = {-100 * 65536, 0};
    std::memcpy(reinterpret_cast<uint8_t*>(g.gc) + 0x1D8, origin, sizeof origin);
    mats[0] = 1.0f;   // the root, at the creature
    float* head = mats + 3 * 16;
    head[0] = 0.1f;
    head[12] = 1.0f;
    head[14] = 2.0f;
    REQUIRE(api->creature_part_transform(client, h, KY_PART_HEAD, &part) == KY_OK);
    CHECK(part.pos[0] == 101 * 65536);
    CHECK(part.pos[2] == 2 * 65536);
    CHECK(part.matrix[0] == doctest::Approx(0.1f));
    CHECK(api->creature_part_transform(client, h, KY_PART_HAIR, &part) == KY_E_NOT_FOUND);
    c->data.pos.x = 900 * 65536;
    CHECK(api->creature_part_transform(client, h, KY_PART_HEAD, &part) == KY_E_PHASE);

    game::creature_visuals_world_exit();
    game::set_visual_fns_for_test(nullptr);
    for (game::Prim p : prims) game::force_primitive_for_test(p, -1);
}

namespace {
int32_t g_item_rule_answer = KY_RULE_DEFAULT;
KyubuItemRuleQuery g_item_rule_last = {};
int32_t KYUBU_CALL test_item_rule(const KyubuItemRuleQuery* q, void*) {
    g_item_rule_last = *q;
    return g_item_rule_answer;
}
}  // namespace

TEST_CASE("game-api: the progression events hand the game's numbers to handlers and take back only sane ones") {
    // progression-calls-server-0720)
    ClientGame g;
    TestMod m;
    game::on_world_enter();
    step(&g.gc->world);
    int32_t answer = 0;
    KyubuXpRewardData xp = {};
    KyubuItemGenerateData made = {};
    std::vector<KyubuId> subs = {
        Events::get().subscribe_internal("sim.xp_reward", KY_SIDE_SERVER, 0, [&](KyubuEvent* ev) {
            auto* d = (KyubuXpRewardData*)ev->data;
            xp = *d;
            d->amount = answer;
        }),
        Events::get().subscribe_internal("item.generate", KY_SIDE_SERVER, 0, [&](KyubuEvent* ev) {
            auto* d = (KyubuItemGenerateData*)ev->data;
            made = *d;
            d->level = answer;
            d->rarity = 3;
        }),
        Events::get().subscribe_internal("worldgen.creature_level", KY_SIDE_SERVER, 0, [&](KyubuEvent* ev) {
            auto* d = (KyubuCreatureLevelData*)ev->data;
            d->min_level = answer;
            d->max_level = 90;
        }),
        Events::get().subscribe_internal("worldgen.area_level", KY_SIDE_SERVER, 0, [&](KyubuEvent* ev) {
            auto* d = (KyubuAreaLevelData*)ev->data;
            CHECK(d->dungeon == 1);
            d->level = answer;
        })};

    // a mission's reward item: ESI is the quantity, the zone's level and +N are on the frame
    alignas(8) uint8_t frame[0x400] = {};
    KyubuCpuContext ctx = {};
    ctx.ebp = (uint32_t)(uintptr_t)(frame + sizeof frame);
    *(int32_t*)(frame + sizeof frame - 0x2D0) = 41;
    frame[sizeof frame - 0x2CC] = 2;
    ctx.esi = 120;
    answer = 77;
    game::progression_on_reward_item(&ctx);
    CHECK(xp.source == KY_XP_REWARD_ITEM);
    CHECK(xp.amount == 120);
    CHECK(xp.level == 41);
    CHECK(xp.power == 2);
    CHECK(ctx.esi == 77);
    answer = 40000;   // above the item's level word
    game::progression_on_reward_item(&ctx);
    CHECK(ctx.esi == 77);

    // a kill: the experience is a float on the frame, the victim in EBX; an unchanged amount keeps its fraction
    cube_Creature* victim = g.fake.creatures[1];
    victim->data.level = 12;
    ctx.ebx = (uint32_t)(uintptr_t)victim;
    float* held = (float*)(frame + sizeof frame - 0x2F8);
    *held = 33.5f;
    answer = 33;
    game::progression_on_kill_xp(&ctx);
    CHECK(xp.source == KY_XP_KILL);
    CHECK(xp.level == 12);
    CHECK(xp.victim_id == (int64_t)victim->id);
    CHECK(*held == 33.5f);
    answer = 500;
    game::progression_on_kill_xp(&ctx);
    CHECK(*held == 500.0f);
    answer = -1;
    game::progression_on_kill_xp(&ctx);
    CHECK(*held == 500.0f);

    int16_t level = 30;
    uint8_t rarity = 1;
    answer = 2007;
    game::progression_item_generate(KY_ITEM_FROM_KILL, &level, &rarity, -1);
    CHECK(made.source == KY_ITEM_FROM_KILL);
    CHECK(made.level == 30);
    CHECK(level == 2007);
    CHECK(rarity == 3);
    answer = 0;
    game::progression_item_generate(KY_ITEM_FROM_OTHER, &level, &rarity, -1);
    CHECK(level == 2007);

    int32_t lo = 31, hi = 47;
    answer = 100;   // above the maximum the handler gives
    game::progression_creature_levels(5, &lo, &hi);
    CHECK(lo == 31);
    CHECK(hi == 47);
    answer = 61;
    game::progression_creature_levels(5, &lo, &hi);
    CHECK(lo == 61);
    CHECK(hi == 90);

    ctx.esi = 2;
    ctx.eax = 400;
    answer = 9;
    game::progression_on_area_level(&ctx);
    CHECK(ctx.eax == 9);
    for (KyubuId id : subs) Events::get().unsubscribe(nullptr, id);
    (void)m;
}

TEST_CASE("game-api: the item rules answer the game's level compare and the equip test") {
    ClientGame g;
    TestMod m, other;
    other.mod.id = "game-test-2";
    const KyubuApi* api = api_table();
    const KyubuModHandle client = m.on(KY_SIDE_CLIENT), server = m.on(KY_SIDE_SERVER), client2 = other.on(KY_SIDE_CLIENT);
    game::on_world_enter();
    step(&g.gc->world);
    game::force_primitive_for_test(game::Prim::item_rules, 1);
    game::progression_drop_mod("game-test");
    CHECK(api->item_use_rule(server, test_item_rule, nullptr) == KY_E_SIDE);

    // no hooks in a test process: a rule is refused, its removal is not
    CHECK(api->item_use_rule(client, test_item_rule, nullptr) == KY_E_UNAVAILABLE);
    CHECK(api->item_use_rule(client, nullptr, nullptr) == KY_OK);
    (void)client2;

    cube_Creature* player = g.fake.creatures[0];
    cube_ItemData item = {};
    item.type = 1;
    item.level = 55;
    CHECK(game::progression_equip_answer(player, &item) == KY_RULE_DEFAULT);

    // the level load: without a rule EAX stays the stack
    KyubuCpuContext ctx = {};
    ctx.esi = (uint32_t)(uintptr_t)player;
    ctx.eax = 0x1234;
    game::progression_on_use_level(&ctx);
    CHECK(ctx.eax == 0x1234);
    game::force_primitive_for_test(game::Prim::item_rules, -1);
}

TEST_CASE("game-api: spawning a creature of a kind") {
    ClientGame g;
    TestMod m;
    RecipeLog rec;
    SnakeKind snake;
    const KyubuApi* api = api_table();
    const KyubuModHandle server = m.on(KY_SIDE_SERVER);
    game::on_world_enter();
    step(&g.gc->world);
    KyubuSpawn s = slime();
    s.entity_type = 0;
    s.kind = "t:snake";

    KyubuCreature h = 77;
    REQUIRE(api->creature_spawn(server, &s, &h) == KY_OK);
    CHECK(rec.calls == std::vector<std::string>{"new 0x1E60", "construct -1", "max hp: type 200, level 5", "look 200",
                                                "insert -1, in a step: 0"});
    REQUIRE(g_slot_count == 1);
    const cube_Creature* c = g_slots[0];
    CHECK(c->data.entity_type == 200);   // the creature says what it is from its first update
    CHECK(c->data.appearance.scale.x == 2.0f);
    CHECK(c->data.appearance.scale.z == 4.0f);
    CHECK(c->data.name[0] == 0);   // the kind's name is the plate's type line, not a name of its own

    // the name tag's kind line: the game has no word for the kind, so the loader writes its name, before the rank
    for (const wchar_t* game_line : {L"", L" +2"}) {
        std_wstring line = {};
        line.size = (uint32_t)std::wcslen(game_line);
        line.capacity = 7;
        std::memcpy(line.bx.buf, game_line, (line.size + 1) * sizeof(wchar_t));
        cube_Creature* holder = g_slots[0];
        uintptr_t stack[32] = {};
        stack[1] = (uintptr_t)&line;
        stack[0x38 / 4] = (uintptr_t)&holder;
        KyubuCpuContext ctx = {};
        ctx.esp = (uint32_t)(uintptr_t)stack;
        game::name_tag_on_site(&ctx);
        const std_wstring* shown = reinterpret_cast<const std_wstring*>(stack[1]);
        REQUIRE(shown != &line);
        CHECK(std::wstring(shown->bx.ptr, shown->size) == std::wstring(L"Great Serpent") + game_line);
    }

    char id[64] = {};
    REQUIRE(api->creature_kind_of(server, h, id, sizeof id) == KY_OK);
    CHECK(std::string(id) == "t:snake");
    CHECK(api->creature_kind_of(server, h, id, 4) == KY_E_BUFFER);

    // an unknown kind makes nothing
    rec.calls.clear();
    s.kind = "a:unicorn";
    h = 77;
    CHECK(api->creature_spawn(server, &s, &h) == KY_E_NOT_FOUND);
    CHECK(h == 0);
    CHECK(rec.calls.empty());
    CHECK_MESSAGE(contains(game::last_refusal(), "no creature kind 'a:unicorn' is registered"), game::last_refusal());
    // a kind this world has no number for makes nothing either
    game::CreatureKind none;
    none.id = "t:none";
    none.mod = "t";
    none.name = "None";
    game::creature_kind_add_for_test(none);
    s.kind = "t:none";
    CHECK(api->creature_spawn(server, &s, &h) == KY_E_NOT_FOUND);
    CHECK(rec.calls.empty());
    CHECK_MESSAGE(contains(game::last_refusal(), "no free creature type number for 't:none'"), game::last_refusal());
    // a kind and a type of the game's together are refused
    s.kind = "t:snake";
    s.entity_type = 37;
    CHECK(api->creature_spawn(server, &s, &h) == KY_E_INVALID_ARG);
    CHECK(rec.calls.empty());
    // a 1.5 caller's struct ends before `kind`: what lies there is not read
    s = slime();
    s.size = 72;
    s.kind = "a:unicorn";
    REQUIRE(api->creature_spawn(server, &s, &h) == KY_OK);
    CHECK(g_slots[g_slot_count - 1]->data.entity_type == 37);
    // a creature of the game's own types has no kind
    id[0] = 'x';
    CHECK(api->creature_kind_of(server, h, id, sizeof id) == KY_E_NOT_FOUND);
    CHECK(id[0] == 0);
    game::on_world_exit();
}

TEST_CASE("game: a server sends a player their own companion at any distance") {
    std::vector<uint8_t> room_pet(sizeof(cube_Creature), 0), room_player(sizeof(cube_Creature), 0);
    cube_Creature* pet = reinterpret_cast<cube_Creature*>(room_pet.data());
    cube_Creature* player = reinterpret_cast<cube_Creature*>(room_player.data());
    player->id = 2;
    pet->data.hostile_type = 5;
    pet->data.parent_owner = 2;
    // the site's view: the map node with the creature at +0x18, and the player's creature below EBP
    uintptr_t node[8] = {};
    node[0x18 / 4] = (uintptr_t)pet;
    uintptr_t frame[64] = {};
    const uintptr_t ebp = (uintptr_t)(frame + 63);
    *reinterpret_cast<cube_Creature**>(ebp - 0xB4) = player;
    const auto distance = [&] {
        KyubuCpuContext ctx = {};
        ctx.esi = (uint32_t)(uintptr_t)node;
        ctx.ebp = (uint32_t)ebp;
        ctx.xmm[1].f32[0] = 90000.0f;   // 300 blocks, squared
        game::pet_on_range_site(&ctx);
        return ctx.xmm[1].f32[0];
    };
    CHECK(distance() == 0.0f);
    pet->data.parent_owner = 3;   // another player's
    CHECK(distance() == 90000.0f);
    pet->data.parent_owner = 2;
    pet->data.hostile_type = 1;   // not a companion
    CHECK(distance() == 90000.0f);
}
