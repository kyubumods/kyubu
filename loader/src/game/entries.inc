/* The game API's entry list: its primitives, the mapping entries each one uses,
   and its API functions. This is the only place that says what the game API uses. The loader checks it at boot
   against the running build (game.cpp), and tests/tools/test_game_api_entries.py checks it against
   mapping/atlas/primitives.md, the mapping and kyubu_api.h.

     GAME_PRIMITIVE(id, "section of primitives.md")
     GAME_BUILDS(primitive, builds)              (optional) the builds the primitive is mapped for
     GAME_ENTRY(primitive, "mapping entry", kind, builds)
         kind:   field | type | global | call (the API calls it) | detour | site (a mid-function hook)
         builds: CLIENT (Cube.exe) | SERVER (Server.exe) | BOTH
     GAME_API(member of KyubuApi after the game marker, primitive or none)

   A primitive is available on the running build when each of its entries for that build is verified; every
   primitive also needs `world`. Without a GAME_BUILDS line a primitive is for both builds; with one it is unavailable
   on any other build ("not mapped for Server.exe yet"), whatever its entries say. The `call`, `detour`, `global` and
   `site` entries of a limited primitive name only its builds (layouts are shared, so `field` and `type` say BOTH). */

#ifndef GAME_PRIMITIVE
#define GAME_PRIMITIVE(id, section)
#endif
#ifndef GAME_BUILDS
#define GAME_BUILDS(primitive, builds)
#endif
#ifndef GAME_ENTRY
#define GAME_ENTRY(primitive, entry, kind, builds)
#endif
#ifndef GAME_API
#define GAME_API(member, primitive)
#endif

/* The World of each side, the game thread and the safe points around each World step. */
GAME_PRIMITIVE(world, "Foundation")
GAME_ENTRY(world, "cube::game_controller", global, CLIENT)
GAME_ENTRY(world, "cube::GameController.world", field, CLIENT)
GAME_ENTRY(world, "cube::World::update", detour, BOTH)
GAME_ENTRY(world, "cube::World.lock", field, BOTH)
GAME_ENTRY(world, "win32::CriticalSection", type, BOTH)
GAME_ENTRY(world, "cube::World.creatures", field, BOTH)
GAME_ENTRY(world, "std::map", type, BOTH)
GAME_ENTRY(world, "std::tree_node", type, BOTH)
GAME_ENTRY(world, "cube::World.local_player", field, BOTH)
GAME_ENTRY(world, "cube::World.joined", field, BOTH)

/* Creature handles and ownership. */
GAME_PRIMITIVE(handles, "Foundation")
GAME_ENTRY(handles, "cube::Creature::~Creature", detour, BOTH)
GAME_ENTRY(handles, "cube::Creature.id", field, BOTH)

/* A creature's state. Its functions pass creatures as handles, so they need
   `handles` too (GameCall checks it when it makes or resolves a handle). */
GAME_PRIMITIVE(entity_state, "Entity state")
GAME_ENTRY(entity_state, "cube::Creature.data", field, BOTH)
GAME_ENTRY(entity_state, "cube::CreatureData.pos", field, BOTH)
GAME_ENTRY(entity_state, "cube::CreatureData.velocity", field, BOTH)
GAME_ENTRY(entity_state, "cube::CreatureData.body_yaw", field, BOTH)
GAME_ENTRY(entity_state, "cube::CreatureData.hp", field, BOTH)
GAME_ENTRY(entity_state, "cube::CreatureData.level", field, BOTH)
GAME_ENTRY(entity_state, "cube::CreatureData.entity_type", field, BOTH)
GAME_ENTRY(entity_state, "cube::CreatureData.hostile_type", field, BOTH)

/* Building a creature with the game's own recipe (primitives.md, Spawn, steps 1 to 7). It writes Entity state's
   fields, so creature_spawn needs `entity_state` and `handles` too. Its calls are mapped on both builds (Server.exe's twins:
   Probe server-creature-build-0720). */
GAME_PRIMITIVE(spawn, "Spawn")
GAME_ENTRY(spawn, "operator_new", call, BOTH)
GAME_ENTRY(spawn, "cube::Creature::Creature", call, BOTH)
GAME_ENTRY(spawn, "cube::Creature::maxHp", call, BOTH)
GAME_ENTRY(spawn, "creature_appearance_for_type", call, BOTH)
GAME_ENTRY(spawn, "creature_map_slot", call, BOTH)
GAME_ENTRY(spawn, "cube::CreatureData.appearance", field, BOTH)
GAME_ENTRY(spawn, "cube::EntityType", type, BOTH)
GAME_ENTRY(spawn, "cube::HostileType", type, BOTH)
/* A spawn's quest (KyubuSpawn.quest): the creature is made a dungeon quest's target, as the game makes a vanilla
   dungeon's guards: its home zone (start_chunk, with a spawn index no zone has) and the target byte. Its death by a player's hit then
   completes the dungeon quest of the area holding that zone (cube::World::applyHit). */
GAME_PRIMITIVE(spawn_quest, "Spawn")
GAME_BUILDS(spawn_quest, CLIENT)
GAME_ENTRY(spawn_quest, "cube::CreatureData.start_chunk", field, BOTH)
GAME_ENTRY(spawn_quest, "cube::Creature.dungeon_mission_target", field, BOTH)

/* Step 8 of the recipe: the behaviours (primitives.md, Behavior). creature_spawn checks `behavior` when a spawn
   asks for any behaviour (the sequence, combat, look-at-player and random-walk kinds: monster, friendly, default), and
   also `behavior_companion` for KY_SPAWN_COMPANION and `behavior_path` for KY_SPAWN_GUARD, so a kind whose
   constructors are candidate is refused alone. The sequence, combat, look-at-player and random-walk calls are mapped on both
   builds, the companion one too too; the walk-path one on Cube.exe only (its Server.exe twin is candidate: nothing
   ran it yet). */
GAME_PRIMITIVE(behavior, "Behavior")
GAME_ENTRY(behavior, "operator_new", call, BOTH)
GAME_ENTRY(behavior, "cube::Creature.behavior", field, BOTH)
GAME_ENTRY(behavior, "cube::SequentialBehavior::SequentialBehavior", call, BOTH)
GAME_ENTRY(behavior, "cube::CombatBehavior::CombatBehavior", call, BOTH)
GAME_ENTRY(behavior, "cube::LookAtPlayerBehavior::LookAtPlayerBehavior", call, BOTH)
GAME_ENTRY(behavior, "cube::RandomWalkBehavior::RandomWalkBehavior", call, BOTH)
GAME_ENTRY(behavior, "std::list::push_back", call, BOTH)
GAME_PRIMITIVE(behavior_companion, "Behavior")
GAME_ENTRY(behavior_companion, "cube::CompanionBehavior::CompanionBehavior", call, BOTH)
GAME_PRIMITIVE(behavior_path, "Behavior")
GAME_BUILDS(behavior_path, CLIENT)
GAME_ENTRY(behavior_path, "cube::WalkPathBehavior::WalkPathBehavior", call, CLIENT)
GAME_ENTRY(behavior_path, "WaypointVector::push_back", call, CLIENT)

/* Adding an item to a creature's bags (docs/game-api.md, "Adding a function"; primitives.md, Items). It builds the item from
   a few verified ItemData fields and passes it to the game's insert. The call is mapped on Cube.exe only. */
GAME_PRIMITIVE(items, "Items")
GAME_BUILDS(items, CLIENT)
GAME_ENTRY(items, "cube::Creature.inventory", field, BOTH)
GAME_ENTRY(items, "cube::ItemData.type", field, BOTH)
GAME_ENTRY(items, "cube::ItemData.sub_type", field, BOTH)
GAME_ENTRY(items, "cube::ItemData.modifier", field, BOTH)
GAME_ENTRY(items, "cube::ItemData.rarity", field, BOTH)
GAME_ENTRY(items, "cube::ItemData.material", field, BOTH)
GAME_ENTRY(items, "cube::ItemData.level", field, BOTH)
GAME_ENTRY(items, "inventory_add", call, CLIENT)

/* Mod items: item_define gives an item kind of a mod its own name and model. The detours of the game's
   item_name and ModelLoader::itemModel put them in wherever an item is named or drawn (probe item-text-model-0720). Cube.exe only. */
GAME_PRIMITIVE(mod_items, "Items")
GAME_BUILDS(mod_items, CLIENT)
GAME_ENTRY(mod_items, "item_name", detour, CLIENT)
GAME_ENTRY(mod_items, "ModelLoader::itemModel", detour, CLIENT)
GAME_ENTRY(mod_items, "ModelLoader::get", call, CLIENT)
GAME_ENTRY(mod_items, "wstring_assign_cstr", call, CLIENT)
GAME_ENTRY(mod_items, "std::wstring", type, BOTH)
GAME_ENTRY(mod_items, "cube::ItemData.type", field, BOTH)
GAME_ENTRY(mod_items, "cube::ItemData.sub_type", field, BOTH)
GAME_ENTRY(mod_items, "cube::ItemData.material", field, BOTH)

/* Pet combat: creature_combat_target works out the combat AI's target from the threat and hit_counts maps
   (a pet takes what its owner hit most), and creature.pet_built is raised from a mid hook at initCompanionEndSite. Both builds since
   the twins were mapped (probe server-pet-twins-0720); probe pet-built verified hit_counts and parent_owner. */
GAME_PRIMITIVE(pet_combat, "Pet combat")
GAME_ENTRY(pet_combat, "cube::World::initCompanionEndSite", site, BOTH)
GAME_ENTRY(pet_combat, "cube::Creature.threat", field, BOTH)
GAME_ENTRY(pet_combat, "cube::Creature.hit_counts", field, BOTH)
GAME_ENTRY(pet_combat, "cube::CreatureData.hostile_type", field, BOTH)
GAME_ENTRY(pet_combat, "cube::CreatureData.parent_owner", field, BOTH)

/* Riding. pet_ride_rule: a detour of is_pet_race, which the prompt, the riding step and the tooltip's Ridable line
   call (probe pet-ride-0720: a Dragon, race 101, is refused without it; a mid hook at the call sites is refused by the hook framework).
   creature_stamina_get and _set: the player's stamina field, read and written. Both are Cube.exe only (the local player's ride and HUD). */
GAME_PRIMITIVE(pet_ride, "Riding")
GAME_BUILDS(pet_ride, CLIENT)
GAME_ENTRY(pet_ride, "is_pet_race", detour, CLIENT)
GAME_ENTRY(pet_ride, "cube::CreatureData.hostile_type", field, BOTH)
GAME_ENTRY(pet_ride, "cube::CreatureData.parent_owner", field, BOTH)
GAME_ENTRY(pet_ride, "cube::CreatureData.entity_type", field, BOTH)
GAME_ENTRY(pet_ride, "cube::World.local_player", field, BOTH)
GAME_PRIMITIVE(creature_stamina, "Riding")
GAME_BUILDS(creature_stamina, CLIENT)
GAME_ENTRY(creature_stamina, "cube::Creature.stamina", field, BOTH)

/* The flags of a rider: KY_CREATURE_FLYING, KY_CREATURE_DISARMED and KY_CREATURE_UNSEEN, each its own
   primitive so that one candidate entry blocks only its own flag. creature_set_flags takes the primitive of the bit it sets. */
GAME_PRIMITIVE(creature_flying, "Riding")
GAME_ENTRY(creature_flying, "cube::World::gravityStartSite", site, BOTH)
GAME_ENTRY(creature_flying, "cube::World::gravityEndSite", site, BOTH)
GAME_ENTRY(creature_flying, "cube::Creature.fall_start_height", field, BOTH)
GAME_ENTRY(creature_flying, "cube::CreatureData.velocity", field, BOTH)
GAME_PRIMITIVE(creature_disarmed, "Riding")
GAME_BUILDS(creature_disarmed, CLIENT)
GAME_ENTRY(creature_disarmed, "cube::GameController::attackInputSite", site, CLIENT)
GAME_ENTRY(creature_disarmed, "cube::GameController::attackBlockEndSite", site, CLIENT)
GAME_ENTRY(creature_disarmed, "cube::GameController.build_mode", field, CLIENT)
GAME_PRIMITIVE(creature_unseen, "Riding")
GAME_ENTRY(creature_unseen, "cube::CombatBehavior::targetScanSite", site, BOTH)
GAME_ENTRY(creature_unseen, "cube::World::worldStepSite", site, BOTH)
GAME_ENTRY(creature_unseen, "creature_map_erase", call, BOTH)
GAME_ENTRY(creature_unseen, "cube::Creature.threat", field, BOTH)
GAME_PRIMITIVE(creature_no_despawn, "Creature flags")
GAME_ENTRY(creature_no_despawn, "cube::Creature.despawn_distance", field, BOTH)

/* The pet slot read: creature_pet_item_get copies equipment slot 12 of any creature, as the side's copy of it
   holds it. Fields only, so both builds. */
GAME_PRIMITIVE(pet_item, "Pet item")
GAME_ENTRY(pet_item, "cube::CreatureData.equipment", field, BOTH)
GAME_ENTRY(pet_item, "cube::ItemData.type", field, BOTH)
GAME_ENTRY(pet_item, "cube::ItemData.sub_type", field, BOTH)
GAME_ENTRY(pet_item, "cube::ItemData.modifier", field, BOTH)
GAME_ENTRY(pet_item, "cube::ItemData.rarity", field, BOTH)
GAME_ENTRY(pet_item, "cube::ItemData.material", field, BOTH)
GAME_ENTRY(pet_item, "cube::ItemData.level", field, BOTH)

/* A ground drop: world_drop_item calls cube::World::dropItem from inside the World step, with the step's
   own changed-zone set (kept by the worldStepSite mid-hook), for a zone that cube::World::getZone says is loaded. Both builds since
   the twins were mapped (probe server-pet-twins-0720). */
GAME_PRIMITIVE(world_drop, "World drop")
GAME_ENTRY(world_drop, "cube::World::worldStepSite", site, BOTH)
GAME_ENTRY(world_drop, "cube::World::dropItem", call, BOTH)
GAME_ENTRY(world_drop, "cube::World::getZone", call, BOTH)
GAME_ENTRY(world_drop, "cube::ItemData.type", field, BOTH)
GAME_ENTRY(world_drop, "cube::ItemData.sub_type", field, BOTH)
GAME_ENTRY(world_drop, "cube::ItemData.modifier", field, BOTH)
GAME_ENTRY(world_drop, "cube::ItemData.rarity", field, BOTH)
GAME_ENTRY(world_drop, "cube::ItemData.material", field, BOTH)
GAME_ENTRY(world_drop, "cube::ItemData.level", field, BOTH)

/* The pet slot write: creature_pet_item_equip does what the game's own click on the pet slot does: the
   old item goes whole into the bags with the game's insert, then the new item is written into equipment slot 12. The game's World step
   sees the slot change and rebuilds the companion. Cube.exe only (the insert). */
GAME_PRIMITIVE(pet_equip, "Pet item")
GAME_BUILDS(pet_equip, CLIENT)
GAME_ENTRY(pet_equip, "cube::CreatureData.equipment", field, BOTH)
GAME_ENTRY(pet_equip, "cube::Creature.inventory", field, BOTH)
GAME_ENTRY(pet_equip, "cube::ItemData.type", field, BOTH)
GAME_ENTRY(pet_equip, "cube::ItemData.sub_type", field, BOTH)
GAME_ENTRY(pet_equip, "cube::ItemData.modifier", field, BOTH)
GAME_ENTRY(pet_equip, "cube::ItemData.rarity", field, BOTH)
GAME_ENTRY(pet_equip, "cube::ItemData.material", field, BOTH)
GAME_ENTRY(pet_equip, "cube::ItemData.level", field, BOTH)
GAME_ENTRY(pet_equip, "inventory_add", call, CLIENT)

/* Item use: item_on_use. The detour of cube::GameController::useItem calls a mod's callback for a defined
   item instead of the eat or drink action, after the game's stun test (probe use-item-0720). Cube.exe only. */
GAME_PRIMITIVE(item_use, "Items")
GAME_BUILDS(item_use, CLIENT)
GAME_ENTRY(item_use, "cube::GameController::useItem", detour, CLIENT)
GAME_ENTRY(item_use, "cube::GameController.player", field, CLIENT)
GAME_ENTRY(item_use, "cube::CreatureData.stun_time", field, BOTH)
GAME_ENTRY(item_use, "cube::ItemData.type", field, BOTH)
GAME_ENTRY(item_use, "cube::ItemData.sub_type", field, BOTH)
GAME_ENTRY(item_use, "cube::ItemData.material", field, BOTH)
GAME_ENTRY(item_use, "cube::ItemData.level", field, BOTH)

/* The fourth ability slot (primitives.md, Abilities). The slot runs only when the first five
   primitives (ability_state, ability_step, ability_bar, ability_stats, ability_icons) are all available: game.cpp's
   ability_slot_available. ability_stun, ability_ranks and ability_skilltree are outside that set and fall back (a stun ends an ability with
   `interrupted`; every rank reads 1; the skill tree does not show the fourth ability). ability_ranks is verified. The step site and the three stat detours are mapped on both builds (on Server.exe they run a remote
   player's mod ability); the bar, icons, ranks file, input calls and skill tree are Cube.exe only, and Server.exe's slot is state + step + stats. */
GAME_PRIMITIVE(ability_state, "Abilities")
GAME_ENTRY(ability_state, "cube::CreatureData.current_mode", field, BOTH)
GAME_ENTRY(ability_state, "cube::CreatureData.mode_start_time", field, BOTH)
GAME_ENTRY(ability_state, "cube::CreatureData.mp", field, BOTH)
GAME_ENTRY(ability_state, "cube::CreatureData.hp", field, BOTH)
GAME_ENTRY(ability_state, "cube::Creature.ability_cooldowns", field, BOTH)
GAME_ENTRY(ability_state, "std::map", type, BOTH)
GAME_ENTRY(ability_state, "std::tree_node", type, BOTH)
GAME_PRIMITIVE(ability_stun, "Abilities")
GAME_ENTRY(ability_stun, "cube::CreatureData.stun_time", field, BOTH)
GAME_PRIMITIVE(ability_step, "Abilities")
GAME_ENTRY(ability_step, "cube::World::abilityDispatchSite", site, BOTH)
GAME_ENTRY(ability_step, "cube::World.joined", field, BOTH)
GAME_ENTRY(ability_step, "cube::World.local_player", field, BOTH)
GAME_ENTRY(ability_step, "cube::CreatureData.hostile_type", field, BOTH)
GAME_PRIMITIVE(ability_bar, "Abilities")
GAME_BUILDS(ability_bar, CLIENT)
GAME_ENTRY(ability_bar, "cube::GameController::abilityBarBuiltSite", site, CLIENT)
GAME_ENTRY(ability_bar, "cube::GameController.ability_bar", field, CLIENT)
GAME_ENTRY(ability_bar, "IntVector::push_back", call, CLIENT)
GAME_ENTRY(ability_bar, "cube::CreatureData.class_type", field, BOTH)
GAME_ENTRY(ability_bar, "cube::CreatureData.specialization", field, BOTH)
GAME_ENTRY(ability_bar, "cube::ClassType", type, BOTH)
GAME_ENTRY(ability_bar, "cube::Specialization", type, BOTH)
GAME_PRIMITIVE(ability_stats, "Abilities")
GAME_ENTRY(ability_stats, "ability_cooldown", detour, BOTH)
GAME_ENTRY(ability_stats, "ability_cost", detour, BOTH)
GAME_ENTRY(ability_stats, "cube::Creature::modeDuration", detour, BOTH)
GAME_PRIMITIVE(ability_icons, "Abilities")
GAME_BUILDS(ability_icons, CLIENT)
GAME_ENTRY(ability_icons, "cube::GameController.ability_icons", field, CLIENT)
GAME_PRIMITIVE(ability_ranks, "Abilities")
GAME_BUILDS(ability_ranks, CLIENT)
GAME_ENTRY(ability_ranks, "save_character", detour, CLIENT)
GAME_ENTRY(ability_ranks, "load_character", detour, CLIENT)
GAME_ENTRY(ability_ranks, "cube::CreatureData.name", field, BOTH)
/* ability_start: the game's two questions a press of key 4 asks before it writes the id. Cube.exe only, and outside
   the slot's set: a build without them has no ability_start, and slot 4 still works. */
GAME_PRIMITIVE(ability_use, "Abilities")
GAME_BUILDS(ability_use, CLIENT)
GAME_ENTRY(ability_use, "cube::Creature::modeInterruptible", call, CLIENT)
GAME_ENTRY(ability_use, "cube::Creature::canUseAbility", call, CLIENT)
/* ability_skilltree: the skill panel's button 9 (ABILITY4). Cube.exe only, outside the slot's set: without it
   the panel does not show the fourth ability and the ranks come from the ranks file. */
/* ability_iconfile: the game's icon loader, called once for a mod ability's own icon (a data3.db key). Cube.exe only,
   outside the slot's set: without it a mod ability shows its vanilla `icon`. */
GAME_PRIMITIVE(ability_iconfile, "Abilities")
GAME_BUILDS(ability_iconfile, CLIENT)
GAME_ENTRY(ability_iconfile, "cube::GameController::loadIcon", call, CLIENT)
GAME_PRIMITIVE(ability_skilltree, "Abilities")
GAME_BUILDS(ability_skilltree, CLIENT)
GAME_ENTRY(ability_skilltree, "cube::GameController::skillButton9HideSite", site, CLIENT)
GAME_ENTRY(ability_skilltree, "cube::GameController.skill_icons", field, CLIENT)
GAME_ENTRY(ability_skilltree, "cube::GameController.skill_buttons", field, CLIENT)
GAME_ENTRY(ability_skilltree, "cube::GameController.skills_open", field, CLIENT)
GAME_ENTRY(ability_skilltree, "cube::CreatureData.skills", field, BOTH)

/* animation_pose: the pose provider's entries: the detour of 4.2, the join site of 5.1 and the game controller global (the local player, for the preview). Cube.exe only: Server.exe draws nothing. The
   binding calls (ability_animation_bind) return KY_E_UNAVAILABLE on the client side while either is not verified; a server side only
   records the binding. */
GAME_PRIMITIVE(animation_pose, "Drawing")
GAME_BUILDS(animation_pose, CLIENT)
GAME_ENTRY(animation_pose, "draw_creature", detour, CLIENT)
GAME_ENTRY(animation_pose, "draw_creature_join_site", site, CLIENT)
GAME_ENTRY(animation_pose, "cube::game_controller", global, CLIENT)

/* ui_write: changing the UI's scene tree: copies, parents, texts, places and looks (docs/game-api.md, ui_node_clone). Cube.exe only. */
GAME_PRIMITIVE(ui_write, "Interface changes")
GAME_BUILDS(ui_write, CLIENT)
GAME_ENTRY(ui_write, "plasma::Node.shape", field, CLIENT)
GAME_ENTRY(ui_write, "plasma::Node.transformation", field, CLIENT)
GAME_ENTRY(ui_write, "plasma::Node.widget", field, CLIENT)
GAME_ENTRY(ui_write, "plasma::Display.key", field, CLIENT)
GAME_ENTRY(ui_write, "plasma::Display.visible_values", field, CLIENT)
GAME_ENTRY(ui_write, "plasma::Transformation", type, CLIENT)
GAME_ENTRY(ui_write, "plasma::Transformation.translation_key", field, CLIENT)
GAME_ENTRY(ui_write, "plasma::Transformation.translation_values", field, CLIENT)
GAME_ENTRY(ui_write, "plasma::Transformation.deformation_key", field, CLIENT)
GAME_ENTRY(ui_write, "plasma::Transformation.deformation_values", field, CLIENT)
GAME_ENTRY(ui_write, "plasma::Transformation.pivot_key", field, CLIENT)
GAME_ENTRY(ui_write, "plasma::Transformation.pivot_values", field, CLIENT)
GAME_ENTRY(ui_write, "plasma::Shape", type, CLIENT)
GAME_ENTRY(ui_write, "plasma::Shape.type", field, CLIENT)
GAME_ENTRY(ui_write, "plasma::TextShape", type, CLIENT)
GAME_ENTRY(ui_write, "plasma::TextShape.pixel_size", field, CLIENT)
GAME_ENTRY(ui_write, "plasma::TextShape.stroke", field, CLIENT)
GAME_ENTRY(ui_write, "plasma::TextShape.flags", field, CLIENT)
GAME_ENTRY(ui_write, "plasma::SmoothMeshShape", type, CLIENT)
GAME_ENTRY(ui_write, "plasma::SmoothMeshShape.bounds_min", field, CLIENT)
GAME_ENTRY(ui_write, "plasma::SmoothMeshShape.bounds_max", field, CLIENT)
GAME_ENTRY(ui_write, "plasma::SmoothMeshShape::vftable", global, CLIENT)
GAME_ENTRY(ui_write, "plasma::Widget", type, CLIENT)
GAME_ENTRY(ui_write, "plasma::Widget.node", field, CLIENT)
GAME_ENTRY(ui_write, "plasma::Node::clone", call, CLIENT)
GAME_ENTRY(ui_write, "plasma::Node::setParent", call, CLIENT)
GAME_ENTRY(ui_write, "plasma::Node::setText", call, CLIENT)
GAME_ENTRY(ui_write, "plasma::Node::setChildText", call, CLIENT)
GAME_ENTRY(ui_write, "plasma::Widget::setPosition", call, CLIENT)
GAME_ENTRY(ui_write, "plasma::Widget::setSize", call, CLIENT)
GAME_ENTRY(ui_write, "plasma::Widget::getPosition", call, CLIENT)
GAME_ENTRY(ui_write, "plasma::Widget::getSize", call, CLIENT)
GAME_ENTRY(ui_write, "plasma::Widget::getCursor", call, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.life_bar", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.minimap", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.land_name", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.riding_bar", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.landscape", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.info", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.quest_tag", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.small_quest_tag", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.text_fx", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.wait", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.crosshair", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.start_scene", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.logo", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.picroma", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.start_menu_node", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.templates", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.character_select", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.world_select", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.world_create", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.options_panel", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.blackwidget_template", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.creation_back_button", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.character_name", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.server_name", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.world_seed", field, CLIENT)
GAME_ENTRY(ui_write, "cube::GameController.world_name", field, CLIENT)

/* ui_widgets: clicks, a mod's own widgets and the game's font (docs/game-api.md, ui_node_on_click). Cube.exe only. */
GAME_PRIMITIVE(ui_widgets, "Interface widgets")
GAME_BUILDS(ui_widgets, CLIENT)
GAME_ENTRY(ui_widgets, "operator_new", call, CLIENT)
GAME_ENTRY(ui_widgets, "plasma::create_node", call, CLIENT)
GAME_ENTRY(ui_widgets, "plasma::Widget", type, CLIENT)
GAME_ENTRY(ui_widgets, "plasma::Widget.node", field, CLIENT)
GAME_ENTRY(ui_widgets, "plasma::Widget.connections", field, CLIENT)
GAME_ENTRY(ui_widgets, "plasma::Widget::Widget", call, CLIENT)
GAME_ENTRY(ui_widgets, "plasma::Widget::Connection", type, CLIENT)
GAME_ENTRY(ui_widgets, "plasma::Widget::Connection.enabled_only", field, CLIENT)
GAME_ENTRY(ui_widgets, "IntMap::operator[]", call, CLIENT)
GAME_ENTRY(ui_widgets, "std::map", type, CLIENT)
GAME_ENTRY(ui_widgets, "plasma::Node.widget", field, CLIENT)
GAME_ENTRY(ui_widgets, "plasma::Node::setParent", call, CLIENT)
GAME_ENTRY(ui_widgets, "plasma::D3D9Engine.fonts", field, CLIENT)
GAME_ENTRY(ui_widgets, "plasma::D3D9Engine.world_view", field, CLIENT)
GAME_ENTRY(ui_widgets, "plasma::FontEngine::renderText", call, CLIENT)
GAME_ENTRY(ui_widgets, "plasma::FontEngine::getFont", call, CLIENT)
GAME_ENTRY(ui_widgets, "plasma::ScalableFont", type, CLIENT)
GAME_ENTRY(ui_widgets, "plasma::ScalableFont.base_size", field, CLIENT)
GAME_ENTRY(ui_widgets, "plasma::ScalableFont::measureText", call, CLIENT)

/* ui_title: added rows of the title menu (docs/game-api.md, title_item_add). Cube.exe only. */
GAME_PRIMITIVE(ui_title, "Title menu")
GAME_BUILDS(ui_title, CLIENT)
GAME_ENTRY(ui_title, "cube::StartMenuWidget", type, CLIENT)
GAME_ENTRY(ui_title, "cube::StartMenuWidget.hover", field, CLIENT)
GAME_ENTRY(ui_title, "cube::StartMenuWidget::drawEndSite", site, CLIENT)
GAME_ENTRY(ui_title, "plasma::ScalableFont::drawText", call, CLIENT)
GAME_ENTRY(ui_title, "plasma::Widget::getSize", call, CLIENT)
GAME_ENTRY(ui_title, "plasma::Widget::getCursor", call, CLIENT)
GAME_ENTRY(ui_title, "plasma::D3D9Engine.width", field, CLIENT)
GAME_ENTRY(ui_title, "plasma::D3D9Engine.height", field, CLIENT)
GAME_ENTRY(ui_title, "cube::title_label_start_game", global, CLIENT)
GAME_ENTRY(ui_title, "cube::title_label_options", global, CLIENT)
GAME_ENTRY(ui_title, "cube::title_label_exit", global, CLIENT)
GAME_ENTRY(ui_title, "cube::GameController.quit_requested", field, CLIENT)

/* ui: the UI's scene tree and the render device, read only (docs/game-api.md, ui_node_find). Cube.exe only: Server.exe has no plasma
   engine. The functions take no GameCall (the title screen has no stepping World); they check the main thread themselves. */
GAME_PRIMITIVE(ui, "Interface")
GAME_BUILDS(ui, CLIENT)
GAME_ENTRY(ui, "cube::game_controller", global, CLIENT)
GAME_ENTRY(ui, "cube::GameController.engine", field, CLIENT)
GAME_ENTRY(ui, "plasma::D3D9Engine", type, CLIENT)
GAME_ENTRY(ui, "plasma::D3D9Engine.root", field, CLIENT)
GAME_ENTRY(ui, "plasma::D3D9Engine.width", field, CLIENT)
GAME_ENTRY(ui, "plasma::D3D9Engine.height", field, CLIENT)
GAME_ENTRY(ui, "plasma::D3D9Engine.device", field, CLIENT)
GAME_ENTRY(ui, "plasma::Node", type, CLIENT)
GAME_ENTRY(ui, "plasma::Node.name", field, CLIENT)
GAME_ENTRY(ui, "plasma::Node.parent", field, CLIENT)
GAME_ENTRY(ui, "plasma::Node.children", field, CLIENT)
GAME_ENTRY(ui, "plasma::Node.display", field, CLIENT)
GAME_ENTRY(ui, "plasma::Display", type, CLIENT)
GAME_ENTRY(ui, "plasma::Display.colour_index", field, CLIENT)
GAME_ENTRY(ui, "plasma::Display.colour_table", field, CLIENT)
GAME_ENTRY(ui, "std::wstring", type, BOTH)
GAME_ENTRY(ui, "std::list", type, BOTH)
GAME_ENTRY(ui, "std::list_node", type, BOTH)

/* particles (primitives.md, Particles): one of the game's own particle effects, pushed on the World step's
   output with the game's list push after the step ran (the controller plays the output once per frame). Cube.exe only: the push is mapped
   for it. The output's `particles` field is the list the game's own sites pass to the push. */
GAME_PRIMITIVE(particles, "Particles")
GAME_BUILDS(particles, CLIENT)
GAME_ENTRY(particles, "cube::World::update", detour, CLIENT)
GAME_ENTRY(particles, "step_output_push_particle", call, CLIENT)
GAME_ENTRY(particles, "cube::ParticleData", type, BOTH)
GAME_ENTRY(particles, "cube::StepOutput", type, BOTH)
GAME_ENTRY(particles, "cube::StepOutput.particles", field, BOTH)

/* particle steering (primitives.md, Particle steering): particle_spawn's 1.6 members, written into the controller's live particles after
   each World step. */
GAME_PRIMITIVE(particle_steer, "Particle steering")
GAME_BUILDS(particle_steer, CLIENT)
GAME_ENTRY(particle_steer, "cube::World::update", detour, CLIENT)
GAME_ENTRY(particle_steer, "cube::game_controller", global, CLIENT)
GAME_ENTRY(particle_steer, "cube::GameController.particles", field, CLIENT)
GAME_ENTRY(particle_steer, "cube::Particle", type, BOTH)
GAME_ENTRY(particle_steer, "std::list", type, BOTH)

/* ambient.cpp: sound, options, camera and time of day. */
GAME_PRIMITIVE(sound, "Sound")
GAME_BUILDS(sound, CLIENT)
GAME_ENTRY(sound, "cube::game_controller", global, CLIENT)
GAME_ENTRY(sound, "cube::GameController.audio", field, CLIENT)
GAME_ENTRY(sound, "cube::GameController.sound_volume", field, CLIENT)
GAME_ENTRY(sound, "cube::GameController.camera_position", field, CLIENT)
GAME_ENTRY(sound, "play_sound", call, CLIENT)
GAME_ENTRY(sound, "cube::XAudio2Engine::loadSound", call, CLIENT)
GAME_ENTRY(sound, "cube::XAudio2Engine::play", call, CLIENT)
GAME_ENTRY(sound, "std::string", type, BOTH)
GAME_ENTRY(sound, "cube::LongVector3", type, BOTH)

GAME_PRIMITIVE(game_options, "Game options")
GAME_BUILDS(game_options, CLIENT)
GAME_ENTRY(game_options, "cube::game_controller", global, CLIENT)
GAME_ENTRY(game_options, "cube::GameController.sound_volume", field, CLIENT)
GAME_ENTRY(game_options, "cube::GameController.music_volume", field, CLIENT)

GAME_PRIMITIVE(camera, "Camera")
GAME_BUILDS(camera, CLIENT)
GAME_ENTRY(camera, "cube::game_controller", global, CLIENT)
GAME_ENTRY(camera, "cube::GameController.camera_position", field, CLIENT)
GAME_ENTRY(camera, "cube::GameController.camera_focus", field, CLIENT)
GAME_ENTRY(camera, "cube::GameController.camera_rotation", field, CLIENT)
GAME_ENTRY(camera, "cube::LongVector3", type, BOTH)

/* drawing (primitives.md, Lighting, Particle events, Creature visuals): render.lighting from detours of World::lighting and render;
   particle.push from a detour of the particle push; the creature visuals at render's draw sites. */
GAME_PRIMITIVE(lighting, "Lighting")
GAME_BUILDS(lighting, CLIENT)
GAME_ENTRY(lighting, "cube::World::lighting", detour, CLIENT)
GAME_ENTRY(lighting, "cube::GameController::render", detour, CLIENT)
GAME_ENTRY(lighting, "cube::World.time", field, BOTH)
GAME_ENTRY(lighting, "cube::LongVector3", type, BOTH)

GAME_PRIMITIVE(particle_events, "Particle events")
GAME_BUILDS(particle_events, CLIENT)
GAME_ENTRY(particle_events, "step_output_push_particle", detour, CLIENT)
GAME_ENTRY(particle_events, "cube::ParticleData", type, BOTH)

/* draw_events.cpp: render.lighting's daylight, written into render's locals after the lighting call; render.cloud from the site
   before a cloud's draw, whose call is pointed at the loader. Each by itself (primitives.md, Daylight, Cloud events). */
GAME_PRIMITIVE(daylight, "Daylight")
GAME_BUILDS(daylight, CLIENT)
GAME_ENTRY(daylight, "cube::GameController::renderDaylightSite", site, CLIENT)
GAME_ENTRY(daylight, "cube::World.time", field, BOTH)

GAME_PRIMITIVE(haze, "Haze")
GAME_BUILDS(haze, CLIENT)
GAME_ENTRY(haze, "cube::CubeShader::apply", call, CLIENT)
GAME_ENTRY(haze, "cube::GameController.shader", field, CLIENT)

GAME_PRIMITIVE(sun_and_stars, "Sun and stars")
GAME_BUILDS(sun_and_stars, CLIENT)
GAME_ENTRY(sun_and_stars, "cube::GameController::renderNightSkySite", site, CLIENT)
GAME_ENTRY(sun_and_stars, "cube::GameController::renderSunEndSite", site, CLIENT)
GAME_ENTRY(sun_and_stars, "cube::GameController.shader", field, CLIENT)

GAME_PRIMITIVE(cloud_events, "Cloud events")
GAME_BUILDS(cloud_events, CLIENT)
GAME_ENTRY(cloud_events, "cube::GameController::renderCloudSite", site, CLIENT)
GAME_ENTRY(cloud_events, "Model::draw", call, CLIENT)
GAME_ENTRY(cloud_events, "cube::GameController.mesh_radius", field, CLIENT)

GAME_PRIMITIVE(creature_tint, "Creature tint")
GAME_BUILDS(creature_tint, CLIENT)
GAME_ENTRY(creature_tint, "creature_draw_site", site, CLIENT)
GAME_ENTRY(creature_tint, "cube::Creature.id", field, BOTH)

GAME_PRIMITIVE(creature_marker, "Creature marker")
GAME_BUILDS(creature_marker, CLIENT)
GAME_ENTRY(creature_marker, "stun_mark_gate_site", site, CLIENT)
GAME_ENTRY(creature_marker, "stun_mark_model_site", site, CLIENT)
GAME_ENTRY(creature_marker, "ModelLoader::get", call, CLIENT)
GAME_ENTRY(creature_marker, "cube::Creature.data", field, BOTH)
GAME_ENTRY(creature_marker, "cube::CreatureData.stun_time", field, BOTH)

GAME_PRIMITIVE(creature_pose_freeze, "Creature pose freeze")
GAME_BUILDS(creature_pose_freeze, CLIENT)
GAME_ENTRY(creature_pose_freeze, "draw_creature_join_site", site, CLIENT)
GAME_ENTRY(creature_pose_freeze, "cube::Creature.id", field, BOTH)

GAME_PRIMITIVE(creature_copy, "Creature copy")
GAME_BUILDS(creature_copy, CLIENT)
GAME_ENTRY(creature_copy, "creature_draw_site", site, CLIENT)
GAME_ENTRY(creature_copy, "draw_creature", call, CLIENT)
GAME_ENTRY(creature_copy, "cube::CubeShader::setOpacity", call, CLIENT)
GAME_ENTRY(creature_copy, "cube::Creature.data", field, BOTH)
GAME_ENTRY(creature_copy, "cube::Creature.stealth", field, BOTH)
GAME_ENTRY(creature_copy, "cube::CreatureData.current_mode", field, BOTH)
GAME_ENTRY(creature_copy, "cube::CreatureData.body_yaw", field, BOTH)

GAME_PRIMITIVE(creature_parts, "Creature parts")
GAME_BUILDS(creature_parts, CLIENT)
GAME_ENTRY(creature_parts, "cube::game_controller", global, CLIENT)
GAME_ENTRY(creature_parts, "draw_creature", call, CLIENT)
GAME_ENTRY(creature_parts, "cube::Creature.data", field, BOTH)
GAME_ENTRY(creature_parts, "cube::CreatureData.appearance", field, BOTH)

GAME_PRIMITIVE(world_time, "World time")
GAME_ENTRY(world_time, "cube::World.time", field, BOTH)
GAME_ENTRY(world_time, "cube::World.joined", field, BOTH)

/* lights (primitives.md, Lights): point lights of mods, pushed into the frame's light vector at
   light_sort_site with the game's own push_back, before the render sorts the vector and hands it to the terrain and the models.
   Cube.exe only: Server.exe draws nothing. */
GAME_PRIMITIVE(lights, "Lights")
GAME_BUILDS(lights, CLIENT)
GAME_ENTRY(lights, "light_sort_site", site, CLIENT)
GAME_ENTRY(lights, "light_vector_push", call, CLIENT)
GAME_ENTRY(lights, "cube::Light", type, BOTH)

/* render draw (primitives.md, Render draw): a per-frame callback for mods at plantPassEndSite, the end of the
   plant pass, with the game's own shader calls and Model::draw. Cube.exe only. cube::CubeShader::setOpacity is a candidate in the
   mapping it is verified, so the primitive stays off until then. */
GAME_PRIMITIVE(render_draw, "Render draw")
GAME_BUILDS(render_draw, CLIENT)
GAME_ENTRY(render_draw, "cube::GameController::plantPassEndSite", site, CLIENT)
GAME_ENTRY(render_draw, "ModelLoader::get", call, CLIENT)
GAME_ENTRY(render_draw, "Model::draw", call, CLIENT)
GAME_ENTRY(render_draw, "cube::CubeShader::setOpacity", call, CLIENT)
GAME_ENTRY(render_draw, "cube::CubeShader::setColour", call, CLIENT)
GAME_ENTRY(render_draw, "cube::CubeShader::setMatrices", call, CLIENT)

/* model props (primitives.md, Model props): the mods' model props, drawn by the loader from its own place at plantPassEndSite with
   the same shader calls as render_draw, and lit by the terrain's blocks when the `terrain` primitive is there too. Cube.exe only. */
GAME_PRIMITIVE(model_props, "Model props")
GAME_BUILDS(model_props, CLIENT)
GAME_ENTRY(model_props, "cube::GameController::plantPassEndSite", site, CLIENT)
GAME_ENTRY(model_props, "ModelLoader::get", call, CLIENT)
GAME_ENTRY(model_props, "Model::draw", call, CLIENT)
GAME_ENTRY(model_props, "cube::CubeShader::setOpacity", call, CLIENT)
GAME_ENTRY(model_props, "cube::CubeShader::setColour", call, CLIENT)
GAME_ENTRY(model_props, "cube::CubeShader::setMatrices", call, CLIENT)

/* creature flags (primitives.md, Creature flags): KY_CREATURE_UNSTOPPABLE and KY_CREATURE_INVULNERABLE,
   obeyed by mid hooks on applyHit's effect sites and on the two damage sites. The sites are mapped on both builds (3.2; Server.exe's
   twins in 6.1, probe server-hit-sites-0720). creature_set_flags needs `entity_state` and `handles` too (GameCall checks the handle). */
GAME_PRIMITIVE(creature_flags, "Creature flags")
GAME_ENTRY(creature_flags, "cube::World::hitPushSite", site, BOTH)
GAME_ENTRY(creature_flags, "cube::World::hitVelocityResetSite", site, BOTH)
GAME_ENTRY(creature_flags, "cube::World::hitVelocityResetEndSite", site, BOTH)
GAME_ENTRY(creature_flags, "cube::World::hitSlowSite", site, BOTH)
GAME_ENTRY(creature_flags, "cube::World::hitStunSite", site, BOTH)
GAME_ENTRY(creature_flags, "cube::World::hitListSite", site, BOTH)
GAME_ENTRY(creature_flags, "cube::World::hitDamageSite", site, BOTH)

/* terrain (primitives.md, Terrain): world_block walks the World's region slots, the
   region's zone slots and the zone's block columns with these offsets, the same on both builds. */
GAME_PRIMITIVE(terrain, "Terrain")
GAME_ENTRY(terrain, "cube::World.regions", field, BOTH)
GAME_ENTRY(terrain, "cube::Region", type, BOTH)
GAME_ENTRY(terrain, "cube::Region.zones", field, BOTH)
GAME_ENTRY(terrain, "cube::Zone.fields", field, BOTH)
GAME_ENTRY(terrain, "cube::Field", type, BOTH)
GAME_ENTRY(terrain, "cube::Field.base_z", field, BOTH)
GAME_ENTRY(terrain, "cube::Field.blocks", field, BOTH)
GAME_ENTRY(terrain, "cube::Field.size", field, BOTH)
GAME_ENTRY(terrain, "cube::Block", type, BOTH)
GAME_ENTRY(terrain, "cube::Block.type", field, BOTH)

/* world step (primitives.md, World step): sim.world_step from a mid hook at
   worldStepSite, whose frame holds the step's output and changed-zone set, and creature_hit through hitCreature, with the stun and
   the direction written into its cube::Hit at hitListSite. */
GAME_PRIMITIVE(world_step, "World step")
GAME_ENTRY(world_step, "cube::World::worldStepSite", site, BOTH)
GAME_ENTRY(world_step, "cube::World::hitCreature", call, BOTH)
GAME_ENTRY(world_step, "cube::World::hitListSite", site, BOTH)
GAME_ENTRY(world_step, "cube::Hit", type, BOTH)
GAME_ENTRY(world_step, "cube::Hit.stun_duration", field, BOTH)
GAME_ENTRY(world_step, "cube::Hit.hit_dir", field, BOTH)

/* combat events (primitives.md, Hit defense, Hit events, Received hits): combat.hit_defense from a mid hook at hitCreature's one
   subtraction of the target's armor, also what creature_hit's KY_HIT_IGNORE_DEFENSE zeroes; combat.hit from the hit list site;
   combat.hit_applied from an applyHit detour and, for a joined client's own player, from the loop over the server's hits in
   cube::GameController::update. No API function: each event is on when its primitive is available. */
GAME_PRIMITIVE(hit_defense, "Hit defense")
GAME_ENTRY(hit_defense, "cube::World::hitDefenseSite", site, BOTH)
GAME_ENTRY(hit_defense, "cube::Creature.id", field, BOTH)

GAME_PRIMITIVE(hit_events, "Hit events")
GAME_ENTRY(hit_events, "cube::World::hitListSite", site, BOTH)
GAME_ENTRY(hit_events, "cube::World::applyHit", detour, BOTH)
GAME_ENTRY(hit_events, "cube::Hit", type, BOTH)
GAME_ENTRY(hit_events, "cube::Hit.entity_id", field, BOTH)
GAME_ENTRY(hit_events, "cube::Hit.target_id", field, BOTH)
GAME_ENTRY(hit_events, "cube::Hit.damage", field, BOTH)
GAME_ENTRY(hit_events, "cube::Hit.stun_duration", field, BOTH)

GAME_PRIMITIVE(hit_received, "Received hits")
GAME_BUILDS(hit_received, CLIENT)
GAME_ENTRY(hit_received, "cube::GameController::receivedHitSite", site, CLIENT)
GAME_ENTRY(hit_received, "cube::Hit", type, BOTH)

/* creature root and state (primitives.md, Creature root): KY_CREATURE_ROOTED,
   obeyed at the AI tick (the behaviour timer is held at 0 and the mode at none) and at the move step (the step and the knockback are
   zeroed), on both builds; creature_state_get and creature_state_set read and write the movement and combat fields. */
GAME_PRIMITIVE(creature_root, "Creature root")
GAME_ENTRY(creature_root, "cube::World::aiTickSite", site, BOTH)
GAME_ENTRY(creature_root, "cube::World::moveStepSite", site, BOTH)
GAME_ENTRY(creature_root, "cube::Creature.behavior_time", field, BOTH)
GAME_ENTRY(creature_root, "cube::CreatureData.velocity", field, BOTH)
GAME_ENTRY(creature_root, "cube::CreatureData.accel", field, BOTH)
GAME_ENTRY(creature_root, "cube::CreatureData.extra_vel", field, BOTH)
GAME_ENTRY(creature_root, "cube::CreatureData.current_mode", field, BOTH)
GAME_ENTRY(creature_root, "cube::CreatureData.mode_start_time", field, BOTH)
GAME_PRIMITIVE(creature_state, "Creature state")
GAME_ENTRY(creature_state, "cube::CreatureData.pos", field, BOTH)
GAME_ENTRY(creature_state, "cube::CreatureData.velocity", field, BOTH)
GAME_ENTRY(creature_state, "cube::CreatureData.extra_vel", field, BOTH)
GAME_ENTRY(creature_state, "cube::CreatureData.current_mode", field, BOTH)
GAME_ENTRY(creature_state, "cube::CreatureData.mode_start_time", field, BOTH)
GAME_ENTRY(creature_state, "cube::CreatureData.stun_time", field, BOTH)
GAME_ENTRY(creature_state, "cube::CreatureData.slowed_time", field, BOTH)
GAME_ENTRY(creature_state, "cube::CreatureData.charged_mp", field, BOTH)
GAME_ENTRY(creature_state, "cube::CreatureData.ray_hit", field, BOTH)
GAME_ENTRY(creature_state, "cube::CreatureData.appearance", field, BOTH)
GAME_ENTRY(creature_state, "cube::AppearanceData.scale", field, BOTH)

/* net transport (primitives.md, Network transport): a channel message to the
   other end of a joined game is one Kyubu packet on the game's connection, read at the end of each receive loop's packet switch and
   written by the connection's send thread between two game packets. */
GAME_PRIMITIVE(net_transport, "Network transport")
GAME_ENTRY(net_transport, "Net::clientReceiveNextSite", site, CLIENT)
GAME_ENTRY(net_transport, "Net::clientSendPassSite", site, CLIENT)
GAME_ENTRY(net_transport, "cube::GameController.socket", field, CLIENT)
GAME_ENTRY(net_transport, "Net::connectionReceiveNextSite", site, SERVER)
GAME_ENTRY(net_transport, "connection_send_pass_site", site, SERVER)
GAME_ENTRY(net_transport, "cube::Connection", type, SERVER)
GAME_ENTRY(net_transport, "cube::Connection.socket", field, SERVER)
GAME_ENTRY(net_transport, "cube::Connection.creature_id", field, SERVER)

/* creature bodies (primitives.md, Creature bodies): model pieces on a rig drawn in place of a creature's own
   parts. Cube.exe only (the draw sites and the particle call are mapped for it). The creature_draw_site_b and _c hooks are
   installed when their addresses resolve (candidates, not reached in a probe yet). */
GAME_PRIMITIVE(creature_body, "Creature bodies")
GAME_BUILDS(creature_body, CLIENT)
GAME_ENTRY(creature_body, "creature_draw_site", site, CLIENT)
GAME_ENTRY(creature_body, "draw_creature_end_site", site, CLIENT)
GAME_ENTRY(creature_body, "creature_death_burst_site", site, CLIENT)
GAME_ENTRY(creature_body, "Model::draw", call, CLIENT)
GAME_ENTRY(creature_body, "cube::CubeShader::setColour", call, CLIENT)
GAME_ENTRY(creature_body, "cube::CubeShader::setMatrices", call, CLIENT)
GAME_ENTRY(creature_body, "cube::GameController::createParticles", call, CLIENT)

/* player shots (primitives.md, Player shots): Server.exe copies each projectile
   packet a joined client sends, at the receive thread's site before the game queues it for the relay, for a mod to take at the next
   World step; a mod may push a projectile of its own into the World's list, which the World's projectile step then flies. */
GAME_PRIMITIVE(player_shots, "Player shots")
GAME_BUILDS(player_shots, SERVER)
GAME_ENTRY(player_shots, "Net::receiveProjectileSite", site, SERVER)
GAME_ENTRY(player_shots, "std_list_projectile_push_back", call, SERVER)
GAME_ENTRY(player_shots, "cube::Projectile", type, BOTH)
GAME_ENTRY(player_shots, "cube::World.projectiles", field, BOTH)
GAME_ENTRY(player_shots, "cube::Connection.creature_id", field, SERVER)

/* server hits (primitives.md, Server hits): Server.exe pushes each of hitCreature's hits on
   a player twice (at hitListSite, then in the applyHit call that follows), so a joined player lost twice the damage. A mid hook at
   hitListSite notes the Hit, and the applyHit detour drops the second push when it is that Hit and the target is a player. No API
   function: the fix is on whenever the primitive is available. */
GAME_PRIMITIVE(server_hits, "Server hits")
GAME_BUILDS(server_hits, SERVER)
GAME_ENTRY(server_hits, "cube::World::hitListSite", site, SERVER)
GAME_ENTRY(server_hits, "cube::World::applyHit", detour, SERVER)
GAME_ENTRY(server_hits, "cube::Hit", type, BOTH)
GAME_ENTRY(server_hits, "cube::Hit.target_id", field, BOTH)
GAME_ENTRY(server_hits, "cube::Creature.data", field, BOTH)
GAME_ENTRY(server_hits, "cube::CreatureData.hostile_type", field, BOTH)

/* world generation (atlas world.md, World generation): worldgen.zone from a mid hook at
   zoneGeneratedSite (ESI the World, EDI the Zone), on the zone thread, after the game's generators and before the saved state. The
   payload's coordinates and seed are read from these fields. The block calls read the new zone's columns and write through
   setBlock with the zone given. */
GAME_PRIMITIVE(worldgen, "World generation")
GAME_ENTRY(worldgen, "cube::World::zoneGeneratedSite", site, BOTH)
GAME_ENTRY(worldgen, "cube::Zone.zone_x", field, BOTH)
GAME_ENTRY(worldgen, "cube::Zone.zone_y", field, BOTH)
GAME_ENTRY(worldgen, "cube::World.seed", field, BOTH)
GAME_ENTRY(worldgen, "cube::World::setBlock", call, BOTH)
GAME_ENTRY(worldgen, "cube::Zone.fields", field, BOTH)
GAME_ENTRY(worldgen, "cube::Field", type, BOTH)
GAME_ENTRY(worldgen, "cube::Field.base_z", field, BOTH)
GAME_ENTRY(worldgen, "cube::Field.blocks", field, BOTH)
GAME_ENTRY(worldgen, "cube::Field.size", field, BOTH)
GAME_ENTRY(worldgen, "cube::Block", type, BOTH)
GAME_ENTRY(worldgen, "cube::Block.type", field, BOTH)

/* What a mod adds to the zone besides blocks (5.3; atlas world.md, World generation, the lists): from worldgen.zone like the block
   calls, so they need `worldgen` too. Objects are built by the game's constructor and copied in by its push_back; a light is a
   cube::Plant copied in the same way. */
GAME_PRIMITIVE(worldgen_objects, "World generation")
GAME_ENTRY(worldgen_objects, "cube::Zone.objects", field, BOTH)
GAME_ENTRY(worldgen_objects, "cube::Zone.plants", field, BOTH)
GAME_ENTRY(worldgen_objects, "cube::ZoneObject::ZoneObject", call, BOTH)
GAME_ENTRY(worldgen_objects, "ZoneObjectVector::push_back", call, BOTH)
GAME_ENTRY(worldgen_objects, "cube::ZoneObject", type, BOTH)
GAME_ENTRY(worldgen_objects, "cube::ZoneObject.type", field, BOTH)
GAME_ENTRY(worldgen_objects, "cube::ZoneObject.pos", field, BOTH)
GAME_ENTRY(worldgen_objects, "cube::ZoneObject.rotation", field, BOTH)
GAME_ENTRY(worldgen_objects, "cube::ZoneObject.size", field, BOTH)
GAME_ENTRY(worldgen_objects, "cube::ZoneObject.state", field, BOTH)
GAME_ENTRY(worldgen_objects, "PlantList::push_back", call, BOTH)
/* worldgen_plants_remove frees the nodes it unlinks */
GAME_ENTRY(worldgen_objects, "operator_delete", call, BOTH)
GAME_ENTRY(worldgen_objects, "cube::Plant", type, BOTH)
GAME_ENTRY(worldgen_objects, "cube::Plant.type", field, BOTH)
GAME_ENTRY(worldgen_objects, "cube::Plant.pos", field, BOTH)
GAME_ENTRY(worldgen_objects, "cube::Plant.scale", field, BOTH)
GAME_ENTRY(worldgen_objects, "cube::Plant.rotation", field, BOTH)
GAME_ENTRY(worldgen_objects, "cube::Plant.color", field, BOTH)
GAME_ENTRY(worldgen_objects, "cube::Plant.flags", field, BOTH)

/* Chest loot: items from the game's own generator pair (as a new creature's loot) put into a zone object's inventory, which
   starts 0x48 into it (its constructor builds it there). Cube.exe only: Server.exe's inventory_add is not verified. */
GAME_PRIMITIVE(worldgen_loot, "World generation")
GAME_BUILDS(worldgen_loot, CLIENT)
GAME_ENTRY(worldgen_loot, "cube::Zone.objects", field, BOTH)
GAME_ENTRY(worldgen_loot, "cube::ZoneObject.type", field, BOTH)
GAME_ENTRY(worldgen_loot, "cube::ZoneObject.state", field, BOTH)
GAME_ENTRY(worldgen_loot, "item_generate", call, CLIENT)
GAME_ENTRY(worldgen_loot, "item_generate_alt", call, CLIENT)
GAME_ENTRY(worldgen_loot, "inventory_add", call, CLIENT)

/* Spawns: a cube::Spawn from the game's allocator and constructor, dressed and equipped as generateZone's last spawn loop
   does, put into the zone's spawn vector at base_spawn_count (before the mission population refreshZonePopulation adds), and the
   count raised by one, so a later refresh keeps it. */
GAME_PRIMITIVE(worldgen_spawns, "World generation")
GAME_ENTRY(worldgen_spawns, "cube::Zone.spawns", field, BOTH)
GAME_ENTRY(worldgen_spawns, "cube::Zone.base_spawn_count", field, BOTH)
GAME_ENTRY(worldgen_spawns, "operator_new", call, BOTH)
GAME_ENTRY(worldgen_spawns, "cube::Spawn::Spawn", call, BOTH)
GAME_ENTRY(worldgen_spawns, "IntVector::push_back", call, BOTH)
GAME_ENTRY(worldgen_spawns, "creature_appearance_for_type", call, BOTH)
GAME_ENTRY(worldgen_spawns, "spawn_equipment", call, BOTH)
GAME_ENTRY(worldgen_spawns, "cube::Spawn", type, BOTH)
GAME_ENTRY(worldgen_spawns, "cube::Spawn.spawn_radius", field, BOTH)
GAME_ENTRY(worldgen_spawns, "cube::Spawn.pos", field, BOTH)
GAME_ENTRY(worldgen_spawns, "cube::Spawn.hostile_type", field, BOTH)
GAME_ENTRY(worldgen_spawns, "cube::Spawn.entity_type", field, BOTH)
GAME_ENTRY(worldgen_spawns, "cube::Spawn.level", field, BOTH)
GAME_ENTRY(worldgen_spawns, "cube::Spawn.creature_id", field, BOTH)
GAME_ENTRY(worldgen_spawns, "cube::Spawn.rotation", field, BOTH)
GAME_ENTRY(worldgen_spawns, "cube::Spawn.power_base", field, BOTH)
GAME_ENTRY(worldgen_spawns, "cube::Spawn.appearance", field, BOTH)
GAME_ENTRY(worldgen_spawns, "cube::AppearanceData.flags", field, BOTH)

/* Terrain queries: the ground of a column, from the zone's columns (the `worldgen` entries) or from the game's terrain function
   with no zone; that one is refused for a column whose region slot is empty. */
GAME_PRIMITIVE(worldgen_terrain, "World generation")
GAME_ENTRY(worldgen_terrain, "cube::World::terrainHeight", call, BOTH)
GAME_ENTRY(worldgen_terrain, "cube::World.regions", field, BOTH)
GAME_ENTRY(worldgen_terrain, "cube::Zone.fields", field, BOTH)
GAME_ENTRY(worldgen_terrain, "cube::Field", type, BOTH)
GAME_ENTRY(worldgen_terrain, "cube::Field.base_z", field, BOTH)
GAME_ENTRY(worldgen_terrain, "cube::Field.blocks", field, BOTH)
GAME_ENTRY(worldgen_terrain, "cube::Field.size", field, BOTH)
GAME_ENTRY(worldgen_terrain, "cube::Block", type, BOTH)
GAME_ENTRY(worldgen_terrain, "cube::Block.type", field, BOTH)

/* The zone's site: its map cell in cube::Region.cells and the scenery record of its 8 by 8 square, read from the zone's region. */
GAME_PRIMITIVE(worldgen_site, "World generation")
GAME_ENTRY(worldgen_site, "cube::World.regions", field, BOTH)
GAME_ENTRY(worldgen_site, "cube::Region.cells", field, BOTH)
GAME_ENTRY(worldgen_site, "cube::RegionCell.kind", field, BOTH)
GAME_ENTRY(worldgen_site, "cube::RegionCell.style", field, BOTH)
GAME_ENTRY(worldgen_site, "cube::RegionCell.level", field, BOTH)
GAME_ENTRY(worldgen_site, "cube::RegionCell.rarity", field, BOTH)
GAME_ENTRY(worldgen_site, "cube::Region.records", field, BOTH)
GAME_ENTRY(worldgen_site, "cube::MissionData.place_category_id", field, BOTH)

/* Structures: the loader stamps each structure instance's part at the worldgen.zone site with setBlock (the `worldgen`
   entries) before the mods' handlers, and places grid instances from the seed: the terrain height and the region's cells and
   records decide the anchors (a zone holding a game site is refused), for any zone of a loaded region, also from the game thread
   (structure_find). */
GAME_PRIMITIVE(structures, "World generation")
GAME_ENTRY(structures, "cube::World::zoneGeneratedSite", site, BOTH)
GAME_ENTRY(structures, "cube::World::setBlock", call, BOTH)
GAME_ENTRY(structures, "cube::World.seed", field, BOTH)
GAME_ENTRY(structures, "cube::World::terrainHeight", call, BOTH)
GAME_ENTRY(structures, "cube::World.regions", field, BOTH)
GAME_ENTRY(structures, "cube::Region.cells", field, BOTH)
GAME_ENTRY(structures, "cube::RegionCell.kind", field, BOTH)
GAME_ENTRY(structures, "cube::RegionCell.style", field, BOTH)
GAME_ENTRY(structures, "cube::RegionCell.level", field, BOTH)
GAME_ENTRY(structures, "cube::RegionCell.rarity", field, BOTH)
GAME_ENTRY(structures, "cube::World::generateDungeon", detour, BOTH)
GAME_ENTRY(structures, "cube::Region.records", field, BOTH)
GAME_ENTRY(structures, "cube::MissionData.place_category_id", field, BOTH)
/* A vanilla_dungeon structure's own name for the sites it claims (placement.title): the game names a dungeon by its area's record
   (kind 14, centred on the dungeon zone) through cube::Speech::regionName, for the place banner and the world map, and the loader
   puts the title in place of the game's text, its '@' the game's random name for the record. Names are drawn by Cube.exe only. */
GAME_PRIMITIVE(structure_titles, "World generation")
GAME_BUILDS(structure_titles, CLIENT)
GAME_ENTRY(structure_titles, "cube::Speech::regionName", detour, CLIENT)
GAME_ENTRY(structure_titles, "cube::World::randomName", call, CLIENT)
GAME_ENTRY(structure_titles, "wstring_assign_cstr", call, CLIENT)
GAME_ENTRY(structure_titles, "std::wstring", type, BOTH)
GAME_ENTRY(structure_titles, "cube::World.seed", field, BOTH)
GAME_ENTRY(structure_titles, "cube::MissionData.origin_x", field, BOTH)
GAME_ENTRY(structure_titles, "cube::MissionData.origin_y", field, BOTH)
GAME_ENTRY(structure_titles, "cube::MissionData.place_category_id", field, BOTH)
GAME_ENTRY(structure_titles, "cube::MissionData.style", field, BOTH)
GAME_ENTRY(structure_titles, "cube::MissionData.seed", field, BOTH)
GAME_ENTRY(structure_titles, "cube::MissionData.area_level", field, BOTH)
/* A claimed site's area: the game keeps a dungeon's area, where its quest starts (the server) and its quest tag
   shows (the client), as a round record of kind 14 centred on the dungeon zone, radius 150. Once region_generate has made a region,
   the loader widens the record of each site a vanilla_dungeon structure claims to claim_area_radius (structgen/claim.h), so the
   structure's footprint (placement.area) lies inside it. */
GAME_PRIMITIVE(structure_areas, "World generation")
GAME_ENTRY(structure_areas, "region_generate", detour, BOTH)
GAME_ENTRY(structure_areas, "cube::World.seed", field, BOTH)
GAME_ENTRY(structure_areas, "cube::World.regions", field, BOTH)
GAME_ENTRY(structure_areas, "cube::Region.cells", field, BOTH)
GAME_ENTRY(structure_areas, "cube::RegionCell.kind", field, BOTH)
GAME_ENTRY(structure_areas, "cube::RegionCell.style", field, BOTH)
GAME_ENTRY(structure_areas, "cube::RegionCell.level", field, BOTH)
GAME_ENTRY(structure_areas, "cube::Region.records", field, BOTH)
GAME_ENTRY(structure_areas, "cube::MissionData.origin_x", field, BOTH)
GAME_ENTRY(structure_areas, "cube::MissionData.origin_y", field, BOTH)
GAME_ENTRY(structure_areas, "cube::MissionData.place_category_id", field, BOTH)
GAME_ENTRY(structure_areas, "cube::MissionData.size", field, BOTH)
/* A claimed site's name in sentences: a quest tag's objective ("Defeat the ruler in the ...") and a villager's
   talk about a place take the site's name from cube::World::addScenery, which puts each form of the record's name entry in the
   sentence's variables ('@scenery_<form>'), not from cube::Speech::regionName. After it, the loader gives the forms that hold the
   game's random name for a claimed site the structure's title, as structure_titles does for the banner. Sentences are Cube.exe's. */
GAME_PRIMITIVE(structure_scenery, "World generation")
GAME_BUILDS(structure_scenery, CLIENT)
GAME_ENTRY(structure_scenery, "cube::World::addScenery", detour, CLIENT)
GAME_ENTRY(structure_scenery, "cube::SpeechContext.variables", field, CLIENT)
GAME_ENTRY(structure_scenery, "std::tree_node", type, BOTH)
GAME_ENTRY(structure_scenery, "cube::World::randomName", call, CLIENT)
GAME_ENTRY(structure_scenery, "wstring_assign_cstr", call, CLIENT)
GAME_ENTRY(structure_scenery, "std::wstring", type, BOTH)
GAME_ENTRY(structure_scenery, "cube::World.seed", field, BOTH)
GAME_ENTRY(structure_scenery, "cube::MissionData.origin_x", field, BOTH)
GAME_ENTRY(structure_scenery, "cube::MissionData.origin_y", field, BOTH)
GAME_ENTRY(structure_scenery, "cube::MissionData.place_category_id", field, BOTH)
GAME_ENTRY(structure_scenery, "cube::MissionData.style", field, BOTH)
GAME_ENTRY(structure_scenery, "cube::MissionData.seed", field, BOTH)
GAME_ENTRY(structure_scenery, "cube::MissionData.area_level", field, BOTH)

GAME_API(game_available, none)
GAME_API(game_enum, none)
GAME_API(creature_get, entity_state)
GAME_API(creature_player, entity_state)
GAME_API(creature_spawn, spawn)
GAME_API(creature_find, entity_state)
GAME_API(creature_teleport, entity_state)
GAME_API(creature_set_yaw, entity_state)
GAME_API(creature_give_item, items)
GAME_API(creature_set_flags, creature_root)
GAME_API(body_define, creature_body)
GAME_API(body_name, creature_body)
GAME_API(creature_body_attach, creature_body)
GAME_API(creature_body_play, creature_body)
GAME_API(creature_body_offset, creature_body)
GAME_API(creature_body_weight, creature_body)
GAME_API(creature_body_read, creature_body)
GAME_API(creature_body_point, creature_body)
GAME_API(ability_get, ability_state)
GAME_API(ability_cooldown, ability_state)
GAME_API(ability_cooldown_set, ability_state)
GAME_API(ability_start, ability_use)
GAME_API(ability_end, ability_state)
GAME_API(ability_rank_get, ability_ranks)
GAME_API(ability_rank_set, ability_ranks)
GAME_API(animation_define_from_text, none)
GAME_API(animation_preview, none)
GAME_API(animation_preview_clear, none)
GAME_API(ability_animation_bind, none)
GAME_API(ability_animation_bind_for, none)
GAME_API(ui_node_find, ui)
GAME_API(ui_node_get, ui)
GAME_API(ui_node_child, ui)
GAME_API(render_get, ui)
GAME_API(ui_node_game, ui_write)
GAME_API(ui_node_clone, ui_write)
GAME_API(ui_node_set_parent, ui_write)
GAME_API(ui_node_set_visible, ui_write)
GAME_API(ui_node_set_text, ui_write)
GAME_API(ui_node_transform_get, ui_write)
GAME_API(ui_node_transform_set, ui_write)
GAME_API(ui_node_stretch, ui_write)
GAME_API(ui_text_style_get, ui_write)
GAME_API(ui_text_style_set, ui_write)
GAME_API(ui_node_cursor, ui_write)
GAME_API(ui_node_on_click, ui_widgets)
GAME_API(ui_widget_create, ui_widgets)
GAME_API(ui_text_draw, ui_widgets)
GAME_API(ui_text_width, ui_widgets)
GAME_API(ui_remove, ui_widgets)
GAME_API(title_item_add, ui_title)
GAME_API(title_items_hide, ui_title)
GAME_API(particle_spawn, particles)
GAME_API(light_spawn, lights)
GAME_API(light_set, lights)
GAME_API(light_remove, lights)
GAME_API(world_block, terrain)
GAME_API(creature_hit, world_step)
GAME_API(creature_state_get, creature_state)
GAME_API(creature_state_set, creature_state)
GAME_API(shot_take, player_shots)
GAME_API(projectile_push, player_shots)
GAME_API(worldgen_block_get, worldgen)
GAME_API(worldgen_block_set, worldgen)
GAME_API(worldgen_blocks_get, worldgen)
GAME_API(worldgen_blocks_set, worldgen)
GAME_API(worldgen_fill, worldgen)
GAME_API(worldgen_stamp, worldgen)
GAME_API(worldgen_object_add, worldgen_objects)
GAME_API(worldgen_light_add, worldgen_objects)
GAME_API(worldgen_plants_remove, worldgen_objects)
GAME_API(worldgen_chest_stock, worldgen_loot)
GAME_API(render_draw_register, render_draw)
GAME_API(render_draw_unregister, render_draw)
GAME_API(render_model_draw, render_draw)
GAME_API(render_model_draw_look, render_draw)
GAME_API(worldgen_spawn_add, worldgen_spawns)
GAME_API(worldgen_ground_height, worldgen_terrain)
GAME_API(worldgen_site, worldgen_site)
GAME_API(structure_find, structures)
GAME_API(structure_layout, structures)
GAME_API(creature_body_rate, creature_body)
GAME_API(creature_body_fill, creature_body)
GAME_API(item_define, mod_items)
GAME_API(item_on_use, item_use)
GAME_API(world_drop_item, world_drop)
GAME_API(creature_pet_item_get, pet_item)
GAME_API(creature_pet_item_equip, pet_equip)
GAME_API(creature_combat_target, pet_combat)
GAME_API(creature_box_set, creature_state)
GAME_API(pet_ride_rule, pet_ride)
GAME_API(creature_stamina_get, creature_stamina)
GAME_API(creature_stamina_set, creature_stamina)

GAME_PRIMITIVE(creature_detail, "Creature detail")
GAME_ENTRY(creature_detail, "cube::CreatureData.hp", field, BOTH)
GAME_ENTRY(creature_detail, "cube::CreatureData.accel", field, BOTH)
GAME_ENTRY(creature_detail, "cube::CreatureData.mp", field, BOTH)
GAME_ENTRY(creature_detail, "cube::CreatureData.roll_time", field, BOTH)
GAME_ENTRY(creature_detail, "cube::CreatureData.max_hp_multiplier", field, BOTH)
GAME_ENTRY(creature_detail, "cube::CreatureData.current_xp", field, BOTH)
GAME_ENTRY(creature_detail, "cube::CreatureData.parent_owner", field, BOTH)
GAME_ENTRY(creature_detail, "cube::Creature.riding_stamina", field, BOTH)
GAME_ENTRY(creature_detail, "cube::Creature::maxHp", call, BOTH)
GAME_ENTRY(creature_detail, "cube::Creature.pet_id", field, BOTH)
GAME_ENTRY(creature_detail, "cube::CreatureData.physics_flags", field, BOTH)
GAME_ENTRY(creature_detail, "cube::CreatureData.flags", field, BOTH)
GAME_ENTRY(creature_detail, "cube::CreatureData.body_roll", field, BOTH)
GAME_ENTRY(creature_detail, "cube::Creature.hit_flash", field, BOTH)
GAME_ENTRY(creature_detail, "cube::Creature.stealth", field, BOTH)

GAME_PRIMITIVE(creature_threat, "Creature threat")
GAME_ENTRY(creature_threat, "cube::Creature.threat", field, BOTH)
GAME_ENTRY(creature_threat, "creature_map_slot", call, BOTH)
GAME_ENTRY(creature_threat, "creature_map_erase", call, BOTH)

GAME_PRIMITIVE(creature_name, "Creature name")
GAME_ENTRY(creature_name, "cube::CreatureData.name", field, BOTH)

/* creature_calls.cpp. */
GAME_PRIMITIVE(creature_stats, "Creature stats")
GAME_ENTRY(creature_stats, "creature_damage", call, BOTH)
GAME_ENTRY(creature_stats, "cube::Creature::armor", call, BOTH)
GAME_ENTRY(creature_stats, "cube::Creature::resistance", call, BOTH)
GAME_ENTRY(creature_stats, "cube::CreatureData.skills", field, BOTH)
GAME_ENTRY(creature_stats, "riding_speed", call, CLIENT)

GAME_PRIMITIVE(creature_enemy, "Creature enmity")
GAME_ENTRY(creature_enemy, "creatures_are_enemies", call, BOTH)

GAME_PRIMITIVE(creature_xp, "Creature experience")
GAME_ENTRY(creature_xp, "cube::CreatureData.current_xp", field, BOTH)
GAME_ENTRY(creature_xp, "cube::CreatureData.level", field, BOTH)
GAME_ENTRY(creature_xp, "creature_level_up", call, BOTH)

GAME_PRIMITIVE(creature_max_hp, "Creature maximum health rule")
GAME_ENTRY(creature_max_hp, "cube::Creature::maxHp", detour, BOTH)

GAME_PRIMITIVE(creature_name_tag, "Name tag rule")
GAME_BUILDS(creature_name_tag, CLIENT)
GAME_ENTRY(creature_name_tag, "cube::GameController::lookAtNameSite", site, CLIENT)

GAME_API(creature_stats_get, creature_stats)
GAME_API(creature_is_enemy, creature_enemy)
GAME_API(creature_xp_add, creature_xp)
GAME_API(creature_max_hp_rule, creature_max_hp)
GAME_API(creature_name_tag_rule, creature_name_tag)

GAME_API(creature_list, entity_state)
GAME_API(creature_threat_list, creature_threat)
GAME_API(creature_threats_on, creature_threat)
GAME_API(creature_threat_set, creature_threat)
GAME_API(creature_threat_erase, creature_threat)
GAME_API(creature_hp_multiplier_set, creature_detail)
GAME_API(creature_name_get, creature_name)
GAME_API(creature_name_set, creature_name)
GAME_API(creature_equipment_get, pet_item)

GAME_API(sound_play, sound)
GAME_API(sound_play_game, sound)
GAME_API(game_option_get, game_options)
GAME_API(world_time_get, world_time)
GAME_API(world_time_set, world_time)
GAME_API(camera_get, camera)

GAME_API(render_draw_register_at, render_draw)
GAME_API(creature_set_tint, creature_tint)
GAME_API(creature_marker_set, creature_marker)
GAME_API(creature_pose_freeze, creature_pose_freeze)
GAME_API(creature_copy_set, creature_copy)
GAME_API(creature_copy_remove, creature_copy)
GAME_API(creature_part_transform, creature_parts)

/* progression (primitives.md, Character events): the saved characters */
GAME_PRIMITIVE(character_events, "Character events")
GAME_BUILDS(character_events, CLIENT)
GAME_ENTRY(character_events, "create_character", detour, CLIENT)
GAME_ENTRY(character_events, "save_character", detour, CLIENT)
GAME_ENTRY(character_events, "character_select_click", detour, CLIENT)
GAME_ENTRY(character_events, "load_character", detour, CLIENT)
GAME_ENTRY(character_events, "cube::GameController.player", field, CLIENT)
GAME_ENTRY(character_events, "cube::GameController.characters", field, CLIENT)
GAME_ENTRY(character_events, "cube::GameController.selected_character", field, CLIENT)
GAME_ENTRY(character_events, "cube::CreatureData.level", field, BOTH)
GAME_ENTRY(character_events, "cube::CreatureData.current_xp", field, BOTH)

/* sim.xp_reward where the hit is computed */
GAME_PRIMITIVE(xp_rewards, "Experience rewards")
GAME_ENTRY(xp_rewards, "cube::World::killXpSite", site, BOTH)
GAME_ENTRY(xp_rewards, "cube::World::questQuantitySite", site, BOTH)
GAME_ENTRY(xp_rewards, "is_giant_creature", call, BOTH)
GAME_ENTRY(xp_rewards, "cube::Creature.id", field, BOTH)
GAME_ENTRY(xp_rewards, "cube::CreatureData.level", field, BOTH)

/* sim.xp_reward where a reward item is taken */
GAME_PRIMITIVE(xp_payout, "Reward payout")
GAME_BUILDS(xp_payout, CLIENT)
GAME_ENTRY(xp_payout, "cube::GameController::itemXpSite", site, CLIENT)

/* item.generate */
GAME_PRIMITIVE(item_generate_events, "Item generation")
GAME_ENTRY(item_generate_events, "item_generate", detour, BOTH)
GAME_ENTRY(item_generate_events, "item_generate_alt", detour, BOTH)
GAME_ENTRY(item_generate_events, "item_generate_any", detour, BOTH)
GAME_ENTRY(item_generate_events, "cube::World::itemKillReturn", site, BOTH)
GAME_ENTRY(item_generate_events, "cube::World::itemKillAltReturn", site, BOTH)
GAME_ENTRY(item_generate_events, "cube::World::itemKillAnyReturn", site, BOTH)
GAME_ENTRY(item_generate_events, "cube::World::itemSpawnReturn", site, BOTH)
GAME_ENTRY(item_generate_events, "cube::World::itemSpawnAltReturn", site, BOTH)
GAME_ENTRY(item_generate_events, "cube::World::itemRewardReturn", site, BOTH)
GAME_ENTRY(item_generate_events, "cube::World::itemRewardAltReturn", site, BOTH)
GAME_ENTRY(item_generate_events, "cube::World::itemAreaReturn", site, BOTH)
GAME_ENTRY(item_generate_events, "cube::World::itemAreaSecondReturn", site, BOTH)

/* worldgen.creature_level, worldgen.area_level and area_plus_levels_set */
GAME_PRIMITIVE(worldgen_levels, "Generated levels")
GAME_ENTRY(worldgen_levels, "creature_level_range", detour, BOTH)
GAME_ENTRY(worldgen_levels, "cube::World::regionAreaLevelSite", site, BOTH)
GAME_ENTRY(worldgen_levels, "cube::World::plusCompareDungeon1", site, BOTH)
GAME_ENTRY(worldgen_levels, "cube::World::plusCompareDungeon2", site, BOTH)
GAME_ENTRY(worldgen_levels, "cube::World::plusCompareDungeon3", site, BOTH)
GAME_ENTRY(worldgen_levels, "cube::World::plusCompareDungeon4", site, BOTH)
GAME_ENTRY(worldgen_levels, "cube::World::plusCompareMission1", site, BOTH)
GAME_ENTRY(worldgen_levels, "cube::World::plusCompareMission2", site, BOTH)
GAME_ENTRY(worldgen_levels, "cube::World::plusCompareMission3", site, BOTH)
GAME_ENTRY(worldgen_levels, "cube::World::plusCompareMission4", site, BOTH)
GAME_API(area_plus_levels_set, worldgen_levels)

/* item.use, item_use_rule and item_equip_rule */
GAME_PRIMITIVE(item_rules, "Item rules")
GAME_BUILDS(item_rules, CLIENT)
GAME_ENTRY(item_rules, "cube::GameController::useItem", detour, CLIENT)
GAME_ENTRY(item_rules, "can_equip_item", detour, CLIENT)
GAME_ENTRY(item_rules, "item_usable_by_class", call, CLIENT)
GAME_ENTRY(item_rules, "cube::GameController.player", field, CLIENT)
GAME_ENTRY(item_rules, "cube::GameController::quickUseLevelSite", site, CLIENT)
GAME_ENTRY(item_rules, "cube::GameController::ringUseLevelSite", site, CLIENT)
GAME_ENTRY(item_rules, "cube::GameController::usableListLevelSite", site, CLIENT)
GAME_API(item_use_rule, item_rules)
GAME_API(item_equip_rule, item_rules)

/* creature_recipe_count, _get and _set */
GAME_PRIMITIVE(recipes, "Known formulas")
GAME_BUILDS(recipes, CLIENT)
GAME_ENTRY(recipes, "cube::Creature.character_style", field, CLIENT)
GAME_ENTRY(recipes, "cube::ItemData", type, BOTH)
GAME_API(creature_recipe_count, recipes)
GAME_API(creature_recipe_get, recipes)
GAME_API(creature_recipe_set, recipes)

/* net.player_update */
GAME_PRIMITIVE(player_update, "Player update")
GAME_BUILDS(player_update, SERVER)
GAME_ENTRY(player_update, "creature_update_level_site", site, SERVER)
GAME_ENTRY(player_update, "cube::CreatureData.level", field, BOTH)
GAME_API(net_disconnect, player_update)

/* Creature kinds: type numbers of the mods' own above the game's 0..155 (primitives.md, Creature kinds). creature_spawn builds
   one with Spawn's recipe; the detours answer for the traits a kind takes from a vanilla race. */
GAME_PRIMITIVE(creature_kinds, "Creature kinds")
GAME_ENTRY(creature_kinds, "creature_appearance_for_type", call, BOTH)
GAME_ENTRY(creature_kinds, "cube::CreatureData.entity_type", field, BOTH)
GAME_ENTRY(creature_kinds, "cube::CreatureData.appearance", field, BOTH)
GAME_ENTRY(creature_kinds, "cube::AppearanceData.scale", field, BOTH)
GAME_ENTRY(creature_kinds, "cube::AppearanceData.flags", field, BOTH)
GAME_ENTRY(creature_kinds, "cube::CreatureData.name", field, BOTH)
GAME_ENTRY(creature_kinds, "is_giant_creature", detour, BOTH)
GAME_ENTRY(creature_kinds, "is_pet_race", detour, BOTH)
GAME_ENTRY(creature_kinds, "cube::World::initCompanionEndSite", site, BOTH)
GAME_ENTRY(creature_kinds, "rider_offset", detour, CLIENT)
GAME_ENTRY(creature_kinds, "cube::World::creatureKey", detour, CLIENT)
GAME_ENTRY(creature_kinds, "operator_new", call, CLIENT)
GAME_ENTRY(creature_kinds, "std::wstring", type, BOTH)
GAME_API(creature_kind_of, creature_kinds)
GAME_API(creature_kind_list, creature_kinds)

/* model props, 1.10 */
GAME_API(prop_group_set, model_props)
GAME_API(prop_group_remove, model_props)

#undef GAME_PRIMITIVE
#undef GAME_BUILDS
#undef GAME_ENTRY
#undef GAME_API
