# API primitives

The hand-off to `add-game-api` (game-atlas, "Hand-off to the game-API specification"): the primitives the game API
plans, the mapping entries each one builds on, their statuses, and the gaps that remain. The subsystem pages explain
the entries; this page only inventories them. `kmap check` resolves every qualified name below, and
`test_ready_for_the_api_spec` checks that each stated status matches the mapping.

The first two API slices are **creatures** (entity state, entity list, spawn) and **combat** (animation and mode,
damage). Their primitives cite only `verified` entries. The other five are scoped: each cites the best entries
there are, most of them `candidate`, and lists its gaps.

**Abilities**, the last section, serves `add-ability-api`: seven primitives (design D11) in one section, at the
statuses of 2026-10-05.

**Foundation** is not a primitive of its own: it lists what `add-game-api`'s base layer uses (the World of each side,
the World step, creature handles and ownership), which every primitive builds on. Its entries are `verified` in both
builds unless the Use column says otherwise. The game API's entry list (`loader/src/game/entries.inc`) names this
page's sections, and its entries test checks every entry it uses against them.

Statuses are Cube.exe's. Where a Server.exe twin has a different status, the Use column says so. Format of each
section: a `Slice:` line, a table (Entry | Status | Use), then a `Gaps:` line.

## Foundation

Slice: base (`add-game-api`). Pages: [core](core.md), [world](world.md), [creatures](creatures.md).

| Entry | Status | Use |
|---|---|---|
| `cube::game_controller` | verified | Cube.exe only: the way to the client's World |
| `cube::GameController.world` | verified | Cube.exe only: the World of both sides in single-player, and of a joined client |
| `cube::World::update` | verified | the World step, detoured: captures Server.exe's World (`this`), marks the step, runs the safe points |
| `cube::World.lock` | verified | the World's critical section: the guard holds it for each call (other threads take it on every side) |
| `win32::CriticalSection` | verified | the lock's type: its address goes to `EnterCriticalSection` and `LeaveCriticalSection` |
| `cube::World.creatures` | verified | the creature map: its size for the `game` command, and the look-up behind `game hold` |
| `std::map` | verified | the VC110 map layout, for the size and the look-up by id |
| `std::tree_node` | verified | the map's nodes: the `game` command walks them to count the creatures |
| `cube::World.local_player` | verified | the client side's own creature, the one creature the client side owns |
| `cube::World.joined` | verified | tells a joined client's World from single-player's, for the `game` command |
| `cube::Creature.id` | verified | the creature's id, shown by the `game` command |
| `cube::Creature::~Creature` | verified | the destructor, detoured: invalidates the creature's handles |

Gaps: Server.exe reaches its World only through `cube::World::update`'s `this`, so its server side has no World
before the first step. The two detoured functions have their prototypes (task 2.1), and Server.exe's tick, for
`sim.tick`, is `cube::World::update` itself: `main` calls it exactly once per loop pass (task 2.4,
`probe:server-tick`). The World's lock is taken by more threads than the game thread in every mode (task 2.2): the
zone thread, Cube.exe's 0x469B80 and, in multiplayer, each connection's receive and send threads; the game thread
holds it for the whole step (all of Cube.exe's `cube::GameController::update`).

## Entity state

Slice: 1 (creatures). Pages: [creatures](creatures.md).

| Entry | Status | Use |
|---|---|---|
| `cube::Creature.id` | verified | the entity id, the key of the creature map |
| `cube::Creature.data` | verified | the creature's state block (cuwo's creature data) |
| `cube::CreatureData.pos` | verified | position: 65,536 units per block, x east, y north, z up |
| `cube::CreatureData.velocity` | verified | velocity |
| `cube::CreatureData.body_yaw` | verified | facing: degrees counter-clockwise from +y (north), facing vector (-sin, cos) |
| `cube::CreatureData.hp` | verified | health; the step clamps it to max hp |
| `cube::CreatureData.max_hp_multiplier` | verified | scales max hp (raise it before a high hp) |
| `cube::CreatureData.mp` | verified | mana, or a warrior's rage |
| `cube::Creature.stamina` | verified | stamina |
| `cube::CreatureData.level` | verified | level (armour grows with it) |
| `cube::CreatureData.current_xp` | verified | experience |
| `cube::CreatureData.name` | verified | display name |
| `cube::CreatureData.entity_type` | verified | race or monster type |
| `cube::CreatureData.class_type` | verified | class |
| `cube::CreatureData.hostile_type` | verified | player, hostile, NPC, … |
| `cube::CreatureData.appearance` | verified | the appearance block (models, colours, scales) |
| `cube::Creature.hit_counts` | verified | a creature's hits per victim id (node +0x10 key, +0x18 float); `creature_combat_target` reads the owner's for a pet (the `pet_combat` primitive; probe `pet-built`) |
| `cube::CreatureData.parent_owner` | verified | a companion's owner id; the pet's combat target and `creature.pet_built` use it |
| `cube::World::initCompanionEndSite` | verified | the mid hook that raises `creature.pet_built` (Cube.exe) |
| `cube::CreatureData.equipment` | verified | the equipped items |
| `cube::EntityType` | verified | the names of `entity_type`'s values, 0 to 155 |
| `cube::HostileType` | verified | the names of `hostile_type`'s values: 0 player, 1 hostile, 2 friendly, 3 named friendly, 6 target |

Gaps: `cube::ClassType` and the appearance fields are candidate, so the API gives the class and the look as raw
numbers. body_pitch and specialization (in the creature data) are still candidate and are left out. Which writes the server keeps in multiplayer is only known for
hp (the client decides its own) and position (client-authoritative).

## Entity list

Slice: 1 (creatures). Pages: [creatures](creatures.md), [core](core.md).

| Entry | Status | Use |
|---|---|---|
| `cube::game_controller` | verified | Cube.exe's global game controller, the way in |
| `cube::GameController.world` | verified | the client's World, embedded in the controller |
| `cube::GameController.player` | verified | the local player's creature |
| `cube::Server.world` | verified | the server's World (Server.exe) |
| `cube::World.creatures` | verified | every creature, a map from id to creature |
| `cube::World.local_player` | verified | the local player, as the World sees it |
| `cube::World.joined` | verified | whether the World is a joined client's |
| `std::map` | verified | the VC110 map layout, to walk and look up the creature map |
| `cube::World::update` | verified | the World step: the per-frame point to iterate safely |

Gaps: none for reading on the client. Server.exe has no mapped global like `cube::game_controller`, so a
server-side API needs a hook that captures the Server object to reach `cube::Server.world`.

## Spawn

Slice: 1 (creatures). Pages: [creatures](creatures.md), [world](world.md).

| Entry | Status | Use |
|---|---|---|
| `cube::World.creatures` | verified | recipe step 1, the id: the lowest id in the map, but not above 0, minus 1 |
| `std::map` | verified | the map layout: the lowest id is the leftmost node |
| `operator_new` | verified | step 2: the game's allocator (MSVCR110), 0x1E60 bytes, so the game can free the creature |
| `cube::Creature::Creature` | verified | step 3: the constructor, with the new id; it zeroes the behaviour pointer |
| `cube::EntityType` | verified | step 4: the types a spawn accepts (0 to 155); the other fields are Entity state's |
| `cube::HostileType` | verified | step 4: a spawn's hostility (a player hits 1 and 6, not 2 and 3) |
| `cube::Creature::maxHp` | verified | step 5: `data.hp` is set to it. Cube.exe only for now |
| `creature_appearance_for_type` | verified | step 6: the type's look, a random variation (style NULL). Cube.exe only for now |
| `cube::CreatureData.appearance` | verified | step 6: where the look is written |
| `creature_map_slot` | verified | step 7, the insert: the map's `operator[]`, the creature goes in the returned slot. Cube.exe only for now |
| `cube::Creature::~Creature` | verified | the destructor, for despawn |
| `operator_delete` | verified | its free |
| `cube::World::creatureCreateSite` | verified | where the World inserts a creature it created (on spawn, hook here) |
| `cube::World::creatureDespawnSite` | verified | where the World removes creatures that left the loaded zones (a spawned one too) |
| `cube::World::creatureDeathRemoveSite` | verified | where the World removes a dead creature (set hp to 0 to kill; a spawned one too) |

Gaps: the recipe (steps 1 to 7, the game's own, in the World step; the creatures page has it) replaces a
hand-written tree insert. Its three calls are mapped on Cube.exe only (their Server.exe twins are not), so the first
slice spawns in single-player only; how a spawned creature reaches other players is unknown. Step 8, the behaviour,
is the next section: without it a spawned creature stands still.

A spawn's quest (add-dragon-den 4.12): the `spawn_quest` primitive (Cube.exe only, with `creature_spawn`) makes a spawned creature a
dungeon quest's target, as the game's zone spawn step makes a vanilla dungeon's guards (0x610185): its home zone in `start_chunk`
(the zone x, y and a spawn index; the loader writes 0x7FFFFFFF, an index no zone has, so the game finds no spawn and no gate of it)
and the target byte. On a kill by a player's hit, `cube::World::applyHit` reads the area record of the home zone's 8 x 8 square
(zone / 8, 0x59640A) and completes its quest when it is a dungeon quest (kind 5) not yet completed and the byte is set (0x596455).

| Entry | Status | Use |
|---|---|---|
| `cube::CreatureData.start_chunk` | verified | the creature's home zone: the area whose quest its death completes |
| `cube::Creature.dungeon_mission_target` | verified | set to 1: its death counts for the area's dungeon quest |

## Behavior

Slice: 2 (milestone B of `add-entity-spawner`, monsters that fight). Pages: [creatures](creatures.md), [ai](ai.md).
Raised to verified on 2026-09-30 (the user saw the table of probe `spawn-behavior`). Cube.exe only for now.

| Entry | Status | Use |
|---|---|---|
| `cube::Creature.behavior` | verified | recipe step 8: the creature's behaviour pointer (+0x13E4); zero after the constructor |
| `operator_new` | verified | each behaviour object comes from it (12, 20, 4 and 8 bytes), so `~Creature` can free the sequence |
| `cube::SequentialBehavior::SequentialBehavior` | verified | the container: the zone default's outer object, thiscall, no argument, returns `this` |
| `cube::CombatBehavior::CombatBehavior` | verified | the fighting child; one stack argument (the zone default passes 20.0f) |
| `cube::LookAtPlayerBehavior::LookAtPlayerBehavior` | verified | the second child, no argument |
| `cube::RandomWalkBehavior::RandomWalkBehavior` | verified | the third child, no argument (the zone leaves it out for some kinds) |
| `std::list::push_back` | verified | appends a child: `this` = the sequence + 4, the stack argument the address of the child pointer |
| `cube::CompanionBehavior::CompanionBehavior` | verified | 16 bytes, no argument; the owner's creature id (uint64) goes to +8 and +0xC by hand, as the pet and the summon do; `behavior_companion` (8.3) |
| `cube::WalkPathBehavior::WalkPathBehavior` | verified | 28 bytes, one float (2.0f); the waypoints are a vector at +4; zero the block first (+0x14); `behavior_path` (8.3) |
| `WaypointVector::push_back` | verified | appends a `cube::LongVector3` to a walk path (`this` = the behaviour + 4); `behavior_path` (8.3) |
| `cube::RandomInteractionBehavior::RandomInteractionBehavior` | candidate | 8.1, no visible effect in 8.2, no API kind: 8 bytes, no argument |
| `cube::SpawnLocationBehavior::SpawnLocationBehavior` | candidate | 8.1, no visible effect in 8.2, no API kind: 4 bytes, no argument, no state |

The zone default is built in this order, as in the game (0x60EBAD): the sequence first, then each child is
constructed and appended. The result goes into `behavior`. Nothing else is needed: the creature's World step calls
the behaviour, and `~Creature` and `cube::Creature::reset` free only the sequence's own block (operator_delete, no
virtual destructor), so the children and the list's nodes stay allocated when the creature is removed: a small leak
the game has with its own creatures too.

The rows marked 8.1 (the two candidates left) are milestone D's (`add-entity-spawner`, section 8): the constructors the zone default does not
use, statically read only, candidate until probe `spawn-behavior-all` (8.2). The [ai](ai.md) page's "Behaviour
catalogue" lists what the game gives to whom: no rule keys on the entity type, the region generators choose a
behaviour per Spawn, the zone default covers a Spawn without one (nothing for a TARGET), and the pet and summon
paths build a companion whose owner is a creature id. 8.2 (probe `spawn-behavior-all`, see the `ai` page) built
each class by hand: combat (alone), companion, random walk, look at player and walk path act; spawn location and random
interaction show nothing. Hand-built objects need a zeroed block (`WalkPathBehavior` +0x14, `CompanionBehavior` +4) and
the creature's +0x1C0. Gaps: the meaning of the floats of `CombatBehavior` and `WalkPathBehavior`.

## Animation and mode

Slice: 2 (combat). Pages: [combat](combat.md).

| Entry | Status | Use |
|---|---|---|
| `cube::CreatureData.current_mode` | verified | the current mode (ability or animation id); writing it starts one |
| `cube::CreatureData.mode_start_time` | verified | time spent in the mode; write 0 with a new mode |
| `cube::AbilityId` | verified | the mode ids (0 to 110; most names are placeholders) |
| `cube::CreatureData.charged_mp` | verified | the charge a held ability builds |
| `cube::Creature.ability_cooldowns` | verified | per-ability cooldowns |
| `cube::Creature::modeInterruptible` | verified | whether the current mode may be interrupted |
| `cube::GameController::abilityStartSite` | verified | where the player's key press starts an ability |
| `cube::World::abilityDispatchSite` | verified | the per-creature, per-step switch on the mode (Server.exe twin: candidate) |

Gaps: most `cube::AbilityId` values are placeholder names (MODE_<id>); the primary attack
(`cube::Creature::primaryAttack`) and the mode's duration function are candidate. Mode 60 has no timed end, so the
API must end a forced one itself.

## Damage

Slice: 2 (combat). Pages: [combat](combat.md).

| Entry | Status | Use |
|---|---|---|
| `cube::World::hitCreature` | verified | deal damage: builds the hit, sends it, applies it (both builds) |
| `cube::World::applyHit` | verified | where a hit lands: change or veto it (both builds) |
| `cube::World::hitDamageSite` | verified | where the hit's damage is subtracted (Server.exe twin: candidate) |
| `cube::World::hitForwardSite` | verified | Server.exe: where the server forwards a player's hit (Cube.exe's is candidate) |
| `cube::World::receivedHitSite` | verified | Server.exe: where a client's hit arrives |
| `cube::World::abilityCostSite` | verified | where an ability's cost is paid |
| `cube::World.projectiles` | verified | the projectile list, for ranged damage |
| `cube::Projectile` | verified | a projectile (shooter, velocity, kind, age verified) |
| `cube::World::projectileSpawnSite` | verified | where a projectile is stored (Server.exe twin: candidate) |
| `cube::CreatureData.ray_hit` | verified | the shooter's aim (read-only for the player) |

Gaps: the hit's own fields (`cube::Hit`) are candidate, so the API passes damage through `cube::World::hitCreature`
and does not build hits itself yet. `cube::World::canHit`, armour and resistance are candidate, and so are the
attacker's damage stats (`creature_damage`, `creature_projectile_damage`, 2026-09-30). The projectile's damage,
position and skill fields are candidate.

## Items

Slice: later. Pages: [items](items.md).

| Entry | Status | Use |
|---|---|---|
| `cube::CreatureData.equipment` | verified | the equipped items; `creature_pet_item_get` copies slot 12 (the `pet_item` primitive, both builds); `creature_pet_item_equip` bags the old item with `inventory_add` and writes the new one (the `pet_equip` primitive, Cube.exe; probe `pet-equip-0720`: the old item came out whole, upgrades included, and the game rebuilt the companion in the same step) |
| `cube::ItemData` | verified | an item (cuwo's layout) |
| `cube::ItemData.type` | verified | the item kind: creature_give_item takes 1 to 0x19 (inventory-add) |
| `cube::ItemData.sub_type` | verified | the kind within the type |
| `cube::ItemData.modifier` | verified | the seed of the stat roll |
| `cube::ItemData.rarity` | verified | 0 to 4 |
| `cube::ItemData.material` | verified | the material; for coins 10, 11 or 12 |
| `cube::ItemData.level` | verified | the stored level; the quantity for coins and the stackable types |
| `cube::Creature.inventory` | verified | the creature's bags (the player's, at least): the object `inventory_add` takes, at +0x11DC |
| `cube::Inventory.tabs` | verified | the bags: a vector of vectors of 0x11C-byte slots (a count word, then the item) |
| `cube::Inventory.coins` | verified | the coin counter; coins are not kept in a slot |
| `inventory_add` | verified | adds an item to the bags (the API's insert); tab -1 picks the bag. Cube.exe only for now |
| `cube::ItemId` | candidate | item type ids |
| `item_name` | verified | an item's display name: the `mod_items` primitive detours it and overwrites the name of a mod's item (probe item-text-model-0720) |
| `ModelLoader::itemModel` | verified | the model of an item: `mod_items` detours it and returns the mod's model slot for a defined item |
| `ModelLoader::get` | verified | a model by slot: what the model detour returns for a mod item |
| `wstring_assign_cstr` | verified | sets a game string's text: the name detour writes the mod's name with it |
| `std::wstring` | verified | the game's string (MSVC 2012 layout) |
| `cube::GameController::useItem` | verified | what using a consumable runs: the `item_use` primitive detours it, and for a defined item with a callback runs the callback instead of the eat or drink action (probes use-item-0720, mod-item-use) |
| `cube::World::dropItem` | verified | a ground drop: the `world_drop` primitive calls it from inside the World step with the step's changed-zone set (probe world-drop-item-0720) |
| `cube::World::getZone` | verified | the zone at zone x, y, or null when not loaded: `world_drop` checks it before the drop (dropItem returns at once for an unloaded zone) |
| `item_tooltip` | candidate | builds an item's tooltip |
| `item_received_message` | candidate | the "you received" chat line |
| `stat_scale` | candidate | how an item's level, upgrades and rarity scale its stats (both builds) |
| `item_damage` | candidate | a weapon's DMG (both builds) |
| `item_hp` | candidate | an item's HP bonus (both builds) |
| `item_armor` | candidate | an item's ARMOR (both builds) |
| `item_resistance` | candidate | an item's RESI (both builds) |
| `cube::GameController.player` | verified | the local player, for the use callback. Cube.exe only |
| `cube::CreatureData.stun_time` | verified | a stunned player uses nothing: the game's test runs first |

Gaps: the game's own refresh of an inventory window that is already open (the loot paths call 0x4C6290 and 0x4C6400 after the
insert) is not mapped, and a function that drops an item is not; the item fields not listed above are cuwo's, unprobed. The stat getters (the four above, and tempo, crit, regeneration and heal on Cube.exe) are named by
the info box's labels but not probed (2026-09-30).

## Camera

Slice: later. Pages: [input](input.md), [rendering](rendering.md).

| Entry | Status | Use |
|---|---|---|
| `cube::CreatureData.ray_hit` | verified | the camera's hit point, rewritten every frame from the camera |
| `cube::GameController::render` | verified | the frame's render: where the camera is applied |
| `cube::GameController::onMouseMove` | candidate | mouse look |
| `matrix_transform_normal` | candidate | a matrix helper used by the renderer |

Gaps: the camera's own angles and distance are not mapped in the game controller. The camera's position and the
render space's origin are (`cube::GameController.camera_position` and `.render_origin`, candidate; the matrices the
world shader gets are in [rendering.md](rendering.md), "The world's camera and the order of a frame").

## Pet combat

Serves the `pet_combat` primitive, both builds: `creature_combat_target` and the event `creature.pet_built`.

| Entry | Status | Use |
|---|---|---|
| `cube::World::initCompanionEndSite` | verified | where a companion has been built: `creature.pet_built` is raised here |
| `cube::Creature.threat` | verified | the threat map the target is worked out from |
| `cube::Creature.hit_counts` | verified | what a creature hit and how often: a pet takes what its owner hit most |
| `cube::CreatureData.hostile_type` | verified | whose side a creature is on |
| `cube::CreatureData.parent_owner` | verified | the owner of a pet |

## Pet item

Serves `pet_item` (`creature_pet_item_get`, both builds) and `pet_equip` (`creature_pet_item_equip`, Cube.exe).

| Entry | Status | Use |
|---|---|---|
| `cube::CreatureData.equipment` | verified | the equipped items; slot 12 is the pet |
| `cube::Creature.inventory` | verified | the bags the old item goes into |
| `inventory_add` | verified | the game's insert into the bags. Cube.exe only |
| `cube::ItemData.type` | verified | the item kind |
| `cube::ItemData.sub_type` | verified | the kind within the type |
| `cube::ItemData.modifier` | verified | the seed of the stat roll |
| `cube::ItemData.rarity` | verified | 0 to 4 |
| `cube::ItemData.material` | verified | the material |
| `cube::ItemData.level` | verified | the stored level |

## World drop

Serves the `world_drop` primitive, both builds: `world_drop_item`.

| Entry | Status | Use |
|---|---|---|
| `cube::World::worldStepSite` | verified | the World step, where the step's changed-zone set is kept |
| `cube::World::dropItem` | verified | puts an item on the ground |
| `cube::World::getZone` | verified | null for a zone that is not loaded: no drop there |
| `cube::ItemData.type` | verified | the item kind |
| `cube::ItemData.sub_type` | verified | the kind within the type |
| `cube::ItemData.modifier` | verified | the seed of the stat roll |
| `cube::ItemData.rarity` | verified | 0 to 4 |
| `cube::ItemData.material` | verified | the material |
| `cube::ItemData.level` | verified | the stored level |

## Render draw

Serves the `render_draw` primitive, Cube.exe: `render_draw_register`, `render_draw_register_at` and `render_model_draw`.

| Entry | Status | Use |
|---|---|---|
| `cube::GameController::plantPassEndSite` | verified | the end of the plant pass, where a mod's draw callback runs |
| `ModelLoader::get` | verified | a model by slot |
| `Model::draw` | verified | draws a model |
| `cube::CubeShader::setOpacity` | verified | the opacity of the next draws |
| `cube::CubeShader::setColour` | verified | the colour of the next draws |
| `cube::CubeShader::setMatrices` | verified | the matrices of the next draws |

## Model props

Serves the `model_props` primitive, Cube.exe: `prop_group_set` and `prop_group_remove`. The loader draws the props of every mod at
the end of the plant pass with the calls of [Render draw](#render-draw), from its own place in that hook (no mod callback slot), and
reads the light of their blocks with `world_block`'s walk ([Terrain](#terrain)) when that primitive is there. A model's size in voxels,
for the default pivot, is read at `Model` + 0x44 (three int32), as `creature_part_transform` reads it.

| Entry | Status | Use |
|---|---|---|
| `cube::GameController::plantPassEndSite` | verified | the end of the plant pass, where the loader draws the props |
| `ModelLoader::get` | verified | a model by slot |
| `Model::draw` | verified | draws a model |
| `cube::CubeShader::setOpacity` | verified | the opacity of the next draws |
| `cube::CubeShader::setColour` | verified | the colour of the next draws, with the block light in its alpha |
| `cube::CubeShader::setMatrices` | verified | the matrices of the next draws |

## Drawing

Slice: later. Pages: [rendering](rendering.md).

| Entry | Status | Use |
|---|---|---|
| `cube::GameController::render` | verified | the frame's render: the hook point for API drawing |
| `draw_creature` | verified | draws one creature's models; `animation_pose`: the function hook of the pose provider (phase 1, the borrowed look; installed since add-ability-animation 4.2) |
| `draw_creature_join_site` | verified | `animation_pose`: Cube.exe 0x41F135, after the pose switch and before the hand adds; EDI is the draw record (phase 2, the override) |
| `cube::game_controller` | verified | `animation_pose`: the global that gives the local player (the Animator's preview clock poses only that creature); the same global as `world` |
| `plasma::Drawing` | verified | the engine's drawing class (RTTI) |
| `plasma::D3D9Engine` | verified | the Direct3D 9 engine (RTTI) |
| `render_init` | candidate | sets the device up |
| `reset_device` | candidate | device reset (resources an API draws with must survive it) |
| `cube::CubeShader::CubeShader` | candidate | the voxel shader |

Gaps: no 2D call (text, rectangles, sprites) is mapped; the loader's own Direct3D hook may be the simpler way to
draw overlays.

## UI widgets

Slice: later. Pages: [ui](ui.md).

| Entry | Status | Use |
|---|---|---|
| `plasma::Widget` | verified | the widget base class (RTTI) |
| `plasma::Widget::Widget` | candidate | its constructor |
| `plasma::load_plx` | candidate | loads a .plx interface file |
| `cube::load_interface_plx` | candidate | loads the game's interface |
| `plasma::set_node_widget` | candidate | attaches a widget to a node |
| `plasma::connect_widget` | candidate | connects a widget's signal to a handler |
| `cube::ChatWidget::ChatWidget` | candidate | the chat box, a place for API messages |

Gaps: the widget tree's root, showing and hiding a widget, and the event slots are not mapped.

## Interface

Slice: later. Pages: [ui](ui.md), [rendering](rendering.md). Serves the `ui` primitive (`ui_node_find`, `ui_node_get`,
`ui_node_child`, `render_get`); Cube.exe only. `ui_node_game` is in the next section's primitive.

| Entry | Status | Use |
|---|---|---|
| `cube::game_controller` | verified | the controller that holds the engine |
| `cube::GameController.engine` | verified | the one `plasma::D3D9Engine`, at +0x800708 |
| `plasma::D3D9Engine` | verified | the engine: owns the scene root and the device |
| `plasma::D3D9Engine.root` | verified | the scene's root node |
| `plasma::D3D9Engine.width` | verified | the client width the engine draws into |
| `plasma::D3D9Engine.height` | verified | the client height |
| `plasma::D3D9Engine.device` | verified | the `IDirect3DDevice9*` |
| `plasma::Node` | verified | a scene-tree node |
| `plasma::Node.name` | verified | its name, a `std::wstring` |
| `plasma::Node.parent` | verified | its parent node |
| `plasma::Node.children` | verified | its children, a `std::list` of node pointers in drawing order |
| `plasma::Node.display` | verified | its display: the colour and mask settings |
| `plasma::Display` | verified | the display part of a node |
| `plasma::Display.colour_index` | verified | which row of the colour table the draw call uses |
| `plasma::Display.colour_table` | verified | the colour rows (RGBA floats) |
| `std::wstring` | verified | the name's string type |
| `std::list` | verified | the children's list type |
| `std::list_node` | verified | its node: `{next, prev}`, then the element |

Changes are the three sections below. Gaps: a node's colour is not set, nodes are not destroyed (a copy is hidden), and a
node's place on the screen is only known while it is drawn.

## Interface changes

Slice: later. Page: [ui](ui.md). Serves the `ui_write` primitive (`ui_node_game`, `ui_node_clone`,
`ui_node_set_parent`, `ui_node_set_visible`, `ui_node_set_text`, `ui_node_transform_get` / `_set`, `ui_node_stretch`,
`ui_text_style_get` / `_set`, `ui_node_cursor`); Cube.exe only. Every function also needs `ui`.

| Entry | Status | Use |
|---|---|---|
| `plasma::Node.shape` | verified | a node's mesh or text |
| `plasma::Node.transformation` | verified | its anchor and scale |
| `plasma::Node.widget` | verified | its widget |
| `plasma::Display.key` | verified | the visible switch in use |
| `plasma::Display.visible_values` | verified | the visible switches |
| `plasma::Transformation` | verified | a node's place |
| `plasma::Transformation.translation_key` | verified | the translation in use |
| `plasma::Transformation.translation_values` | verified | the translations |
| `plasma::Transformation.deformation_key` | verified | the deformation in use |
| `plasma::Transformation.deformation_values` | verified | the deformations |
| `plasma::Transformation.pivot_key` | verified | the pivot in use |
| `plasma::Transformation.pivot_values` | verified | the pivots |
| `plasma::Shape` | verified | a node's shape |
| `plasma::Shape.type` | verified | a mesh or a text |
| `plasma::TextShape` | verified | a text shape |
| `plasma::TextShape.pixel_size` | verified | the font's size |
| `plasma::TextShape.stroke` | verified | the outline |
| `plasma::TextShape.flags` | verified | the centring bit |
| `plasma::SmoothMeshShape` | verified | a panel's mesh |
| `plasma::SmoothMeshShape.bounds_min` | verified | where its middle is |
| `plasma::SmoothMeshShape.bounds_max` | verified | where its middle is |
| `plasma::SmoothMeshShape::vftable` | verified | tells that mesh from others |
| `plasma::Widget` | verified | a node's widget |
| `plasma::Widget.node` | verified | the widget's node |
| `plasma::Node::clone` | verified | copies a node tree |
| `plasma::Node::setParent` | verified | moves a node |
| `plasma::Node::setText` | verified | sets the texts under a node |
| `plasma::Node::setChildText` | verified | sets the texts of the nodes of a name |
| `plasma::Widget::setPosition` | verified | places a widget by its corner |
| `plasma::Widget::setSize` | verified | sizes a widget |
| `plasma::Widget::getPosition` | verified | reads the corner |
| `plasma::Widget::getSize` | verified | reads the size |
| `plasma::Widget::getCursor` | verified | the mouse in a widget's frame |
| `cube::GameController.life_bar` | verified | the node `ui_node_game("life_bar")` gives |
| `cube::GameController.minimap` | verified | the node `ui_node_game("minimap")` gives |
| `cube::GameController.land_name` | verified | the node `ui_node_game("land_name")` gives |
| `cube::GameController.riding_bar` | verified | the node `ui_node_game("riding_bar")` gives |
| `cube::GameController.landscape` | verified | the node `ui_node_game("landscape")` gives |
| `cube::GameController.info` | verified | the node `ui_node_game("info")` gives |
| `cube::GameController.quest_tag` | verified | the node `ui_node_game("quest_tag")` gives |
| `cube::GameController.small_quest_tag` | verified | the node `ui_node_game("small_quest_tag")` gives |
| `cube::GameController.text_fx` | verified | the node `ui_node_game("text_fx")` gives |
| `cube::GameController.wait` | verified | the node `ui_node_game("wait")` gives |
| `cube::GameController.crosshair` | verified | the node `ui_node_game("crosshair")` gives |
| `cube::GameController.start_scene` | verified | the node `ui_node_game("start_scene")` gives |
| `cube::GameController.logo` | verified | the node `ui_node_game("logo")` gives |
| `cube::GameController.picroma` | verified | the node `ui_node_game("picroma")` gives |
| `cube::GameController.start_menu_node` | verified | the node `ui_node_game("start_menu_node")` gives |
| `cube::GameController.templates` | verified | the node `ui_node_game("templates")` gives |
| `cube::GameController.character_select` | verified | the node `ui_node_game("character_select")` gives |
| `cube::GameController.world_select` | verified | the node `ui_node_game("world_select")` gives |
| `cube::GameController.world_create` | verified | the node `ui_node_game("world_create")` gives |
| `cube::GameController.options_panel` | verified | the node `ui_node_game("options_panel")` gives |
| `cube::GameController.blackwidget_template` | verified | the node `ui_node_game("blackwidget_template")` gives |
| `cube::GameController.creation_back_button` | verified | the node `ui_node_game("creation_back_button")` gives |
| `cube::GameController.character_name` | verified | the node `ui_node_game("character_name")` gives |
| `cube::GameController.server_name` | verified | the node `ui_node_game("server_name")` gives |
| `cube::GameController.world_seed` | verified | the node `ui_node_game("world_seed")` gives |
| `cube::GameController.world_name` | verified | the node `ui_node_game("world_name")` gives |

The game builds its scene once, so a node lives until the game ends unless the game deletes it (the world list's cards
are rebuilt). A node is accepted when its parent links, each checked against the parent's child list, lead to the root or
to a node the controller holds (the templates are outside the tree).

## Interface widgets

Slice: later. Page: [ui](ui.md). Serves the `ui_widgets` primitive (`ui_node_on_click`, `ui_widget_create`,
`ui_text_draw`, `ui_text_width`, `ui_remove`); Cube.exe only.

| Entry | Status | Use |
|---|---|---|
| `operator_new` | verified | a widget and a connection the game deletes |
| `plasma::create_node` | verified | a widget's node |
| `plasma::Widget` | verified | the widget made |
| `plasma::Widget.node` | verified | its node, at its draw |
| `plasma::Widget.connections` | verified | the click's connection |
| `plasma::Widget::Widget` | verified | the game's constructor |
| `plasma::Widget::Connection` | verified | a click's callback object |
| `plasma::Widget::Connection.enabled_only` | verified | 1 on a click connection |
| `IntMap::operator[]` | verified | the slot of the widget's event map |
| `std::map` | verified | the event map |
| `plasma::Node.widget` | verified | the widget a click goes to |
| `plasma::Node::setParent` | verified | puts a new widget under its parent |
| `plasma::D3D9Engine.fonts` | verified | the font engine |
| `plasma::D3D9Engine.world_view` | verified | the transform of the node that draws |
| `plasma::FontEngine::renderText` | verified | draws a line |
| `plasma::FontEngine::getFont` | verified | the menus' font, for its widths |
| `plasma::ScalableFont` | verified | a loaded font |
| `plasma::ScalableFont.base_size` | verified | the size its widths are in |
| `plasma::ScalableFont::measureText` | verified | a line's width |

A click is a connection in the widget's map under event 3, which `plasma::Widget::~Widget` operator deletes. A mod's widget
is a plain `plasma::Widget` with a copy of its vtable (slot 0 the deleting destructor, slot 1 draw).

## Title menu

Slice: later. Page: [ui](ui.md). Serves the `ui_title` primitive (`title_item_add`, `title_items_hide`); Cube.exe
only.

| Entry | Status | Use |
|---|---|---|
| `cube::StartMenuWidget` | verified | the title menu's widget |
| `cube::StartMenuWidget.hover` | verified | the row a click acts on |
| `cube::StartMenuWidget::drawEndSite` | verified | draws the added rows after the game's |
| `plasma::ScalableFont::drawText` | verified | draws a row |
| `plasma::Widget::getSize` | verified | the menu's width |
| `plasma::Widget::getCursor` | verified | the mouse in the menu's frame |
| `plasma::D3D9Engine.width` | verified | whether Exit fits |
| `plasma::D3D9Engine.height` | verified | whether Exit fits |
| `cube::title_label_start_game` | verified | blanked while the rows are hidden |
| `cube::title_label_options` | verified | blanked while the rows are hidden |
| `cube::title_label_exit` | verified | blanked when the loader draws Exit itself |
| `cube::GameController.quit_requested` | verified | what the loader's Exit row sets |

The `ui.title_update` and `ui.world_list_built` events take their sites
(`cube::GameController::startMenuShownSite`, `cube::GameController::updateWorldListEndSite`,
`cube::WorldPreviewWidget::draw`) without an entry here: an event is unavailable when its site does not resolve.

## Particles

Slice: later. Pages: [combat](combat.md), [world](world.md), [rendering](rendering.md). Serves the `particles` primitive
(`particle_spawn`); Cube.exe only. The effect is a `cube::ParticleData` pushed on the World step's output.

| Entry | Status | Use |
|---|---|---|
| `cube::World::update` | verified | the step the push runs after: its `step_out` argument is the output |
| `step_output_push_particle` | candidate | the game's list push for the output's particle list |
| `cube::ParticleData` | candidate | the effect: position, acceleration, colour, scale, count, type and spreading |
| `cube::StepOutput` | candidate | what a World step writes |
| `cube::StepOutput.particles` | candidate | the output's particle list, at +0x10 |

Gaps: what each particle type looks like and the units of `accel`, `scale` and `spreading` are not measured (the replay
`particle-types` does it); the Server.exe twin of the push is not mapped; the rest of the output's lists are listed in
`cube::StepOutput` without a verified layout.

## Particle steering

Pages: [combat](combat.md). Serves the `particle_steer` primitive, `Cube.exe`: `particle_spawn`'s 1.6 members, written into the
controller's live particles after each World step. A record's size is moved by a few units in the last place so that its
particles are known when the controller has made them.

| Entry | Status | Use |
|---|---|---|
| `cube::World::update` | verified | the live particles are steered after each step |
| `cube::game_controller` | verified | the way to the controller |
| `cube::GameController.particles` | verified | the list of live particles |
| `cube::Particle` | verified | age, position, velocity, size, block collision and lifetime |
| `std::list` | verified | the list's head |

## Sound

Pages: [audio](audio.md). Serves the `sound` primitive, `Cube.exe`: `sound_play` and `sound_play_game`.

| Entry | Status | Use |
|---|---|---|
| `cube::game_controller` | verified | the way to the controller |
| `cube::GameController.audio` | verified | the sound engine |
| `cube::GameController.sound_volume` | verified | the sound option, 0 to 100 |
| `cube::GameController.camera_position` | verified | where sounds are heard from |
| `play_sound` | verified | plays a game sound by id with its distance fade |
| `cube::XAudio2Engine::loadSound` | verified | the handle of a sound by file name |
| `cube::XAudio2Engine::play` | verified | plays a handle with a volume and a pitch |
| `std::string` | verified | the name the engine takes |
| `cube::LongVector3` | verified | positions in world units |

## Game options

Serves the `game_options` primitive, `Cube.exe`: `game_option_get`.

| Entry | Status | Use |
|---|---|---|
| `cube::game_controller` | verified | the way to the controller |
| `cube::GameController.sound_volume` | verified | the sound option |
| `cube::GameController.music_volume` | verified | the music option |

## Camera

Pages: [rendering](rendering.md). Serves the `camera` primitive, `Cube.exe`: `camera_get`.

| Entry | Status | Use |
|---|---|---|
| `cube::game_controller` | verified | the way to the controller |
| `cube::GameController.camera_position` | verified | the camera's place |
| `cube::GameController.camera_focus` | verified | the point it looks at |
| `cube::GameController.camera_rotation` | verified | pitch, roll and yaw in degrees |
| `cube::LongVector3` | verified | positions in world units |

## Lighting

Pages: [world](world.md). Serves the `lighting` primitive, `Cube.exe`: the event `render.lighting`.

| Entry | Status | Use |
|---|---|---|
| `cube::World::lighting` | verified | the sky and fog colours of a frame; its one caller is render |
| `cube::GameController::render` | verified | where a changed time is put back |
| `cube::World.time` | verified | read by render right after, for sun and stars |
| `cube::LongVector3` | verified | the camera position it is given |

## Particle events

Pages: [world](world.md). Serves the `particle_events` primitive, `Cube.exe`: the event `particle.push`.

| Entry | Status | Use |
|---|---|---|
| `step_output_push_particle` | verified | the one push of every effect |
| `cube::ParticleData` | verified | the record pushed |

## Daylight

Pages: [rendering](rendering.md). Serves the `daylight` primitive, `Cube.exe`: the member `daylight` of `render.lighting`.

| Entry | Status | Use |
|---|---|---|
| `cube::GameController::renderDaylightSite` | verified | render's daylight and the alpha of its frame colour are written there |
| `cube::World.time` | verified | the daylight a handler reads is computed from it, as render computed its own |

## Haze

Pages: [rendering](rendering.md). Serves the `haze` primitive, `Cube.exe`: the member `haze` of `render.lighting`.

| Entry | Status | Use |
|---|---|---|
| `cube::CubeShader::apply` | verified | shows where the world's pixel shader is held, whose code has the haze's number |
| `cube::GameController.shader` | verified | the object that holds it |

## Sun and stars

Pages: [rendering](rendering.md). Serves the `sun_and_stars` primitive, `Cube.exe`: the member `sun_and_stars` of
`render.lighting`.

| Entry | Status | Use |
|---|---|---|
| `cube::GameController::renderNightSkySite` | verified | from here the drawing's opacity is multiplied |
| `cube::GameController::renderSunEndSite` | verified | and here it stops |
| `cube::GameController.shader` | verified | the shader object, for its device |

## Cloud events

Pages: [rendering](rendering.md). Serves the `cloud_events` primitive, `Cube.exe`: the event `render.cloud`.

| Entry | Status | Use |
|---|---|---|
| `cube::GameController::renderCloudSite` | verified | each cloud's place, model and matrix; the draw call follows it |
| `Model::draw` | verified | the call that is pointed at the loader, which skips a cancelled cloud |
| `cube::GameController.mesh_radius` | verified | the distance at which the fog has hidden a cloud |

## Creature tint

Pages: [creatures](creatures.md), "Posing". Serves the `creature_tint` primitive, `Cube.exe`: `creature_set_tint`.

| Entry | Status | Use |
|---|---|---|
| `creature_draw_site` | verified | the draw's colour argument |
| `cube::Creature.id` | verified | which creature is drawn |

## Creature marker

Pages: [creatures](creatures.md), "Posing". Serves the `creature_marker` primitive, `Cube.exe`: `creature_marker_set`.

| Entry | Status | Use |
|---|---|---|
| `stun_mark_gate_site` | verified | draws the mark on a creature that is not stunned |
| `stun_mark_model_site` | verified | the mark's model |
| `ModelLoader::get` | verified | that model |
| `cube::Creature.data` | verified | the creature's data |
| `cube::CreatureData.stun_time` | verified | the mark's gate |

## Creature pose freeze

Pages: [creatures](creatures.md), "Posing". Serves the `creature_pose_freeze` primitive, `Cube.exe`: `creature_pose_freeze`.

| Entry | Status | Use |
|---|---|---|
| `draw_creature_join_site` | verified | the pose is held here |
| `cube::Creature.id` | verified | which creature is drawn |

## Creature copy

Pages: [creatures](creatures.md), "Posing". Serves the `creature_copy` primitive, `Cube.exe`: `creature_copy_set` and `creature_copy_remove`.

| Entry | Status | Use |
|---|---|---|
| `creature_draw_site` | verified | the draw's arguments |
| `draw_creature` | verified | called again for a copy |
| `cube::CubeShader::setOpacity` | verified | a see-through copy |
| `cube::Creature.data` | verified | the position |
| `cube::Creature.stealth` | verified | the see-through pass of a stealthed creature |
| `cube::CreatureData.current_mode` | verified | a copy's pose |
| `cube::CreatureData.body_yaw` | verified | a copy's turn |

## Creature parts

Pages: [creatures](creatures.md), "Posing". Serves the `creature_parts` primitive, `Cube.exe`: `creature_part_transform`.

| Entry | Status | Use |
|---|---|---|
| `cube::game_controller` | verified | the draw origin |
| `draw_creature` | verified | its record keeps the part matrices |
| `cube::Creature.data` | verified | position and look pitch |
| `cube::CreatureData.appearance` | verified | hand and weapon scale |

## World time

Pages: [world](world.md). Serves the `world_time` primitive, both builds: `world_time_get` and `world_time_set`.

| Entry | Status | Use |
|---|---|---|
| `cube::World.time` | verified | the time of day in milliseconds |
| `cube::World.joined` | verified | a joined client's time is the server's |

## Lights

Slice: later. Pages: [rendering](rendering.md). Serves the `lights` primitive (`light_spawn`, `light_set`, `light_remove`);
Cube.exe only. A light is a `cube::Light` pushed into the frame's light vector before the render sorts it.

| Entry | Status | Use |
|---|---|---|
| `light_sort_site` | verified | after the render's last light push, before the sort and the hand-out to the terrain: the vector at ESP+0xC8 |
| `light_vector_push` | verified | the vector's push_back, as the render's own pushes call it |
| `cube::Light` | verified | the record: position, radius, colour, the squared distance to the camera (the sort key) |

Gaps: the hand-out to the terrain regions and the shader upload are read from the code, not mapped as entries; the flash list
(GameController + 0x800740, the spell flashes) and its push are not mapped; a light pushed at `light_collect_site` lights the
models only.

## Creature flags

Slice: later (`add-dragon-boss` 3.2). Pages: [combat](combat.md). Serves the `creature_flags` primitive (`creature_set_flags`); Cube.exe
only. A flagged creature is unstoppable (applyHit's push, velocity reset, slow and stun are neutralised) or invulnerable (the hit's
damage is cut to 0), by mid hooks that edit registers and state (probe `hit-skip-sites`, `creature-flags`).

| Entry | Status | Use |
|---|---|---|
| `cube::World::hitPushSite` | verified | applyHit: the knockback is stored from XMM5-7; set them to the current extra_vel |
| `cube::World::hitVelocityResetSite` | verified | applyHit: the velocity is zeroed on a stunning hit; save it here |
| `cube::World::hitVelocityResetEndSite` | verified | applyHit: the join after the reset; write the saved velocity back |
| `cube::World::hitSlowSite` | verified | applyHit: the timer at Creature+0x130 is raised through ECX; set ECX to its value |
| `cube::World::hitStunSite` | verified | applyHit: stun_time is raised through ECX; set ECX to its value |
| `cube::World::hitListSite` | verified | hitCreature: the Hit about to be copied to the hit list (damage number) is at ESP+0xC4 |
| `cube::World::hitDamageSite` | verified | applyHit: the hit's damage is subtracted from hp (Hit at EBX, target in ESI) |

Gaps: the sleeping-wake stun write (0x595BCB) is left alone; `cube::Hit` is candidate (target_id at +8 and damage at +0x10 are the
fields used); the Server.exe twins of the five effect sites are not mapped (6.1).

The `creature_no_despawn` primitive (`KY_CREATURE_NO_DESPAWN`, both builds) is a field write, no hook:

| Entry | Status | Use |
|---|---|---|
| `cube::Creature.despawn_distance` | verified | raised so the World step keeps the creature however far the players are |

## Riding

Slice: `add-dragon-pet` 7.3 (design D12 and D15 to D17). Pages: [input](input.md), [world](world.md), [ai](ai.md), [combat](combat.md). Five primitives, each its own so a
candidate entry blocks only its own function: `pet_ride` (`pet_ride_rule`), `creature_stamina` (`creature_stamina_get`, `creature_stamina_set`), `creature_flying`, `creature_disarmed` and `creature_unseen` (the
three bits of `creature_set_flags`). Cube.exe only for now (`targetScanSite` and `creature_map_erase` have Server.exe twins: 8.1).

| Entry | Status | Use |
|---|---|---|
| `is_pet_race` | verified | the game's ride test (the prompt, the riding step, the tooltip's Ridable line): detoured, the game's yes stands and a mod's rule may add one. A mid hook on its two call sites (`ridePromptSite`, `rideIsPetCallSite`) is refused by the hook framework: a displaced call is a relative transfer (replay `pet-ride-rule-0720`, run 1) |
| `cube::CreatureData.hostile_type` | verified | the local player's companion of a race: a pet is type 5 |
| `cube::CreatureData.parent_owner` | verified | the pet's owner: the player |
| `cube::CreatureData.entity_type` | verified | the race |
| `cube::World.local_player` | verified | the player |
| `cube::CreatureData.velocity` | verified | the flying creature's vertical velocity, kept over the gravity step |
| `cube::Creature.stamina` | verified | +0x1194, the player's stamina bar (climbing, gliding, swimming, the dodge), read and written |
| `cube::World::gravityStartSite` | verified | before every path of the step's gravity: [EBP-0x2B14] the creature; its vertical velocity is saved here |
| `cube::World::gravityEndSite` | verified | after the gravity: the saved velocity is written back and `fall_start_height` set to the height |
| `cube::Creature.fall_start_height` | verified | +0x13BC, the height the landing damage is measured from |
| `cube::GameController::attackInputSite` | verified | the attacks block's build-mode test: the byte is set here for a disarmed player |
| `cube::GameController::attackBlockEndSite` | verified | where every path out of the block arrives: the byte is put back |
| `cube::GameController.build_mode` | verified | +0x800704: nonzero skips the attacks block |
| `cube::CombatBehavior::targetScanSite` | verified | the first-target scan: XMM2 := a squared distance no scan accepts for an unseen creature |
| `cube::World::worldStepSite` | verified | the World step: the erase pass for every unseen creature |
| `creature_map_erase` | verified | the game's `std::map` erase, called with the threat map and the node |
| `cube::Creature.threat` | verified | the threat map walked for the node of each unseen id |

Gaps: the four flag primitives stay unavailable until the table is raised (7.3 handoff); `useItem`, the dodge and the glider key are not covered by `disarmed`.

## Creature kinds

Page: [creatures](creatures.md), "Type numbers above 155". The `creature_kinds` primitive: a
mod's `[[creature_kind]]` gets a type number from 156 to 255, which the game stores, saves and replicates as any type and reads as its
default. `creature_spawn` builds one with Spawn's recipe; the detours below answer for the traits a kind takes from a vanilla race
(`like`) and for its name. They are installed only when a mod registers a kind.

| Entry | Status | Use |
|---|---|---|
| `creature_appearance_for_type` | verified | a number above 155 falls through the switch: no part models (probe `creature-race-above-155-0720`) |
| `cube::CreatureData.entity_type` | verified | the kind's number |
| `cube::CreatureData.appearance` | verified | left as the constructor made it |
| `cube::AppearanceData.scale` | verified | the hit box, from the kind's `size` |
| `cube::AppearanceData.flags` | verified | with `like`, that type's combat bits (0x38), read from a look built aside with `creature_appearance_for_type` |
| `cube::CreatureData.name` | verified | the plate, from the kind's `name` |
| `is_giant_creature` | verified | the boss rule: asked for a blank creature of the `like` type |
| `is_pet_race` | verified | ridable as the `like` type is (the detour of Riding, which Server.exe gets for this) |
| `cube::World::initCompanionEndSite` | verified | a companion the game rebuilt from its item: the box and a missing name written again (the hook is the pets') |
| `rider_offset` | verified | the rider's seat as on the `like` type |
| `cube::World::creatureKey` | verified | the name in the companion bar and "Pet: ": a `std::wstring` returned through its first argument |
| `operator_new` | verified | the block of a name too long for the string's own 7 characters; the game frees it |
| `std::wstring` | verified | its layout |

The server sends its numbers to each player as the loader's own channel message `kyubu:creature_kinds`, on the connection's first send pass.

## Creature bodies

Slice: later (`add-dragon-boss` 3.3). Pages: [creatures](creatures.md), [rendering](rendering.md). Serves the `creature_body` primitive
(`body_define`, `creature_body_*`); Cube.exe only. A body of model pieces on a rig is drawn in place of a creature's own parts: the hide
mask argument of `draw_creature` is set at `creature_draw_site`, each piece is drawn at `draw_creature_end_site` with `setColour`,
`setMatrices` and `Model::draw` (probe `model-part-draw`), and the pieces are burst at `creature_death_burst_site` with `createParticles`
(probe `death-burst-call`). The probe
`creature-body` is the check of the whole.

| Entry | Status | Use |
|---|---|---|
| `creature_draw_site` | verified | render: before draw_creature; ESI the creature, the hide mask at [ESP+0x20] is set to all ones |
| `draw_creature_end_site` | verified | the exit of draw_creature: EDI the draw record (+0 the creature), EBP the frame (shader, view, projection, colour) |
| `creature_death_burst_site` | verified | render: a creature with hp <= 0; the pieces are burst here and the draw flag at +0x1D10 cleared |
| `Model::draw` | verified | draws one model with the matrices set before |
| `cube::CubeShader::setColour` | verified | the colour of a draw |
| `cube::CubeShader::setMatrices` | verified | world, view and projection of a draw (verified by probes model-part-draw and creature-body) |
| `cube::GameController::createParticles` | verified | the death burst of a model at a matrix |

Gaps: `creature_draw_site_b` and `_c` (the stealth passes) are hooked when they resolve; they are candidates not reached in a probe yet.

## Terrain

Slice: `add-skills-unleashed-multiplayer` 10.1 (design D9). Pages: [world](world.md). Serves the `terrain` primitive (`world_block`) on
both builds. The loader walks the path that `cube::World::getRegion`, `cube::World::getZone` and `cube::World::getField` take
(Cube.exe 0x434A90, 0x434D10, 0x4347A0; Server.exe 0x406210, 0x406290, 0x406100, the same code) and applies the block rules of
`cube::World::getBlock` (Cube.exe 0x42F860, Server.exe 0x406050). The zone thread puts a zone into its region slot only once it is
built, and clears a zone's or a region's slot under `cube::World.lock` before it deletes it; `world_block` reads under that lock.

| Entry | Status | Use |
|---|---|---|
| `cube::World.regions` | verified | the region slots, index x * 1024 + y (region x, y = zone x, y / 64) |
| `cube::Region` | verified | 0x15A28 bytes (operator new on both builds) |
| `cube::Region.zones` | verified | the zone slots, index (zone x % 64) * 64 + zone y % 64 (zone x, y = block x, y / 256) |
| `cube::Zone.fields` | verified | the 256 by 256 columns, index (y % 256) * 256 + x % 256 |
| `cube::Field` | verified | one column, 0x20 bytes |
| `cube::Field.base_z` | verified | the z of the first block |
| `cube::Field.blocks` | verified | the blocks from base_z up |
| `cube::Field.size` | verified | how many blocks |
| `cube::Block` | verified | 4 bytes: colour, then the type byte |
| `cube::Block.type` | verified | the kind in bits 0 to 4; bit 6 inside a building |

Gaps: `cube::Zone` itself is candidate (only the level fields and `fields` are mapped); the zone thread's writes to a built zone
(block changes) are not traced, and the game's own World step reads the same columns without more locking.

## Hit defense

Pages: [combat](combat.md). Serves the `hit_defense` primitive (the `combat.hit_defense` event and `creature_hit`'s
`KY_HIT_IGNORE_DEFENSE`) on both builds. `cube::World::hitCreature` takes the target's armor (resistance for a magic hit),
times a factor from the attacker's piercing, off the damage at one subtraction, reached only by a hit with an attacker.

| Entry | Kind | Use |
|---|---|---|
| `cube::World::hitDefenseSite` | site | XMM0 the damage, XMM1 what is taken off (writable) |
| `cube::Creature.id` | field | the ids in the payload |

## Hit events

Pages: [combat](combat.md). Serves the `hit_events` primitive (`combat.hit` and `combat.hit_applied`) on both builds. The
finished `cube::Hit` is copied into the step output's list (the damage numbers) at `cube::World::hitListSite` and passed to
`cube::World::applyHit`.

| Entry | Kind | Use |
|---|---|---|
| `cube::World::hitListSite` | site | the Hit at ESP+0xC4 before the copy: damage and stun writable |
| `cube::World::applyHit` | detour | every hit a World applies |
| `cube::Hit` | type | the layout |
| `cube::Hit.entity_id` | field | the attacker's id |
| `cube::Hit.target_id` | field | the target's id |
| `cube::Hit.damage` | field | read and written |
| `cube::Hit.stun_duration` | field | read and written |

## Received hits

Pages: [combat](combat.md). Serves the `hit_received` primitive on Cube.exe: `combat.hit_applied` for a joined client's own
player, whose hits the server forwards and `cube::GameController::update` applies without `applyHit`.

| Entry | Kind | Use |
|---|---|---|
| `cube::GameController::receivedHitSite` | site | once per hit on the local player, ESI the cube::Hit |
| `cube::Hit` | type | the layout |

## World step

Slice: `add-skills-unleashed-multiplayer` 10.2 (design D11). Pages: [world](world.md), [combat](combat.md). Serves the `world_step`
primitive (the `sim.world_step` event and `creature_hit`) on both builds. `cube::World::worldStepSite` (Cube.exe 0x60CEAA, Server.exe
0x532C6A) is where both paths of the step's received-hits test join, once per `cube::World::update`; its frame, the same on both
builds, holds the World, the step output and the step's set of changed zones, the two pointers that `cube::World::hitCreature` and
`cube::World::applyHit` take last. `hitCreature` takes a stun chance, not a time (a stun it gives is the target's own maximum, and
only 3 s after the last one), so `creature_hit` passes chance 0 and writes the stun and the direction into the `cube::Hit` at
`cube::World::hitListSite`, for its own call only.

| Entry | Status | Use |
|---|---|---|
| `cube::World::worldStepSite` | verified | the World at [EBP-0x2B18], the output at [EBP-0x2B28], the zone set at EBP-0x2BE8, dt at [EBP+8] |
| `cube::World::hitCreature` | verified | 14 stack arguments (prototype in the mapping); returns false for a void, dodged or blocked hit |
| `cube::World::hitListSite` | verified | the Hit at ESP+0xC4, before it is pushed and applied (Server.exe raised in 10.2) |
| `cube::Hit` | verified | 0x48 bytes |
| `cube::Hit.stun_duration` | verified | the stun, ms |
| `cube::Hit.hit_dir` | verified | the direction, the knockback applyHit gives |

Gaps: the dodge, block and mana-shield paths of `hitCreature` push their own Hit without the list site, so they keep the game's
stun (none) and direction; `creature_hit` gives no crit, no powered hit and no ability id (the ambush poison).

## Creature root

Slice: `add-skills-unleashed-multiplayer` 10.3 (design D12). Pages: [world](world.md), [ai](ai.md). Serves `creature_root`
(`KY_CREATURE_ROOTED`) on both builds. Two sites of `cube::World::update`'s creature loop, at the same frame offsets on both:
`cube::World::aiTickSite` (Cube.exe 0x611B0A, Server.exe 0x5378CA), right after the behaviour timer grows by dt, where the 32 ms
test and the behaviour's update follow (the server copy and computer creatures only); and `cube::World::moveStepSite` (Cube.exe
0x61B3E9, Server.exe 0x5411A9), after the step is dt times velocity plus knockback plus the push of overlapping creatures, before it
is split into parts of a block. A rooted creature gets its behaviour timer and mode set to 0 at the first, and its step cut to a fall
and its acceleration, x and y velocity and knockback zeroed at the second.

| Entry | Status | Use |
|---|---|---|
| `cube::World::aiTickSite` | verified | the creature at [EBP-0x2B14] (and EAX) |
| `cube::World::moveStepSite` | verified | the creature at [EBP-0x2B14], the step (3 floats, blocks) at EBP-0x1C |
| `cube::Creature.behavior_time` | verified | ms since the behaviour ran; below 32 it is not run |
| `cube::CreatureData.velocity` | verified | x and y zeroed, z kept when it falls |
| `cube::CreatureData.current_mode` | verified | held at 0 (none) |
| `cube::CreatureData.mode_start_time` | verified | held at 0 |
| `cube::CreatureData.accel` | verified | the walk push; dt times it is added to the velocity |
| `cube::CreatureData.extra_vel` | verified | the knockback, added to the step |

Gaps: followPath still turns a rooted creature (it is not moved); a rooted player is only held in place (players skip the AI tick).

## Creature state

Slice: `add-skills-unleashed-multiplayer` 10.3 (design D12). Serves `creature_state_get` and `creature_state_set` on both builds:
the fields by their mapped offsets.

| Entry | Status | Use |
|---|---|---|
| `cube::CreatureData.pos` | verified | position, units |
| `cube::CreatureData.velocity` | verified | blocks per second |
| `cube::CreatureData.extra_vel` | verified | the knockback |
| `cube::CreatureData.current_mode` | verified | the mode |
| `cube::CreatureData.mode_start_time` | verified | ms in the mode |
| `cube::CreatureData.stun_time` | verified | the stun left |
| `cube::CreatureData.slowed_time` | verified | the slow left |
| `cube::CreatureData.charged_mp` | verified | the charge |
| `cube::CreatureData.ray_hit` | verified | the aim |
| `cube::CreatureData.appearance` | verified | where the appearance starts |
| `cube::AppearanceData.scale` | verified | the box, blocks (the feet: pos z - box z / 2); the struct itself is a candidate |

## Creature detail

Serves the `creature_detail` primitive, both builds: the members `creature_get` appended in 1.6 (`max_hp`,
`hp_multiplier`, `xp`, `owner_id`, `pet_id`), the appended members of the creature state (`hp`, `accel`, `mp`,
`roll_ms`, `riding_stamina`, `contact`, `moves`, `hit_flash`, `stealth`, `body_roll`) and `creature_hp_multiplier_set`.

| Entry | Status | Use |
|---|---|---|
| `cube::CreatureData.hp` | verified | the health |
| `cube::CreatureData.accel` | verified | the push the creature moves with |
| `cube::CreatureData.mp` | verified | the mana |
| `cube::CreatureData.roll_time` | verified | the dodge roll's time left |
| `cube::CreatureData.max_hp_multiplier` | verified | the factor of the maximum health |
| `cube::CreatureData.current_xp` | verified | the experience towards the next level |
| `cube::CreatureData.parent_owner` | verified | the owner's id |
| `cube::Creature.riding_stamina` | verified | the drops under a pet |
| `cube::Creature::maxHp` | verified | the maximum health, called on the creature |
| `cube::Creature.pet_id` | verified | the pet's id |
| `cube::CreatureData.physics_flags` | verified | ground, water and wall |
| `cube::CreatureData.flags` | verified | the climb and glider toggles |
| `cube::CreatureData.body_roll` | verified | the body's lean |
| `cube::Creature.hit_flash` | verified | the white blink of a hit |
| `cube::Creature.stealth` | verified | the game's stealth |

## Creature threat

Serves the `creature_threat` primitive, both builds: `creature_threat_list`, `creature_threats_on`,
`creature_threat_set`, `creature_threat_erase`. The map is a `std::map<uint64, float>` (node +0x10 key, +0x18 value),
the same node layout as the World's creature map, whose insert and erase it takes.

| Entry | Status | Use |
|---|---|---|
| `cube::Creature.threat` | verified | the map, read by walking it |
| `creature_map_slot` | verified | the game's `operator[]`: adds an entry that is missing |
| `creature_map_erase` | verified | the game's erase of one node |

## Creature name

Serves the `creature_name` primitive, both builds: `creature_name_get`, `creature_name_set`.

| Entry | Status | Use |
|---|---|---|
| `cube::CreatureData.name` | verified | 16 bytes, not terminated when full |

## Creature stats

Serves the `creature_stats` primitive, both builds: `creature_stats_get`. The riding speed is read on `Cube.exe` only.

| Entry | Status | Use |
|---|---|---|
| `creature_damage` | verified | the damage stat |
| `cube::Creature::armor` | verified | taken off a physical hit |
| `cube::Creature::resistance` | verified | taken off a magic hit |
| `cube::CreatureData.skills` | verified | the Pet Riding points |
| `riding_speed` | verified | their speed factor |

## Creature enmity

Serves the `creature_enemy` primitive, both builds: `creature_is_enemy`.

| Entry | Status | Use |
|---|---|---|
| `creatures_are_enemies` | verified | the combat AI's test of two creatures |

## Creature experience

Serves the `creature_xp` primitive, both builds: `creature_xp_add`.

| Entry | Status | Use |
|---|---|---|
| `cube::CreatureData.current_xp` | verified | where the experience is added |
| `cube::CreatureData.level` | verified | a creature without a level takes none |
| `creature_level_up` | verified | the game's level-up loop |

## Creature maximum health rule

Serves the `creature_max_hp` primitive, both builds: `creature_max_hp_rule`.

| Entry | Status | Use |
|---|---|---|
| `cube::Creature::maxHp` | verified | detoured: the rules scale its result |

## Name tag rule

Serves the `creature_name_tag` primitive, `Cube.exe`: `creature_name_tag_rule`.

| Entry | Status | Use |
|---|---|---|
| `cube::GameController::lookAtNameSite` | verified | where the kind line of the looked-at creature's tag is written |

## Network transport

Slice: `add-skills-unleashed-multiplayer` 10.4 (design D10). Pages: [network](network.md). Serves `net_transport`: `kyubu.channel`
between `Server.exe` and a joined `Cube.exe`, as one Kyubu packet (id 0x4B594255, then `u32 length, u16 name length, name,
payload`) on the game's own connection. Each receive loop ends every case of its packet switch, and its default, at one loop test;
the loader reads its own packet there, on that thread, and queues it for the next frame or tick. Each connection's send thread
writes the queued packets once per pass, after its 20 ms pacing, when all of the pass's game packets are out, so a Kyubu packet
never splits a game packet. Only while the join gate is in force (D4): a peer without the same gate mods never joins.

| Entry | Status | Use |
|---|---|---|
| `Net::clientReceiveNextSite` | verified | the packet id at [EBP-0x1220], the disconnected byte at [EBP-0x11D1], [EBX] the controller |
| `Net::clientSendPassSite` | verified | [EDI] the controller, the failed byte at [EBP-0x2425] |
| `cube::GameController.socket` | verified | the joined game's socket |
| `Net::connectionReceiveNextSite` | verified | the packet id at [EBP-0x13C8], the disconnected byte at [EBP-0x13A5], EDI the closure (+4 the connections, +8 the slot) |
| `connection_send_pass_site` | verified | EBX the closure, the same layout |
| `cube::Connection` | verified | 0xB0 bytes, one per joined client |
| `cube::Connection.socket` | verified | the client's socket |
| `cube::Connection.creature_id` | verified | the player's creature id; the channel connection id is this + 1 |

Gaps: a send queued on a joined client waits for the next send pass (up to 20 ms); two joined clients (the fan-out to more than
one) are not replayed.

## Player shots

Slice: `add-skills-unleashed-multiplayer` 10.9 (design D16). Pages: [network](network.md), [combat](combat.md). Serves `player_shots`
on Server.exe only: `shot_take` and `projectile_push`. A joined client sends each projectile it shoots as packet 9; case 9 of
`connection_receive_loop` queues it on `cube::Server`'s list, which the main loop hands to the broadcast after `cube::World::update`,
so the server's World never flies it. The loader copies each packet at `Net::receiveProjectileSite` (the connection's thread, the
World lock held, before the game's push) and leaves the game's packet alone, so the relay is unchanged. A mod may push a projectile
of its own into `cube::World.projectiles` inside a World step, with the game's own push; the World's projectile step then flies it,
stops it on the server's blocks and makes its hits (replays `server-sniper-0720` run 6 and `projectile-hit-client-0720` run 7).

| Entry | Status | Use |
|---|---|---|
| `Net::receiveProjectileSite` | verified | the projectile at EBP-0x110, EDI the closure (+4 the connections, +8 the slot); raised in 10.9 |
| `std_list_projectile_push_back` | verified | thiscall (list, projectile): one 0x78-byte node; added in 10.9 |
| `cube::Projectile` | verified | 0x70 bytes, the packet and the list's element |
| `cube::World.projectiles` | verified | the World's list at +0x14 |
| `cube::Connection.creature_id` | verified | the sender: the channel connection id is this + 1 |

Gaps: Cube.exe has no twin (a client's own shots are its World's already). Packets are kept from a mod's first take on, at most 256.

## Server hits

Slice: `add-skills-unleashed-multiplayer`, after task 8.7. Pages: [combat](combat.md). Serves `server_hits` on Server.exe only: no
API function, a fix that is on whenever the entries verify. `cube::World::hitCreature` pushes its Hit on the step output's list at
`cube::World::hitListSite`, then, on a World that is not a client's, calls `cube::World::applyHit` on it; the server's World has no
local player, so for a player target applyHit only pushes the Hit again (`cube::World::hitForwardSite`). The client takes both copies
from its hp, so a joined player lost twice the damage (replay `server-guardian-0720`, run 5). The loader notes the Hit's address at
the list site and its applyHit detour returns early for that Hit when the target is a player.

| Entry | Status | Use |
|---|---|---|
| `cube::World::hitListSite` | verified | the Hit at ESP+0xC4, before hitCreature pushes it and applies it |
| `cube::World::applyHit` | verified | thiscall (hit, step output, changed zones), `ret 0xC`; prototype added for this |
| `cube::Hit` | verified | 0x48 bytes |
| `cube::Hit.target_id` | verified | the target's creature id, looked up in the World's map |
| `cube::Creature.data` | verified | the creature's data |
| `cube::CreatureData.hostile_type` | verified | 0 for a player, the test applyHit makes |

Gaps: hitCreature's miss, block and dodge paths push and apply their own Hit without the list site, so those copies still go twice;
hits made outside hitCreature are not checked. Cube.exe has no twin (its World applies a hit on its own player once).

## World generation

Slice: `add-structure-generation` 5.1 to 5.3 (design D2, D3, D7). Pages: [world](world.md), "World generation". Serves the `worldgen`
primitive on both builds: the `worldgen.zone` event from a mid hook at `cube::World::zoneGeneratedSite` (Cube.exe 0x5EDD69,
ESI the World, EDI the new Zone), and the block calls inside it (`worldgen_block_get`, `worldgen_block_set`, `worldgen_fill`,
`worldgen_stamp`). The new Zone is not yet in its region slot, so only the zone thread sees it: the block calls read its columns
directly and write through `cube::World::setBlock` (Cube.exe 0x44E7A0, Server.exe 0x41FF00) with the zone given, without
`cube::World.lock` (nobody holds it at the site, probe `worldgen-event-0720`). Writes outside the zone's 256 by 256 columns are
refused by the loader before the game is called.

| Entry | Status | Use |
|---|---|---|
| `cube::World::zoneGeneratedSite` | verified | the event's site, after the game's generators and before the saved state |
| `cube::Zone.zone_x` | verified | the zone's x (block x / 256) |
| `cube::Zone.zone_y` | verified | the zone's y |
| `cube::World.seed` | verified | the world's seed, in the payload |
| `cube::World::setBlock` | verified | the block write, with the zone given |
| `cube::Zone.fields` | verified | the zone's columns, for the block read |
| `cube::Field` | verified | one column |
| `cube::Field.base_z` | verified | the z of the first block |
| `cube::Field.blocks` | verified | the blocks from base_z up |
| `cube::Field.size` | verified | how many blocks |
| `cube::Block` | verified | 4 bytes: colour, then the type byte |
| `cube::Block.type` | verified | the kind in bits 0 to 4; bit 6 inside a building |

Gaps: `cube::Field::setBlock` (what setBlock calls) stays candidate; its growth rules (rock below a lowered base, water at z 0 and
below) are read from the disassembly, not probed one by one.

Objects, lights and spawns (5.3): two more primitives in this section, `worldgen_objects` (`worldgen_object_add`,
`worldgen_light_add`) and `worldgen_spawns` (`worldgen_spawn_add`), so the block calls stay on whatever their entries' state. Raised to verified on 2026-11-15 (the user's yes to 5.3's table). An object is built by the game's constructor `cube::ZoneObject::ZoneObject` (Cube.exe 0x58EAA0, Server.exe 0x4C84B0; its
inventory owns no memory) and copied in by `ZoneObjectVector::push_back`; a light is a `cube::Plant` copied in by
`PlantList::push_back`. A spawn is `operator_new` plus `cube::Spawn::Spawn`, dressed by `creature_appearance_for_type` and
`spawn_equipment` as generateZone's last spawn loop does (Cube.exe 0x5ED32F and 0x5ED34F, Server.exe 0x52110F and 0x52112F),
appended by `IntVector::push_back`, moved to index `base_spawn_count` (before the mission population that
refreshZonePopulation adds) and the count raised. Its id is the game's rule ((zone_y << 16) + zone_x) << 8 + index (0x5C0120),
the index counted down from 255.

| Entry | Status | Use |
|---|---|---|
| `cube::Zone.objects` | verified | the zone's object vector |
| `cube::Zone.plants` | verified | the zone's plant list (lights) |
| `cube::ZoneObject::ZoneObject` | verified | an object's constructor |
| `ZoneObjectVector::push_back` | verified | copies the object into the vector (verified on Server.exe) |
| `cube::ZoneObject` | verified | 0x188 bytes |
| `cube::ZoneObject.type` | verified | the object type |
| `cube::ZoneObject.pos` | verified | the footprint's middle, at its bottom |
| `cube::ZoneObject.rotation` | verified | quarter turns |
| `cube::ZoneObject.size` | verified | the box before the turn |
| `cube::ZoneObject.state` | verified | the state byte the saved state restores |
| `PlantList::push_back` | verified | copies the plant into the list (verified on Server.exe) |
| `operator_delete` | verified | frees the nodes `worldgen_plants_remove` unlinks |
| `cube::Plant` | verified | 0x40 bytes |
| `cube::Plant.type` | verified | the model |
| `cube::Plant.pos` | verified | where it stands |
| `cube::Plant.scale` | verified | blocks per voxel |
| `cube::Plant.rotation` | verified | degrees |
| `cube::Plant.color` | verified | the light's colour |
| `cube::Plant.flags` | verified | lit, support, sway |
| `cube::Zone.spawns` | verified | the zone's spawn pointers |
| `cube::Zone.base_spawn_count` | verified | where the mission population starts |
| `operator_new` | verified | the spawn's memory (the game deletes it) |
| `cube::Spawn::Spawn` | verified | the spawn's constructor |
| `IntVector::push_back` | verified | appends the spawn's pointer |
| `creature_appearance_for_type` | verified | the appearance from the entity type (verified on Cube.exe) |
| `spawn_equipment` | verified | the worn items at the spawn's level |
| `cube::Spawn` | verified | 0x10F0 bytes |
| `cube::Spawn.spawn_radius` | verified | how near a player must come |
| `cube::Spawn.pos` | verified | where the creature appears |
| `cube::Spawn.hostile_type` | verified | the hostile type |
| `cube::Spawn.entity_type` | verified | the race |
| `cube::Spawn.level` | verified | the level |
| `cube::Spawn.creature_id` | verified | the id of the creature made from it |
| `cube::Spawn.rotation` | verified | facing |
| `cube::Spawn.power_base` | verified | the "+N" |
| `cube::Spawn.appearance` | verified | the appearance the creature gets |
| `cube::AppearanceData.flags` | verified | elite, dungeon monster |

Chest loot: the primitive `worldgen_loot` (`worldgen_chest_stock`), Cube.exe only. It fills the
`cube::Inventory` that `cube::ZoneObject::ZoneObject` builds 0x48 into the object (Cube.exe 0x58EAA0: `lea ecx,[esi+0x48]`
before the inventory's constructor) and sets the state to 2. Not yet checked in the game.

| Entry | Needed state | Used for |
|---|---|---|
| `cube::Zone.objects` | verified | the zone's objects, to find the chest by its index |
| `cube::ZoneObject.type` | verified | 10 is a chest |
| `cube::ZoneObject.state` | verified | 2: stocked |
| `item_generate` | verified | one random item at a level and rarity |
| `item_generate_alt` | verified | its twin; the game picks one of the two by a coin flip |
| `inventory_add` | verified | puts the item into the chest's bags (verified on Cube.exe) |

Terrain queries (5.4): two more primitives, `worldgen_terrain` (`worldgen_ground_height`) and `worldgen_site` (`worldgen_site`).
The ground is read from the zone's columns (the `worldgen` entries, listed again under `worldgen_terrain`), or with
`KY_GROUND_TERRAIN` from `cube::World::terrainHeight` (Cube.exe 0x5C5E20, Server.exe 0x4F9B70) with no zone, floor(height) + 1, for
a column whose region slot in `cube::World.regions` is filled. The site is the zone's map cell in `cube::Region.cells` and the
scenery record of its 8 by 8 square in `cube::Region.records` (`place_category_id`: 1 and 5 start generateHouse).

| Entry | Status | Use |
|---|---|---|
| `cube::World::terrainHeight` | verified | `worldgen_terrain`: the terrain height from the seed, zone null |
| `cube::World.regions` | verified | both: whether the column's (or the zone's) region is loaded |
| `cube::Region.cells` | verified | `worldgen_site`: the zone's map cell |
| `cube::RegionCell.kind` | verified | 3 dungeon, 5 palace |
| `cube::RegionCell.style` | verified | the dungeon's kind |
| `cube::RegionCell.level` | verified | the zone's level |
| `cube::RegionCell.rarity` | verified | the "+N" |
| `cube::Region.records` | verified | `worldgen_site`: the 8 by 8 scenery records |
| `cube::MissionData.place_category_id` | verified | the record's kind: 1 settlement, 5 ruins |

Raised to verified on 2026-11-15 (the user's yes to 5.4's table): `cube::Region.records` and `place_category_id`, read by generateZone
0x5E4AAB and 0x5E965B and by probes `worldgen-site-0720` and `worldgen-ground-0720`.

Vanilla dungeon slots (5.7): the `structures` primitive also detours `cube::World::generateDungeon` when a structure with placement
`vanilla_dungeon` is loaded, and returns without calling the game for a claimed kind-3 site (large 0). It reads the cell's style,
level and +N for the claim's filters and the spawns. Probe `worldgen-claim-0720`.

| Entry | Status | Use |
|---|---|---|
| `cube::World::generateDungeon` | verified | `structures`: the detour that skips a claimed site's dungeon |

Site titles (6.5): the `structure_titles` primitive (Cube.exe only) detours `cube::Speech::regionName`. The game names a dungeon by
its area's record, not its zone cell (`cube::Speech::cellName` returns nothing for a dungeon cell): a kind-14 record centred on the
dungeon zone, with the cell's style and level and a seed of its own for the name. regionName builds that name for the place banner
(0x4E53FE) and the world map's area labels (0x4CAC22, the map's copies of the records). For a record whose site a structure with
`placement.title` claims (decided from the record alone: the map names areas of regions that are not loaded), the loader assigns
the title over the game's text, its '@' replaced by `cube::World::randomName` of the record's seed (race -1). Probes
`structure-title-calls-0720` (the calls and the record's fields) and `structure-title-0720` (the detour). Raised to verified on
2026-11-15 at the user's yes to the table.

| Entry | Status | Use |
|---|---|---|
| `cube::Speech::regionName` | verified | `structure_titles`: the detour that puts a claimed site's title in its name |
| `cube::World::randomName` | verified | the "@" of the title, from the record's seed |
| `wstring_assign_cstr` | verified | writes the title into the label |
| `std::wstring` | verified | the label and the random name |
| `cube::World.seed` | verified | the claim's world seed |
| `cube::MissionData.origin_x` | verified | the record's centre: the dungeon zone |
| `cube::MissionData.origin_y` | verified | the record's centre: the dungeon zone |
| `cube::MissionData.place_category_id` | verified | only kind 14 (a dungeon's area) is titled |
| `cube::MissionData.style` | verified | the dungeon's style: the claim's filter |
| `cube::MissionData.seed` | verified | the random name's seed |
| `cube::MissionData.area_level` | verified | the dungeon's level: the claim's filter |

Site areas (add-dragon-den 4.12): the `structure_areas` primitive detours `region_generate` on both exes when a `vanilla_dungeon`
structure is loaded. A dungeon's area is its kind-14 record, round, radius 150 (`cube::MissionData.size`), centred on the dungeon
zone. The area's quest is the game's: the server starts it when a player comes inside the circle, and the client shows its tag while
the record's influence (1 - d^2/r^2)^2 is above 0.1, out to 0.827 r. After the game has made a region, the loader widens the record of
each site a structure claims (the claim from the zone's own cell, as generateDungeon's detour decides it) to `placement.area` / 0.827,
at most 640 (the record's centre lies at least that far inside its 8 x 8-zone square), so the whole structure is inside the quest's
area. The zone thread makes a region before its zones, so its zones, wild groups and quests see the wider area from the start.

| Entry | Status | Use |
|---|---|---|
| `region_generate` | verified | `structure_areas`: the detour, after which the region's claimed records are widened |
| `cube::World.seed` | verified | the claim's world seed |
| `cube::World.regions` | verified | the region just made |
| `cube::Region.cells` | verified | the dungeon zone's cell: the claim |
| `cube::RegionCell.kind` | verified | kind 3 only (the palace, 5, is never claimed) |
| `cube::RegionCell.style` | verified | the claim's filter |
| `cube::RegionCell.level` | verified | the claim's filter |
| `cube::Region.records` | verified | the region's 8 by 8 area records |
| `cube::MissionData.origin_x` | verified | the record's centre: the dungeon zone |
| `cube::MissionData.origin_y` | verified | the record's centre: the dungeon zone |
| `cube::MissionData.place_category_id` | verified | only kind 14 (a dungeon's area) |
| `cube::MissionData.size` | verified | the area's radius, widened |

Site names in sentences (add-dragon-den 4.13): the `structure_scenery` primitive (Cube.exe only) detours `cube::World::addScenery`.
A sentence that names a place does not call regionName: the quest tag's objective (the call at 0x4781A5, "Defeat the ruler in the
...") and a villager's talk about a place (0x4E4C96) each put the forms of the record's name entry into the sentence's variables,
`cube::SpeechContext.variables`, as '@scenery_<form>', an '@' in a form replaced by the record's random name. After it, for a record
whose site a structure with `placement.title` claims, the loader walks that std::map and assigns the title over each '@scenery_'
form that holds the random name; forms without the name (no '@' in the dictionary) stay. Probe `dragon-den-quest-name-0720`.

| Entry | Status | Use |
|---|---|---|
| `cube::World::addScenery` | verified | `structure_scenery`: the detour, after which the sentence's site forms get the title |
| `cube::SpeechContext.variables` | verified | the sentence's variables, a std::map of wstring to wstring |
| `std::tree_node` | verified | the walk of that map |
| `cube::World::randomName` | verified | the site's random name: which forms hold it, and the title's "@" |
| `wstring_assign_cstr` | verified | writes the title into a form |
| `std::wstring` | verified | the variables' keys and values |
| `cube::World.seed` | verified | the claim's world seed |
| `cube::MissionData.origin_x` | verified | the record's centre: the dungeon zone |
| `cube::MissionData.origin_y` | verified | the record's centre: the dungeon zone |
| `cube::MissionData.place_category_id` | verified | only kind 14 (a dungeon's area) |
| `cube::MissionData.style` | verified | the claim's filter |
| `cube::MissionData.seed` | verified | the random name's seed |
| `cube::MissionData.area_level` | verified | the claim's filter |

## World travel

Slice: later. Pages: [travel](travel.md), [world](world.md).

| Entry | Status | Use |
|---|---|---|
| `cube::CreatureData.pos` | verified | the player's position; a teleport writes it |
| `cube::World::generateZone` | verified | generates a zone on arrival |
| `cube::Zone::Zone` | verified | the zone constructor |
| `cube::WorldMap::openSave` | verified | the world map's save |
| `cube::WorldMap::WorldMap` | candidate | the world map |
| `world_map_close` | candidate | closes the map |
| `zone_loader_step` | candidate | loads zones around the player |

Gaps: a teleport by writing the position is not probed (whether zones load in time, and whether the server accepts
it in multiplayer). Map markers and waypoints are not mapped.

## Abilities

Slice: later (milestone B of `add-ability-api`, the fourth ability slot). Pages: [combat](combat.md), [ui](ui.md),
[input](input.md), [saves](saves.md). Cube.exe only unless the Use column says otherwise. One section for ten
primitives (design D11, `ability_use` of task 6.1, `ability_skilltree` of task 8.2 and `ability_iconfile` of task 8.3); the Use column starts with the primitive each entry belongs to. Statuses are as of
2026-10-05, after tasks 2.1 to 2.8.

| Entry | Status | Use |
|---|---|---|
| `cube::CreatureData.current_mode` | verified | `ability_state`: the mode id; writing it starts an ability, 0 ends it. Both builds |
| `cube::CreatureData.mode_start_time` | verified | `ability_state`: the time spent in the mode; write 0 with a new mode. Both builds |
| `cube::CreatureData.mp` | verified | `ability_state`: the mana the cost is paid from. Both builds |
| `cube::CreatureData.hp` | verified | `ability_state`: health, for the fourth slot's own effects. Both builds |
| `cube::Creature.ability_cooldowns` | verified | `ability_state`: the cooldown map, ability id to ms left (+0x139C). Both builds |
| `std::map` | verified | `ability_state`: the map layout, to read and write one cooldown |
| `std::tree_node` | verified | `ability_state`: the map's nodes |
| `cube::CreatureData.stun_time` | verified | `ability_stun`: above 0 the World step holds the mode at 0 (probe `ability-interrupts`); only labels the end reason `stunned`. Both builds |
| `cube::World::abilityDispatchSite` | verified | `ability_step`: once per creature per step, the point where a mod's id runs its per-frame code (Server.exe twin: candidate, not needed) |
| `cube::World.joined` | verified | `ability_step`: tells a joined client's World, whose player still runs its own modes |
| `cube::World.local_player` | verified | `ability_step`: the creature the client side's step guard lets run |
| `cube::CreatureData.hostile_type` | verified | `ability_step`: separates a player from other creatures |
| `cube::GameController::abilityBarBuiltSite` | verified | `ability_bar`: Cube.exe 0x48BFDC, after the learned gate, where the bar is complete and an id may be pushed |
| `cube::GameController.ability_bar` | verified | `ability_bar`: +0x80080C, the skill bar, a `std::vector<int>` rebuilt every frame; 255 is the highest usable id |
| `IntVector::push_back` | verified | `ability_bar`: 0x5BE230, appends an id to the bar (`ret 4`) |
| `IntVector::clear` | verified | `ability_bar`: 0x4AC230, the game's own clear at the start of the build (not called by the API) |
| `cube::CreatureData.class_type` | verified | `ability_bar`: the class that picks the bar's three class ids |
| `cube::CreatureData.specialization` | verified | `ability_bar`: decides one class slot (probe `ability-slot4`) |
| `cube::ClassType` | verified | `ability_bar`: the names of `class_type`'s values |
| `cube::Specialization` | verified | `ability_bar`: the names of `specialization`'s values |
| `ability_cooldown` | verified | `ability_stats`: (id, level) to ms; the skill tree's tooltip reads it, so a hook shows in the tooltip |
| `ability_cost` | verified | `ability_stats`: (id, level) to a float fraction of mp; mostly called inside `canUseAbility` |
| `cube::Creature::modeDuration` | verified | `ability_stats`: no argument, reads the creature's mode; no code outside the mode blocks ends a mode with it |
| `cube::Creature::canUseAbility` | verified | `ability_stats`: one argument; the HUD, the input loop and the cooldown map use it |
| `cube::Creature::modeInterruptible` | verified | `ability_use`: no argument; false while the creature's mode may not be replaced (mode 48, a timer, a mode that has not run its duration). `ability_start` asks it, then `canUseAbility`, as the input loop does. Cube.exe 0x43EBF0 |
| `cube::GameController.ability_icons` | verified | `ability_icons`: +0x800818, a `std::map<int, T*>` from ability id to the icon; the HUD skips a null, and the destructor never frees the values |
| `save_character` | verified | `ability_ranks`: its first stack argument is the played slot (probes `character-slot-played-0` and `-1`) |
| `load_character` | verified | `ability_ranks`: the same slot argument, read in the three callers and seen by probes `character-slot-played-0` and `-1` (raised 2026-10-05 with the user's table) |
| `cube::CreatureData.name` | verified | `ability_ranks`: the player's name (Creature+0x1168), the key of a rank table |
| `cube::GameController::loadIcon` | verified | `ability_iconfile`: `(controller, key string, data3.db Database)` returns the icon object; Kyubu calls it once for a mod ability's `icon_file` with its own data3.db Database (task 8.3; the prototype was corrected from the old `(path, flag)`) |
| `cube::GameController::skillButton9HideSite` | verified | `ability_skilltree`: Cube.exe 0x48ED13, right after the game hides skill button 9 each frame; a mid hook writes 1 into the button's flag there (raised 2026-10-05 with the user's table, task 8.1) |
| `cube::GameController.skill_icons` | verified | `ability_skilltree`: +0x800820, a `std::map<int, T*>` from skill index to icon; key 9's node is null and the hook copies the holder's icon into it |
| `cube::GameController.skill_buttons` | verified | `ability_skilltree`: +0x80083C, the panel's 11 button objects; a button's flag is `node[+0x94][node[+0x68]]`, node at +0x3C |
| `cube::GameController.skills_open` | verified | `ability_skilltree`: +0x8008E9, 1 while the skill panel is open; the hook acts only then |
| `cube::CreatureData.skills` | verified | `ability_skilltree`: the 11 ranks; `skills[9]` is the fourth ability's rank when the tree teaches it (task 8.2) |

The fourth slot runs only with `ability_state`, `ability_step`, `ability_bar`, `ability_stats` and `ability_icons`
all available.

Gaps: `ability_stun`, `ability_ranks`, `ability_skilltree` and `ability_iconfile` are outside that set (the skill tree hook runs unless `[abilities] skill_tree = false`). The game keeps no rank per character for a mod's
ability: Kyubu keeps them in `Save\characters.kyubu-abilities.json`, keyed by the slot that `load_character` (the list's
SELECT) and `save_character` (the autosave) pass and checked against the player's name. `ability_ranks` is available when
all three entries are verified, which they are since `load_character` was raised on 2026-10-05. `cube::World::abilityDispatchSite`'s Server.exe twin is candidate, so a monster's use of a mod's id on the
server is not covered. A dodge roll (W and the middle button) writes 0 to `current_mode`: an `interrupted` end (task 2.7). The cast bar's switch (0x49340C) shows an empty name for
an id above 105 (static); the trail and the footsteps do not read such an id (`atlas/combat.md`, "Who reads the mode for looks").

## Character events

The saved characters: `character.created`, `saving`, `select` and `loaded` (Cube.exe).

| Entry | Status | Use |
|---|---|---|
| `create_character` | verified | `character_events`: detour |
| `save_character` | verified | `character_events`: detour |
| `character_select_click` | verified | `character_events`: detour |
| `load_character` | verified | `character_events`: detour |
| `cube::GameController.player` | verified | `character_events`: field |
| `cube::GameController.characters` | verified | `character_events`: field |
| `cube::GameController.selected_character` | verified | `character_events`: field |
| `cube::CreatureData.level` | verified | `character_events`: field |
| `cube::CreatureData.current_xp` | verified | `character_events`: field |

## Experience rewards

`sim.xp_reward` for a kill (the float at the kill XP site) and a mission reward item (ESI at the quantity site).

| Entry | Status | Use |
|---|---|---|
| `cube::World::killXpSite` | verified | `xp_rewards`: site |
| `cube::World::questQuantitySite` | verified | `xp_rewards`: site |
| `is_giant_creature` | verified | `xp_rewards`: call |
| `cube::Creature.id` | verified | `xp_rewards`: field |
| `cube::CreatureData.level` | verified | `xp_rewards`: field |

## Reward payout

`sim.xp_reward` where a taken reward item pays 10 experience a unit (Cube.exe).

| Entry | Status | Use |
|---|---|---|
| `cube::GameController::itemXpSite` | verified | `xp_payout`: site |

## Item generation

`item.generate` from the three generator detours; the return address names the source.

| Entry | Status | Use |
|---|---|---|
| `item_generate` | verified | `item_generate_events`: detour |
| `item_generate_alt` | verified | `item_generate_events`: detour |
| `item_generate_any` | verified | `item_generate_events`: detour |
| `cube::World::itemKillReturn` | verified | `item_generate_events`: site |
| `cube::World::itemKillAltReturn` | verified | `item_generate_events`: site |
| `cube::World::itemKillAnyReturn` | verified | `item_generate_events`: site |
| `cube::World::itemSpawnReturn` | verified | `item_generate_events`: site |
| `cube::World::itemSpawnAltReturn` | verified | `item_generate_events`: site |
| `cube::World::itemRewardReturn` | verified | `item_generate_events`: site |
| `cube::World::itemRewardAltReturn` | verified | `item_generate_events`: site |
| `cube::World::itemAreaReturn` | verified | `item_generate_events`: site |
| `cube::World::itemAreaSecondReturn` | verified | `item_generate_events`: site |

## Generated levels

`worldgen.creature_level`, `worldgen.area_level` and `area_plus_levels_set` (patches the eight compares).

| Entry | Status | Use |
|---|---|---|
| `creature_level_range` | verified | `worldgen_levels`: detour |
| `cube::World::regionAreaLevelSite` | verified | `worldgen_levels`: site |
| `cube::World::plusCompareDungeon1` | verified | `worldgen_levels`: site |
| `cube::World::plusCompareDungeon2` | verified | `worldgen_levels`: site |
| `cube::World::plusCompareDungeon3` | verified | `worldgen_levels`: site |
| `cube::World::plusCompareDungeon4` | verified | `worldgen_levels`: site |
| `cube::World::plusCompareMission1` | verified | `worldgen_levels`: site |
| `cube::World::plusCompareMission2` | verified | `worldgen_levels`: site |
| `cube::World::plusCompareMission3` | verified | `worldgen_levels`: site |
| `cube::World::plusCompareMission4` | verified | `worldgen_levels`: site |

## Item rules

`item.use` and the two item rules (Cube.exe).

| Entry | Status | Use |
|---|---|---|
| `cube::GameController::useItem` | verified | `item_rules`: detour |
| `can_equip_item` | verified | `item_rules`: detour |
| `item_usable_by_class` | verified | `item_rules`: call |
| `cube::GameController.player` | verified | `item_rules`: field |
| `cube::GameController::quickUseLevelSite` | verified | `item_rules`: site |
| `cube::GameController::ringUseLevelSite` | verified | `item_rules`: site |
| `cube::GameController::usableListLevelSite` | verified | `item_rules`: site |

## Known formulas

The known formulas: the list at +0x14 of the character style object (Cube.exe).

| Entry | Status | Use |
|---|---|---|
| `cube::Creature.character_style` | verified | `recipes`: field |
| `cube::ItemData` | verified | `recipes`: type |

## Player update

`net.player_update` (Server.exe): ESI is the copy of the player's creature data.

| Entry | Status | Use |
|---|---|---|
| `creature_update_level_site` | verified | `player_update`: site |
| `cube::CreatureData.level` | verified | `player_update`: field |
