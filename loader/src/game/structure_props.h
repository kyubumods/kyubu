// Structures: what a prop becomes in the game (docs/structures.md, Props).
//
// A prop's kind has a [props.<kind>] table in the structure file; `becomes` says object, light, spawn or none, and the params say
// which. The prop's own params come first (its marker's, a drawn choice's, then the table's: grow.h), then the table's for a key
// the prop lacks (a custom generator's props). Unknown keys are left alone, so a mod may read its own from structure_layout.
//
// object (worldgen_object_add):
//   object = "chest"     a name (door, big_door, window, spike_trap, chest, table, stool, bed, barrel) or a type number 0 to 127
//   state = "1"          1 (default): a closed door, an unopened chest; 0 open or used
//   box = "2 1 3"        the object's box in blocks before the turn; default the prop's cells, turned back by its facing
// light (worldgen_light_add):
//   light = "torch"      torch (the yellow one, 54), red_torch, green_torch, blue_torch, yellow_torch, plant_torch, lantern,
//                        chandelier, or a plant model number 0 to 127; default torch
//   color = "0.8 0.7 0.2"   default the yellow torch's; scale = "0.0625" (default); support = "true" (default), lit = "true"
// spawn (worldgen_spawn_add; the side that owns creatures only, a joined client skips it):
//   entity = "52"        the cube::EntityType number (needed)
//   hostile = "1"        the cube::HostileType (default 1, hostile)
//   level = "zone"       a number, or "zone" (default): the zone's map cell level, at least 1
//   power = "0"          the "+N", 0 to 4 (default 0; a claimed dungeon's +N); elite = "true" adds 0x200, dungeon = "true"
//                        0x1000 (default true in an instance that claimed a game dungeon, else false)
//   radius = "0"         blocks (0: the game's 200)
// model (prop_group_set's props, drawn by the loader on Cube.exe; Server.exe skips them without a message):
//   model = "kd:barrel"  a kyubu:models id (needed); one the registry does not hold is logged with the structure and not drawn
//   scale = "0.0625"     blocks a voxel (default 1/16, the game's furniture); yaw = "0" radians, added to the facing's quarter turns
//   pivot = "10 5 0"     voxels (default: the middle of the model's footprint at its bottom)
//   glow = "false"       full light; block_light = "true" (default): lit as the blocks round it; shininess = "0" (0 to 1)
// Position: an object and a spawn stand at the middle of the prop's cells, on their bottom; a light and a model too. The facing turns them:
// +x 0, +y 1, -x 2, -y 3 quarter turns (an object's rotation, a light's and a spawn's 90 degrees each); +z and -z are 0.
#pragma once
#include "common.h"

#include <deque>
#include <string>
#include <vector>

#include "structgen/layout.h"
#include "structgen/structure.h"

namespace kyubu::game {

// What a zone gives its props: the side the event runs on, the zone's level, the +N of its spawns, and whether they are a dungeon's
// (the appearance flag 0x1000 by default). A claimed dungeon (placement vanilla_dungeon) gives its cell's level and +N, and true.
struct PropZone {
    KyubuSide side = KY_SIDE_NONE;
    int32_t level = 1;
    uint8_t power = 0;
    bool dungeon = false;
};

// The value of `key` for the prop: its own params, then its table's; null when neither has it.
const std::string* prop_param(const structgen::Prop& p, const structgen::PropTable* t, const std::string& key);

// The game thing a prop becomes. False with the reason when a param is wrong.
bool prop_to_object(const structgen::Prop& p, const structgen::PropTable* t, KyubuWorldgenObject* out, std::string* why);
bool prop_to_light(const structgen::Prop& p, const structgen::PropTable* t, KyubuWorldgenLight* out, std::string* why);
bool prop_to_spawn(const structgen::Prop& p, const structgen::PropTable* t, const PropZone& z, KyubuWorldgenSpawn* out,
                   std::string* why);
// A model prop: `*out` with its `model` pointing at `*model`.
bool prop_to_model(const structgen::Prop& p, const structgen::PropTable* t, KyubuModelProp* out, std::string* model, std::string* why);

// The model props of one structure instance in one zone, gathered while its props are added and set as one group after.
struct ModelPropBatch {
    std::vector<KyubuModelProp> props;
    std::deque<std::string> models;   // the props' model ids (a deque: the pointers stay)
};

// Adds the prop to the zone of this thread's worldgen.zone through the worldgen calls, in the name of `self` (the owning mod).
// True when something was added; a prop that becomes nothing, a spawn on a joined client, and a refusal (logged with the
// structure's name) give false.
// A model prop goes into `models`, with its model checked in kyubu:models; with no `models` (Server.exe) it is skipped.
bool structure_prop_add(KyubuModHandle self, const structgen::Structure& s, const structgen::Prop& p, const PropZone& z,
                        const std::string& structure, ModelPropBatch* models = nullptr);

}  // namespace kyubu::game
