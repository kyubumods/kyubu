// What a mod adds to a zone besides blocks, from worldgen.zone (docs/game-api.md,
// worldgen): worldgen_object_add, worldgen_light_add and worldgen_spawn_add. Atlas world.md, World generation, has the lists.
//
// Same rules as the block calls (worldgen_blocks.cpp): the event's zone, the event's side, no lock. The event runs before
// cube::Serializer::loadZone, which restores one state byte per object when the zone has as many objects as when it was saved, so
// an object a mod adds every time the zone is generated keeps its saved state (an opened chest) as the game's own do.
//
// Spawns. generateZone stores spawns.size() in cube::Zone.base_spawn_count and then calls refreshZonePopulation, which deletes the
// spawns from that index on and adds the mission population after them. So at the site the vector holds the zone's own spawns,
// then the population. A mod spawn is put in at index base_spawn_count and the count raised by one: a later refresh deletes only
// the population after it. The game gives a spawn the id ((zone_y << 16) + zone_x) << 8 + index; the population's ids are already
// given from their indices, so a mod spawn takes its index from the top (255, 254, ...) and never meets one of the game's. Then it is
// dressed and equipped as generateZone's last spawn loop does for the game's spawns (that loop has run before the site).
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <string>

#include "call.h"
#include "cubeworld/functions.h"
#include "cubeworld/types.h"
#include "game.h"
#include "modmanager.h"
#include "symbols.h"
#include "worldgen.h"

namespace kyubu::game {

namespace {

constexpr int64_t kBlock = 65536;
constexpr int64_t kZoneSide = 256;
constexpr int32_t kTypeMax = 127;
constexpr float kBoxMax = 64.0f;
constexpr float kScaleMax = 4.0f;
constexpr float kColorMax = 4.0f;
constexpr uint32_t kLightFlags = KY_WG_LIGHT_LIT | KY_WG_LIGHT_SUPPORT | KY_WG_LIGHT_SWAY;
constexpr int32_t kIdIndexes = 256;   // the game's ids keep 8 bits for the index in the zone
constexpr float kDefaultRadius = 200.0f;
constexpr int32_t kChestType = 10;
constexpr uint8_t kStocked = 2;             // a chest that spills its inventory on first use
constexpr size_t kObjectInventory = 0x48;   // cube::ZoneObject's cube::Inventory, up to its linked index
constexpr uint32_t kStockMax = 8;
static_assert(offsetof(cube_ZoneObject, linked_index) - kObjectInventory == 0x130, "the inventory fills the gap");

static_assert(sizeof(cube_ZoneObject) == 0x188 && sizeof(cube_Plant) == 0x40 && sizeof(cube_Spawn) == 0x10F0, "the game's sizes");

const WorldgenListFns* g_test = nullptr;

bool inside(const WorldgenZone* z, const int64_t pos[3]) {
    const int64_t x0 = int64_t(z->zone_x) * kZoneSide * kBlock, y0 = int64_t(z->zone_y) * kZoneSide * kBlock;
    return pos[0] >= x0 && pos[0] < x0 + kZoneSide * kBlock && pos[1] >= y0 && pos[1] < y0 + kZoneSide * kBlock &&
           pos[2] >= int64_t(KY_WORLDGEN_Z_MIN) * kBlock && pos[2] < (int64_t(KY_WORLDGEN_Z_MAX) + 1) * kBlock;
}

bool in_range(float v, float lo, float hi) { return v >= lo && v <= hi; }   // false for NaN

// A game function by its symbol, or the call refused with KY_E_UNAVAILABLE naming it (the primitive is available, so this is only a
// belt to the braces).
template <class Fn>
Fn game_fn(GameCall& g, const char* sym) {
    std::string why;
    Fn f = (Fn)verified_symbol(sym, &why);
    if (!f) g.refuse(KY_E_UNAVAILABLE, std::string(sym) + ": " + why);
    return f;
}

void set_pos(cube_LongVector3& out, const int64_t pos[3]) {
    out.x = pos[0];
    out.y = pos[1];
    out.z = pos[2];
}

KyubuResult KYUBU_CALL k_worldgen_object_add(KyubuModHandle self, const KyubuWorldgenObject* o, uint32_t* index) {
    GameCall g(self, Prim::worldgen_objects, "worldgen_object_add");
    if (!g) return g.result();
    if (!o || o->size < sizeof(KyubuWorldgenObject)) return g.refuse(KY_E_INVALID_ARG, "object is NULL or short");
    if (o->type < 0 || o->type > kTypeMax) return g.refuse(KY_E_INVALID_ARG, "type is outside 0 to 127");
    for (float s : o->box)
        if (!in_range(s, 0.0f, kBoxMax)) return g.refuse(KY_E_INVALID_ARG, "a side of box is outside 0 to 64");
    if (o->state > 2) return g.refuse(KY_E_INVALID_ARG, "state is above 2");
    const WorldgenZone* z = worldgen_zone();
    if (!inside(z, o->pos)) return KY_E_REFUSED;
    cw_cube_ZoneObject_ctor_fn ctor = nullptr;
    cw_ZoneObjectVector_push_back_fn push = nullptr;
    if (!g_test) {
        ctor = game_fn<cw_cube_ZoneObject_ctor_fn>(g, CW_SYM_cube_ZoneObject_ctor);
        push = game_fn<cw_ZoneObjectVector_push_back_fn>(g, CW_SYM_ZoneObjectVector_push_back);
        if (!ctor || !push) return g.result();
    }
    // The game's constructor (state 1, an empty inventory that owns no memory, no link), then the fields the generators set.
    alignas(8) unsigned char buf[sizeof(cube_ZoneObject)];
    auto* obj = reinterpret_cast<cube_ZoneObject*>(buf);
    if (g_test) g_test->object_ctor(obj);
    else ctor(obj, nullptr);
    obj->type = o->type;
    set_pos(obj->pos, o->pos);
    obj->rotation = int32_t(((o->rotation % 4) + 4) % 4);
    obj->size.x = o->box[0];
    obj->size.y = o->box[1];
    obj->size.z = o->box[2];
    obj->state = o->state;
    std_vector* v = &z->zone->objects;
    if (g_test) g_test->object_push(v, obj);
    else push(v, nullptr, obj);
    // The inventory is empty, so the local copy owns nothing and needs no destructor.
    if (index) *index = uint32_t(((const char*)v->last - (const char*)v->first) / sizeof(cube_ZoneObject)) - 1;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_worldgen_chest_stock(KyubuModHandle self, uint32_t index, int32_t level, int32_t rarity, uint32_t count) {
    GameCall g(self, Prim::worldgen_loot, "worldgen_chest_stock");
    if (!g) return g.result();
    if (level < 1 || level > 32767) return g.refuse(KY_E_INVALID_ARG, "level is outside 1 to 32767");
    if (rarity < 0 || rarity > 4) return g.refuse(KY_E_INVALID_ARG, "rarity is outside 0 to 4");
    if (count < 1 || count > kStockMax) return g.refuse(KY_E_INVALID_ARG, "count is outside 1 to 8");
    const WorldgenZone* z = worldgen_zone();
    std_vector* v = &z->zone->objects;
    const size_t objects = size_t((const char*)v->last - (const char*)v->first) / sizeof(cube_ZoneObject);
    if (index >= objects) return g.refuse(KY_E_NOT_FOUND, "no object of that index in this zone");
    cube_ZoneObject* chest = reinterpret_cast<cube_ZoneObject*>(v->first) + index;
    if (chest->type != kChestType) return g.refuse(KY_E_INVALID_ARG, "the object is not a chest");
    cw_item_generate_fn first = nullptr;
    cw_item_generate_alt_fn second = nullptr;
    cw_inventory_add_fn add = nullptr;
    if (!g_test) {
        first = game_fn<cw_item_generate_fn>(g, CW_SYM_item_generate);
        second = game_fn<cw_item_generate_alt_fn>(g, CW_SYM_item_generate_alt);
        add = game_fn<cw_inventory_add_fn>(g, CW_SYM_inventory_add);
        if (!first || !second || !add) return g.result();
    }
    void* inventory = reinterpret_cast<uint8_t*>(chest) + kObjectInventory;
    for (uint32_t i = 0; i < count; ++i) {
        cube_ItemData item;
        std::memset(&item, 0, sizeof item);
        if (g_test) {
            g_test->generate(z->world, &item, int16_t(level), uint8_t(rarity));
            g_test->stock(inventory, &item);
            continue;
        }
        // The game flips a coin between its two generators; any category (-1). Tab -1: the item's own bag.
        if (std::rand() & 1) first(z->world, nullptr, &item, int16_t(level), uint8_t(rarity), -1);
        else second(z->world, nullptr, &item, int16_t(level), uint8_t(rarity), -1);
        add(reinterpret_cast<cube_Inventory*>(inventory), nullptr, &item, -1);
    }
    chest->state = kStocked;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_worldgen_light_add(KyubuModHandle self, const KyubuWorldgenLight* l) {
    GameCall g(self, Prim::worldgen_objects, "worldgen_light_add");
    if (!g) return g.result();
    if (!l || l->size < sizeof(KyubuWorldgenLight)) return g.refuse(KY_E_INVALID_ARG, "light is NULL or short");
    if (l->type < 0 || l->type > kTypeMax) return g.refuse(KY_E_INVALID_ARG, "type is outside 0 to 127");
    if (!(l->scale > 0.0f && l->scale <= kScaleMax)) return g.refuse(KY_E_INVALID_ARG, "scale is outside (0, 4]");
    for (float c : l->color)
        if (!in_range(c, 0.0f, kColorMax)) return g.refuse(KY_E_INVALID_ARG, "a colour is outside 0 to 4");
    if (l->rotation != l->rotation) return g.refuse(KY_E_INVALID_ARG, "rotation is not a number");
    if (l->flags & ~kLightFlags) return g.refuse(KY_E_INVALID_ARG, "unknown flag");
    const WorldgenZone* z = worldgen_zone();
    if (!inside(z, l->pos)) return KY_E_REFUSED;
    cw_PlantList_push_back_fn push = nullptr;
    if (!g_test) {
        push = game_fn<cw_PlantList_push_back_fn>(g, CW_SYM_PlantList_push_back);
        if (!push) return g.result();
    }
    // A plant has no constructor of its own worth calling: white light and the support flag, all of which is set here. The
    // daylight is filled at the end of generateZone.
    cube_Plant p;
    std::memset(&p, 0, sizeof p);
    p.type = l->type;
    set_pos(p.pos, l->pos);
    p.scale = l->scale;
    p.rotation = l->rotation;
    p.color.x = l->color[0];
    p.color.y = l->color[1];
    p.color.z = l->color[2];
    p.flags = l->flags;
    if (g_test) g_test->plant_push(&z->zone->plants, &p);
    else push(&z->zone->plants, nullptr, &p);
    return KY_OK;
}

// Plants are not blocks: the game's grass, flowers and reeds are entries of the zone's std::list<cube::Plant>, each standing at a
// position, so a cut in the ground leaves them hanging. This unlinks every plant whose position lies in the block box and frees
// its node with the game's operator delete (PlantList::push_back allocates the nodes with operator new). The list is a sentinel
// head with nodes of next, prev and the 0x40-byte plant (zone_capture.cpp walks it the same way).
KyubuResult KYUBU_CALL k_worldgen_plants_remove(KyubuModHandle self, const int32_t min[3], const int32_t max[3], uint32_t* removed) {
    GameCall g(self, Prim::worldgen_objects, "worldgen_plants_remove");
    if (!g) return g.result();
    if (removed) *removed = 0;
    if (!min || !max) return g.refuse(KY_E_INVALID_ARG, "min or max is NULL");
    for (int i = 0; i < 3; ++i)
        if (min[i] > max[i]) return g.refuse(KY_E_INVALID_ARG, "a min is above its max");
    cw_operator_delete_fn release = nullptr;
    if (!g_test) {
        release = game_fn<cw_operator_delete_fn>(g, CW_SYM_operator_delete);
        if (!release) return g.result();
    }
    const WorldgenZone* z = worldgen_zone();
    std_list* list = &z->zone->plants;
    std_list_node* head = list->head;
    if (!head) return KY_OK;
    const int64_t lo[3] = {int64_t(min[0]) * kBlock, int64_t(min[1]) * kBlock, int64_t(min[2]) * kBlock};
    const int64_t hi[3] = {(int64_t(max[0]) + 1) * kBlock, (int64_t(max[1]) + 1) * kBlock, (int64_t(max[2]) + 1) * kBlock};
    uint32_t n = 0;
    uint32_t guard = list->size;   // the count the list claims: a bound for a damaged ring
    for (std_list_node* node = head->next; node && node != head && guard-- > 0;) {
        std_list_node* next = node->next;
        const auto* p = reinterpret_cast<const cube_Plant*>(reinterpret_cast<const uint8_t*>(node) + sizeof(std_list_node));
        if (p->pos.x >= lo[0] && p->pos.x < hi[0] && p->pos.y >= lo[1] && p->pos.y < hi[1] && p->pos.z >= lo[2] && p->pos.z < hi[2]) {
            node->prev->next = node->next;
            node->next->prev = node->prev;
            --list->size;
            if (g_test) g_test->release(node);
            else release(node);
            ++n;
        }
        node = next;
    }
    if (removed) *removed = n;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_worldgen_spawn_add(KyubuModHandle self, const KyubuWorldgenSpawn* s, int64_t* creature_id) {
    GameCall g(self, Prim::worldgen_spawns, "worldgen_spawn_add");
    if (!g) return g.result();
    if (!s || s->size < sizeof(KyubuWorldgenSpawn)) return g.refuse(KY_E_INVALID_ARG, "spawn is NULL or short");
    if (s->level < 1) return g.refuse(KY_E_INVALID_ARG, "level is below 1");
    if (s->hostile_type < 1 || s->hostile_type > 255) return g.refuse(KY_E_INVALID_ARG, "hostile_type is outside 1 to 255");
    if (s->power_base > 4) return g.refuse(KY_E_INVALID_ARG, "power_base is above 4");
    if (!(s->radius >= 0.0f)) return g.refuse(KY_E_INVALID_ARG, "radius is negative");
    if (s->rotation != s->rotation) return g.refuse(KY_E_INVALID_ARG, "rotation is not a number");
    const WorldgenZone* z = worldgen_zone();
    if (z->side != KY_SIDE_SERVER)
        return g.refuse(KY_E_SIDE, "spawns are added where creatures are owned (Server.exe, single player); this is a joined client");
    if (!inside(z, s->pos)) return KY_E_REFUSED;
    cube_Zone* zone = z->zone;
    std_vector* v = &zone->spawns;
    const int32_t count = int32_t(((const char*)v->last - (const char*)v->first) / sizeof(void*));
    const int32_t base = zone->base_spawn_count;
    if (base < 0 || base > count) return g.refuse(KY_E_INTERNAL, "the zone's base_spawn_count is outside its spawn vector");
    if (z->mod_spawns >= KY_WORLDGEN_SPAWNS_MAX) return KY_E_REFUSED;
    if (count >= kIdIndexes - KY_WORLDGEN_SPAWNS_MAX) return KY_E_REFUSED;   // the game's own indexes would reach the mods' ids
    cw_operator_new_fn alloc = nullptr;
    cw_cube_Spawn_ctor_fn ctor = nullptr;
    cw_IntVector_push_back_fn push = nullptr;
    cw_creature_appearance_for_type_fn look = nullptr;
    cw_spawn_equipment_fn equip = nullptr;
    if (!g_test) {
        alloc = game_fn<cw_operator_new_fn>(g, CW_SYM_operator_new);
        ctor = game_fn<cw_cube_Spawn_ctor_fn>(g, CW_SYM_cube_Spawn_ctor);
        push = game_fn<cw_IntVector_push_back_fn>(g, CW_SYM_IntVector_push_back);
        look = game_fn<cw_creature_appearance_for_type_fn>(g, CW_SYM_creature_appearance_for_type);
        equip = game_fn<cw_spawn_equipment_fn>(g, CW_SYM_spawn_equipment);
        if (!alloc || !ctor || !push || !look || !equip) return g.result();
    }
    // The game's allocator, since refreshZonePopulation and the zone's destructor delete spawns with operator_delete.
    void* block = g_test ? g_test->alloc(sizeof(cube_Spawn)) : alloc(sizeof(cube_Spawn));
    if (!block) return g.refuse(KY_E_INTERNAL, "the game's allocator returned NULL");
    auto* sp = g_test ? g_test->spawn_ctor((cube_Spawn*)block) : ctor((cube_Spawn*)block, nullptr);
    sp->hostile_type = s->hostile_type;
    sp->entity_type = s->entity_type;
    sp->level = s->level;
    set_pos(sp->pos, s->pos);
    sp->rotation = s->rotation;
    sp->power_base = s->power_base;
    if (s->radius > 0.0f) sp->spawn_radius = s->radius;
    else sp->spawn_radius = kDefaultRadius;
    const int32_t index = kIdIndexes - 1 - int32_t(z->mod_spawns);
    sp->creature_id = ((int64_t(z->zone_y) << 16) + z->zone_x) * kIdIndexes + index;
    // Dressed and equipped as the game's own spawns are (generateZone's last loop: appearance from the entity type, then the
    // worn items at the spawn's level). The flags go on before and again after, so the appearance call cannot drop them.
    sp->appearance.flags = uint16_t(sp->appearance.flags | s->appearance_flags);
    if (g_test) g_test->look(&sp->entity_type, &sp->appearance, nullptr);
    else look(&sp->entity_type, &sp->appearance, nullptr);
    sp->appearance.flags = uint16_t(sp->appearance.flags | s->appearance_flags);
    if (g_test) g_test->equip(z->world, sp, 0);
    else equip(z->world, nullptr, sp, 0);
    // Appended, then moved down to index base_spawn_count, before the population; the count raised over it.
    if (g_test) g_test->pointer_push(v, &sp);
    else push(v, nullptr, &sp);
    void** first = (void**)v->first;
    const int32_t last = count;   // the new one's index
    for (int32_t i = last; i > base; --i) first[i] = first[i - 1];
    first[base] = sp;
    zone->base_spawn_count = base + 1;
    ++z->mod_spawns;
    if (creature_id) *creature_id = sp->creature_id;
    return KY_OK;
}

}  // namespace

void worldgen_list_fns_for_test(const WorldgenListFns* fns) { g_test = fns; }

void fill_worldgen_lists(KyubuApi& a) {
    a.worldgen_object_add = k_worldgen_object_add;
    a.worldgen_light_add = k_worldgen_light_add;
    a.worldgen_plants_remove = k_worldgen_plants_remove;
    a.worldgen_chest_stock = k_worldgen_chest_stock;
    a.worldgen_spawn_add = k_worldgen_spawn_add;
}

}  // namespace kyubu::game
