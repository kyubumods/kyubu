// The worldgen primitive (docs/events.md, worldgen.zone).
//
// cube::World::zoneGeneratedSite is the point of cube::World::generateZone after the game's terrain, dungeons, houses, plants and
// creatures, and before the zone's saved state is loaded and its sunlight computed. ESI holds the World and EDI the new Zone, which
// is not yet in its region slot: only the zone thread sees it, so the pointer is good for the call and nowhere else.
//
// The event runs on the zone thread, not the game thread. While it runs, this thread is marked as inside it: the worldgen calls
// (worldgen_blocks.cpp) need the mark, and every other game call is refused with KY_E_PHASE (WorldAccess), since the World it would touch
// belongs to the game thread.
#include "worldgen.h"

#include "cubeworld/functions.h"
#include "cubeworld/types.h"
#include "events.h"
#include "game.h"
#include "hooks.h"
#include "loader.h"
#include "log.h"
#include "structures.h"
#include "symbols.h"

namespace kyubu::game {

namespace {

thread_local const WorldgenZone* t_zone = nullptr;
KyubuId g_hook = 0;

// Marks this thread as inside the event for the scope's life; nests (the outer mark comes back).
struct Scope {
    const WorldgenZone* prev;
    explicit Scope(const WorldgenZone* z) : prev(t_zone) { t_zone = z; }
    ~Scope() { t_zone = prev; }
};

WorldgenZone make_zone(cube_World* w, cube_Zone* z) {
    WorldgenZone g;
    g.world = w;
    g.zone = z;
    g.zone_x = z->zone_x;
    g.zone_y = z->zone_y;
    g.seed = w->seed;
    g.side = worldgen_side();
    return g;
}

void on_site(KyubuCpuContext* ctx) {
    auto* w = reinterpret_cast<cube_World*>(ctx->esi);
    auto* z = reinterpret_cast<cube_Zone*>(ctx->edi);
    if (!w || !z) return;
    worldgen_raise(w, z);
}

}  // namespace

const WorldgenZone* worldgen_zone() { return t_zone; }
bool in_worldgen() { return t_zone != nullptr; }

KyubuSide worldgen_side() { return side_active(KY_SIDE_SERVER) ? KY_SIDE_SERVER : KY_SIDE_CLIENT; }

void worldgen_raise(cube_World* world, cube_Zone* zone) {
    WorldgenZone g = make_zone(world, zone);
    KyubuWorldgenZoneData d = {};
    d.world = world;
    d.zone = zone;
    d.zone_x = g.zone_x;
    d.zone_y = g.zone_y;
    d.seed = g.seed;
    Scope s(&g);
    zone_capture_zone(false);  // before the structures: the zone as the game made it
    structures_build_zone();   // the mods' structures first, so a handler sees them (structures.h)
    zone_capture_zone(true);   // and after them
    Events::get().emit("worldgen.zone", g.side, &d, sizeof d);
    for (const auto& [mod, n] : g.clipped)
        KINFO("worldgen: zone %d %d: %u writes of %s were outside the zone or the z range and were not made", g.zone_x, g.zone_y, n,
              mod.c_str());
}

void worldgen_scope_for_test(cube_World* world, cube_Zone* zone, const std::function<void()>& fn) {
    WorldgenZone g = make_zone(world, zone);
    Scope s(&g);
    fn();
}

void install_worldgen_hook() {
    if (g_hook) return;
    std::string why;
    if (!available(Prim::worldgen, &why)) {
        KINFO("worldgen: worldgen.zone is off: %s", why.c_str());
        Events::get().set_unavailable("worldgen.zone", "worldgen is unavailable: " + why);
        return;
    }
    const KyubuSide side = L().host.host == KY_HOST_SERVER ? KY_SIDE_SERVER : KY_SIDE_CLIENT;
    const uintptr_t site = verified_symbol(CW_SYM_cube_World_zoneGeneratedSite, &why);
    if (!site || Hooks::get().hook_mid("kyubu", site, side, on_site, &g_hook, &why) != KY_OK) {
        KERROR("worldgen: worldgen.zone is off: %s", why.c_str());
        Events::get().set_unavailable("worldgen.zone", "the worldgen hook failed: " + why);
        g_hook = 0;
        return;
    }
    KINFO("worldgen: installed at %s", CW_SYM_cube_World_zoneGeneratedSite);
}

void remove_worldgen_hook() {
    if (g_hook) Hooks::get().remove("kyubu", g_hook);
    g_hook = 0;
}

}  // namespace kyubu::game
