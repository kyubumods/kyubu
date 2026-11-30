// The items primitive: putting an item into a creature's bags with the game's own insert (docs/game-api.md, creature_give_item;
// mapping/atlas/primitives.md, Items).
#include <cstddef>
#include <cstring>

#include "call.h"
#include "cubeworld/functions.h"
#include "game.h"
#include "log.h"
#include "symbols.h"
#include "world.h"
#include "world_step.h"

namespace kyubu::game {

namespace {

constexpr uint32_t kItemMinSize = offsetof(KyubuItem, level) + sizeof(int32_t);
constexpr uint32_t kCoinMaterialCopper = 10, kCoinMaterialGold = 11, kCoinMaterialSilver = 12;   // what inventory_add counts

// Why a KyubuItem is not acceptable (creature_give_item and world_drop_item); "" when it is.
std::string item_problem(const KyubuItem* item) {
    if (!item || item->size < kItemMinSize)
        return item ? fmt("item->size is %u, below %u", item->size, kItemMinSize) : "item is NULL";
    if (item->type < 1 || item->type > KY_ITEM_TYPE_MAX)
        return fmt("type is %u, outside 1 to %u", (unsigned)item->type, KY_ITEM_TYPE_MAX);
    if (item->rarity > 4) return fmt("rarity is %u, above 4", (unsigned)item->rarity);
    if (item->level < 1 || item->level > 32767) return fmt("level is %d, outside 1 to 32767", (int)item->level);
    if (item->type == KY_ITEM_TYPE_COINS && item->material != kCoinMaterialCopper && item->material != kCoinMaterialGold &&
        item->material != kCoinMaterialSilver)
        return fmt("coins need material 10, 11 or 12, not %u", (unsigned)item->material);
    return "";
}

void fill_item_data(const KyubuItem* item, cube_ItemData* data) {
    memset(data, 0, sizeof *data);
    data->type = item->type;
    data->sub_type = item->sub_type;
    data->modifier = item->modifier;
    data->rarity = item->rarity;
    data->material = item->material;
    data->level = (int16_t)item->level;
}

KyubuResult KYUBU_CALL k_creature_give_item(KyubuModHandle self, KyubuCreature c, const KyubuItem* item) {
    GameCall g(self, Prim::items, "creature_give_item");   // client-only (kSideRules)
    if (!g) return g.result();
    const std::string bad = item_problem(item);
    if (!bad.empty()) return g.refuse(KY_E_INVALID_ARG, bad);
    cube_Creature* cr = g.creature(c);
    if (!cr || !g.owns(cr)) return g.result();
    const cw_inventory_add_fn add = (cw_inventory_add_fn)verified_symbol(CW_SYM_inventory_add);
    if (!add) return g.refuse(KY_E_UNAVAILABLE, "the game's inventory insert is not mapped for this build");

    cube_ItemData data;
    fill_item_data(item, &data);
    add(&cr->inventory, nullptr, &data, -1);
    return KY_OK;
}

// One zone is 2^24 units (256 blocks of 65,536) on each of x and y.
int32_t zone_of(int64_t units) { return (int32_t)(units >> 24); }   // arithmetic shift: floor, also below 0

KyubuResult KYUBU_CALL k_world_drop_item(KyubuModHandle self, const KyubuItem* item, const int64_t* pos) {
    GameCall g(self, Prim::world_drop, "world_drop_item");   // server side only (kSideRules): a joined client has none
    if (!g) return g.result();
    const std::string bad = item_problem(item);
    if (!bad.empty()) return g.refuse(KY_E_INVALID_ARG, bad);
    if (!pos) return g.refuse(KY_E_INVALID_ARG, "pos is NULL");
    if (!in_step() || step_world() != g.world())
        return g.refuse(KY_E_PHASE, "not inside a World step: call it from sim.world_step, or later in the same step");
    std::string why;
    const auto drop = (cw_cube_World_dropItem_fn)verified_symbol(CW_SYM_cube_World_dropItem, &why);
    const auto zone = drop ? (cw_cube_World_getZone_fn)verified_symbol(CW_SYM_cube_World_getZone, &why) : nullptr;
    if (!drop || !zone) return g.refuse(KY_E_UNAVAILABLE, "the drop is not mapped for this build: " + why);
    // dropItem returns at once for a zone that is not loaded
    cube_Zone* zz = zone(g.world(), nullptr, zone_of(pos[0]), zone_of(pos[1]));
    if (!zz)
        return g.refuse(KY_E_NOT_FOUND, fmt("the zone %d, %d is not loaded", zone_of(pos[0]), zone_of(pos[1])));
    cube_ItemData data;
    fill_item_data(item, &data);
    int64_t at[3] = {pos[0], pos[1], pos[2]};
    // the game picks its own rotation; the scale is the game's for a dropped item (1.0 in, 1/14 on the ground)
    drop(g.world(), nullptr, &data, at, 0.0f, 1.0f, step_effects());
    return KY_OK;
}

constexpr size_t kPetSlot = 12;   // cube::CreatureData.equipment[12]: the pet item (probe pet-build-0720)

// The item of one equipment slot into `out`, for creature_pet_item_get and creature_equipment_get.
KyubuResult read_equipment(GameCall& g, KyubuCreature c, size_t slot, KyubuItem* out) {
    if (!out || out->size < kItemMinSize)
        return g.refuse(KY_E_INVALID_ARG, out ? fmt("out->size is %u, below %u", out->size, kItemMinSize) : "out is NULL");
    const cube_Creature* cr = g.creature(c);
    if (!cr) return g.result();
    const cube_ItemData& it = cr->data.equipment[slot];
    const uint32_t size = out->size;
    memset(out, 0, size < sizeof *out ? size : sizeof *out);   // an empty slot reads as type 0
    out->size = size;
    if (it.type == 0) return KY_OK;
    out->type = it.type;
    out->sub_type = it.sub_type;
    out->rarity = it.rarity;
    out->material = it.material;
    out->modifier = it.modifier;
    out->level = it.level;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_creature_pet_item_get(KyubuModHandle self, KyubuCreature c, KyubuItem* out) {
    GameCall g(self, Prim::pet_item, "creature_pet_item_get");   // both sides, any creature (no owner check: a read)
    if (!g) return g.result();
    return read_equipment(g, c, kPetSlot, out);
}

constexpr size_t kEquipmentSlots = 13;   // cube::CreatureData.equipment

KyubuResult KYUBU_CALL k_creature_equipment_get(KyubuModHandle self, KyubuCreature c, uint32_t slot, KyubuItem* out) {
    GameCall g(self, Prim::pet_item, "creature_equipment_get");
    if (!g) return g.result();
    if (slot >= kEquipmentSlots) return g.refuse(KY_E_INVALID_ARG, fmt("slot is %u, above %u", slot, (unsigned)kEquipmentSlots - 1));
    return read_equipment(g, c, slot, out);
}

constexpr uint8_t kPetItemType = 19;

// The game's own click on the pet slot (GameController, left click on equipment.pet): the item that is there goes into the bags with
// inventory_add (the whole ItemData, so its upgrades and the name kept in them survive), then the new item is written. The game never
// refuses a pet: inventory_add grows a bag with no empty slot, so there is no "bags full" to report.
KyubuResult KYUBU_CALL k_creature_pet_item_equip(KyubuModHandle self, KyubuCreature c, const KyubuItem* item) {
    GameCall g(self, Prim::pet_equip, "creature_pet_item_equip");   // client-only (kSideRules)
    if (!g) return g.result();
    const std::string bad = item_problem(item);
    if (!bad.empty()) return g.refuse(KY_E_INVALID_ARG, bad);
    if (item->type != kPetItemType) return g.refuse(KY_E_INVALID_ARG, fmt("type is %u, a pet item is type %u", (unsigned)item->type, (unsigned)kPetItemType));
    cube_Creature* cr = g.creature(c);
    if (!cr || !g.owns(cr)) return g.result();
    const cw_inventory_add_fn add = (cw_inventory_add_fn)verified_symbol(CW_SYM_inventory_add);
    if (!add) return g.refuse(KY_E_UNAVAILABLE, "the game's inventory insert is not mapped for this build");

    cube_ItemData& slot = cr->data.equipment[kPetSlot];
    if (slot.type != 0) add(&cr->inventory, nullptr, &slot, -1);   // before the write: the insert copies the item
    fill_item_data(item, &slot);
    return KY_OK;
}

}  // namespace

void fill_items(KyubuApi& a) {
    a.creature_give_item = k_creature_give_item;
    a.world_drop_item = k_world_drop_item;
    a.creature_pet_item_get = k_creature_pet_item_get;
    a.creature_equipment_get = k_creature_equipment_get;
    a.creature_pet_item_equip = k_creature_pet_item_equip;
}

}  // namespace kyubu::game
