# Game API

The game API is Kyubu's checked way into the game's state. Each of its functions finds the World of the calling side,
runs on the game thread under the World's lock, passes creatures as handles that cannot reach freed memory, refuses
to change a creature the calling side does not own, and uses only `verified` mapping entries.

API 1.1 ships the **base layer**, [`game_available`](#game_available) and [`game_enum`](#game_enum), the first
functions that read the game, [`creature_get`](#creature_get) and [`creature_player`](#creature_player), and the first
that changes it, [`creature_spawn`](#creature_spawn). More functions come one at a time, when a mod needs them
([Adding a function](#adding-a-function)).
Until then, full-trust mods reach the game with raw access: `require("cubeworld")` from Lua ([lua.md](lua.md)) or
the `cubeworld/` headers and hooks from native code ([hooks.md](hooks.md)), at their own risk.

From Lua the game API is `kyubu.game`, for `full` trust only: at trust level `restricted`, `kyubu.game` is `nil`.
From C it is the members after the `/* ---- game API ---- */` marker in `KyubuApi`; check `api->size` before using
them, because a 1.0 loader does not have them. From C++, `kyubu::Mod` wraps each of them under the member's name, and
the wrapper checks `api->size` itself: on a 1.0 loader it returns `KY_E_UNAVAILABLE` (`game_available` returns
`false` and `game_enum` an empty list, with the reason).

## Primitives and availability

A primitive is a group of game-API functions and the mapping entries they use. The list of primitives, entries and
functions is [`loader/src/game/entries.inc`](../loader/src/game/entries.inc); the entries are described in
[`mapping/atlas/primitives.md`](../mapping/atlas/primitives.md), under the section each primitive names.

At boot the loader checks every entry against the running build. A primitive is available when each of its entries
for that build is `verified`: functions, sites and globals in the build's symbol map, fields and types in the
loader's layouts. Every primitive also needs `world`, and a function that takes or returns a creature also needs
`handles` (without its destructor detour a handle could outlive its creature). When a primitive is unavailable, each
of its functions returns
`KY_E_UNAVAILABLE` without touching game memory, and the log names the primitive and the blocking entry once:

```
game API: handles is unavailable on this build: cube::Creature::~Creature: candidate, not verified (cube-0x51D2CE9C)
```

| Primitive | Section of primitives.md | Cube.exe | Server.exe | What it is | Functions |
|---|---|---|---|---|---|
| `world` | Foundation | yes | yes | The World of each side, the game thread, the World's lock, the safe points around each World step | none yet |
| `handles` | Foundation | yes | yes | Creature handles (the destructor detour invalidates them) and ownership | none yet |
| `entity_state` | Entity state | yes | yes | A creature's verified state: id, type, hostility, level, hp, position, facing | `creature_get`, `creature_player`, `creature_find`, `creature_teleport`, `creature_list` |
| `items` | Items | yes | not yet (its call is mapped on `Cube.exe` only) | Putting an item into a creature's bags with the game's own insert, built from the item fields the probes verified | `creature_give_item` |
| `pet_item` | Items | yes | yes (fields only) | A creature's pet item: equipment slot 12 as the side's copy holds it | `creature_pet_item_get`, `creature_equipment_get` |
| `pet_equip` | Items | yes | not yet (the insert is mapped on `Cube.exe` only) | The pet slot write the game's click does: the old item into the bags with the game's insert, the new item into equipment slot 12 | `creature_pet_item_equip` |
| `pet_combat` | Items | yes | yes (verified 2026-11-27, probe `server-pet-twins-0720`) | The combat AI's target for a creature, read from its `threat` and its owner's `hit_counts` (a pet's owner is `parent_owner`), and the `creature.pet_built` event from `cube::World::initCompanionEndSite` (probes `pet-build-0720`, `pet-built`) | `creature_combat_target` |
| `creature_kinds` | Creature kinds | yes | yes | Creature type numbers 156 to 255 for the mods' own kinds, and the detours that give a kind the traits of a vanilla type | `creature_kind_of`, `creature_kind_list`, `creature_spawn` (with a `kind`) |
| `spawn` | Spawn | yes | yes (verified 2026-11-26) | Building a creature with the game's own recipe: its id rule, allocator, constructor, max hp, look from type and creature-map insert | `creature_spawn` |
| `spawn_quest` | Spawn | yes | not yet (with `creature_spawn`) | A spawned creature made the target of a dungeon quest (`KyubuSpawn.quest`, 1.5), as the game makes a vanilla dungeon's guards: its home zone (`start_chunk`) and the target byte. Its death by a player's hit completes the dungeon quest of the area holding that zone | `creature_spawn` (the quest fields) |
| `behavior` | Behavior | yes | yes (verified 2026-11-26) | The creature's behaviour pointer and the constructors of the zone default's sequence, combat, look-at-player and random-walk behaviours; checked only when a spawn asks for a behaviour | `creature_spawn` with a behaviour other than `KY_SPAWN_STILL` |
| `behavior_companion` | Behavior | yes | yes (verified 2026-11-27) | The companion behaviour's constructor (with `behavior`); checked only for a companion | `creature_spawn` with `KY_SPAWN_COMPANION` |
| `behavior_path` | Behavior | yes | not yet (its calls are mapped on `Cube.exe` only) | The walk-path behaviour's constructor and the waypoint append (with `behavior`); checked only for a guard | `creature_spawn` with `KY_SPAWN_GUARD` |
| `ability_state` | Abilities | yes | yes | A creature's mode, mode time, mp, hp and cooldown map (the fourth ability slot's state) | `ability_get`, `ability_cooldown`, `ability_cooldown_set`, `ability_end` |
| `ability_stun` | Abilities | yes | yes | The stun timer; outside the slot's set: with it a stun ends an ability with `stunned`, without it with `interrupted` | none yet |
| `ability_step` | Abilities | yes | yes (verified 2026-10-27) | The per-creature dispatch site where a mod's ability runs its per-frame code | none yet |
| `ability_bar` | Abilities | yes | not yet (its site and call are mapped on `Cube.exe` only) | The skill bar's build site, its vector and the append, with the class and specialization that pick its slots | none yet |
| `ability_stats` | Abilities | yes | yes (verified 2026-10-27) | The cooldown, cost and mode-duration functions a mod's ability answers for | none yet |
| `ability_icons` | Abilities | yes | not yet (its map is mapped on `Cube.exe` only) | The icon map the HUD reads for each ability id | none yet |
| `ability_use` | Abilities | yes | not yet (its calls are mapped on `Cube.exe` only) | The game's `modeInterruptible` and `canUseAbility`, which `ability_start` asks before it writes a mod ability's number; outside the slot's set | `ability_start` |
| `ability_ranks` | Abilities | yes | not yet (its detours are mapped on `Cube.exe` only) | The played slot (seen by `load_character` and `save_character`) and the player's name, the key of a rank table; outside the slot's set: without it every rank reads 1 | `ability_rank_get`, `ability_rank_set` |
| `ability_iconfile` | Abilities | yes | not yet (its call is mapped on `Cube.exe` only) | The game's icon loader, which Kyubu calls once for an ability's own `icon_file` (a `data3.db` key); outside the slot's set: without it every ability shows its vanilla `icon` | none (it changes what `ability_define`'s `icon_file` does) |
| `ability_skilltree` | Abilities | yes | not yet (its site and fields are mapped on `Cube.exe` only) | The skill panel's tenth button (site that hides it, the button vector, the icon map) and `skills`; outside the slot's set, and used only with `[abilities] skill_tree = true`: with it the tree teaches the fourth ability and its rank is `skills[9]` | none (it changes `ability_rank_get` and `ability_rank_set`) |
| `animation_pose` | Drawing | yes | not yet (its detour and site are mapped on `Cube.exe` only) | The pose provider's entries: the function hook on `draw_creature` (the borrowed look, installed at boot when this primitive is available; otherwise one log line says the provider is off), the join site after the pose switch (the override: a mid hook that writes a clip's tracks over the pose vectors for one draw) and the game controller global (which creature is the local player). `ability_animation_bind` asks for it on the client side only; a server side records the binding and draws nothing | `ability_animation_bind` |
| `ui` | Interface | yes | no (Server.exe has no plasma engine) | The UI's scene tree and the render device: the engine (`cube::GameController.engine`), its root node, a node's name, parent, children and display colour, and the device and client size. These read; the functions take no World (the title screen has none that steps), so they work from the first frame, on the main thread | `ui_node_find`, `ui_node_get`, `ui_node_child`, `render_get` |
| `ui_write` | Interface changes | yes | no | The nodes the controller keeps, copies, parents, texts, places, sizes, scales, stretches, text looks and the cursor in a widget, through the game's own functions and the values its animations keep. Every function also needs `ui` | `ui_node_game`, `ui_node_clone`, `ui_node_set_parent`, `ui_node_set_visible`, `ui_node_set_text`, `ui_node_transform_get`, `ui_node_transform_set`, `ui_node_stretch`, `ui_text_style_get`, `ui_text_style_set`, `ui_node_cursor` |
| `ui_widgets` | Interface widgets | yes | no | Click connections, a mod's own widgets and the font of the menus | `ui_node_on_click`, `ui_widget_create`, `ui_text_draw`, `ui_text_width`, `ui_remove` |
| `ui_title` | Title menu | yes | no | Rows added to the title menu, drawn after the game's own, and hiding the menu | `title_item_add`, `title_items_hide` |
| `particles` | Particles | yes | not yet (its push is mapped on `Cube.exe` only) | One of the game's own particle effects, pushed on the World step's output with the game's list push after the step ran: the output's `particles` list, the push and the `cube::ParticleData` record | `particle_spawn` |
| `particle_steer` | Particle steering | yes | no | The controller's list of live particles and their record, written after each World step | `particle_spawn` (1.6 members) |
| `sound` | Sound | yes | no | The sound engine's load and play, the game's `play_sound`, the sound option and the camera's place | `sound_play`, `sound_play_game` |
| `game_options` | Game options | yes | no | The sound and music options in the controller | `game_option_get` |
| `camera` | Camera | yes | no | The camera's place, focus and angles | `camera_get` |
| `world_time` | World time | yes | yes | `World.time`, and `World.joined` for who owns it | `world_time_get`, `world_time_set` |
| `creature_flags` | Creature flags | yes | yes (verified 2026-11-26) | `KY_CREATURE_UNSTOPPABLE` and `KY_CREATURE_INVULNERABLE`: mid hooks on `applyHit`'s push, velocity-reset, slow and stun sites and on the two damage sites (`hitListSite`, `hitDamageSite`) | `creature_set_flags` |
| `mod_items` | Items | yes | not yet (its detours are mapped on `Cube.exe` only) | A name and a model for an item kind of a mod: the detours of `item_name` and `ModelLoader::itemModel` put them in wherever the game names or draws an item (bags, tooltip, received line, ground, cursor) | `item_define` |
| `item_use` | Items | yes | not yet (its detour is mapped on `Cube.exe` only) | The detour of `cube::GameController::useItem`: a defined consumable with a callback runs the callback instead of the eat or drink action, after the game's stun test (probe `use-item-0720`, `mod-item-use`) | `item_on_use` |
| `world_drop` | Items | yes | yes (verified 2026-11-27) | The game's ground drop, `cube::World::dropItem`, called from inside a World step with the step's own changed-zone set (kept at `cube::World::worldStepSite`), for a zone `cube::World::getZone` says is loaded (probe `world-drop-item-0720`, `world-drop-item`) | `world_drop_item` |
| `creature_body` | Creature bodies | yes | not yet (its sites are mapped on `Cube.exe` only) | Model pieces on a rig, posed by clips and joint offsets, drawn in place of a creature's own parts: the hide mask at `creature_draw_site`, the pieces at `draw_creature_end_site`, the death burst at `creature_death_burst_site` | `body_define`, `body_name`, `creature_body_attach`, `creature_body_play`, `creature_body_offset`, `creature_body_weight`, `creature_body_read`, `creature_body_point` |
| `lights` | Lights | yes | no (Server.exe draws nothing) | Point lights of mods in the frame's light vector: the site before the render sorts the vector and hands it to the terrain and the models, the vector's push and the `cube::Light` record | `light_spawn`, `light_set`, `light_remove` |
| `render_draw` | Render-loop drawing | yes | no (Server.exe draws nothing) | A callback once a frame at the end of the plant pass (`cube::GameController::plantPassEndSite`), where a model drawn through the game's shader takes the frame's lights and fog | `render_draw_register`, `render_draw_unregister`, `render_model_draw` |
| `model_props` | Model props | yes | no (Server.exe draws nothing) | The calls of `render_draw` at `cube::GameController::plantPassEndSite`, made by the loader itself for every mod's props (no callback slot), and `world_block`'s walk for their block light | `prop_group_set`, `prop_group_remove` |
| `lighting` | Drawing | yes | no (Server.exe draws nothing) | The detours of `cube::World::lighting` and `cube::GameController::render`, and `World.time` | none (the event `render.lighting`) |
| `particle_events` | Particles | yes | no | A detour of the game's particle push, above every other hook of it | none (the event `particle.push`) |
| `daylight` | Drawing | yes | no (Server.exe draws nothing) | A hook in `cube::GameController::render` just after the lighting call, where its daylight and the alpha of its frame colour are written (probe `sky-light-0720`) | none (the member `daylight` of `render.lighting`) |
| `haze` | Haze | yes | no (Server.exe draws nothing) | The world's pixel shader in the controller's `cube::CubeShader`: a copy of it with another haze number is put in its place for one draw, when a `render.lighting` handler writes `haze` | `render.lighting` (`haze`) |
| `sun_and_stars` | Sun and stars | yes | no (Server.exe draws nothing) | Three hooks round render's drawing of the stars and the sun: a `render.lighting` handler's share of their opacity is taken by the first texture stage for the stars (they have no texture) and by a second one for the sun | `render.lighting` (`sun_and_stars`) |
| `cloud_events` | Drawing | yes | no (Server.exe draws nothing) | A hook before each cloud's draw in `cube::GameController::render`, and that one call of `Model::draw` pointed at the loader (probe `sky-light-0720`) | none (the event `render.cloud`) |
| `creature_tint` | Creature visuals | yes | no | The colour argument at render's creature draw sites | `creature_set_tint` |
| `creature_marker` | Creature visuals | yes | no | The sites where render draws the stun's mark | `creature_marker_set` |
| `creature_pose_freeze` | Creature visuals | yes | no | The join site of `draw_creature` and the creature's draw record | `creature_pose_freeze` |
| `creature_copy` | Creature visuals | yes | no | More calls of `draw_creature` at render's draw site | `creature_copy_set`, `creature_copy_remove` |
| `creature_parts` | Creature visuals | yes | no | The part matrices of the draw record | `creature_part_transform` |
| `item_rules` | Item rules | yes | no | The game's three consumable level checks, `useItem` and the equip test | `item_use_rule`, `item_equip_rule` |
| `recipes` | Known formulas | yes | no | The formula list of a character | `creature_recipe_count`, `creature_recipe_get`, `creature_recipe_set` |
| `worldgen_levels` | Generated levels | yes | yes | The creature level range table, the area level store and the "+N" compares | `area_plus_levels_set` (and the `worldgen.creature_level`, `worldgen.area_level` events) |
| `character_events` | Character events | yes | no | Detours of the character save, load, creation and select | (the `character.*` events) |
| `xp_rewards` | Experience rewards | yes | yes | The kill and mission reward sites | (the `sim.xp_reward` event) |
| `xp_payout` | Reward payout | yes | no | The site that pays a taken reward item | (the `sim.xp_reward` event) |
| `item_generate_events` | Item generation | yes | yes | Detours of the item generators | (the `item.generate` event) |
| `player_update` | Player update | no | yes | The server's copy of a client's character data | `net_disconnect` (and the `net.player_update` event) |
| `terrain` | Terrain | yes | yes | The block at a point: the walk from the World's region slots through the region's zone slots and the zone's block columns, the same on both builds | `world_block` |
| `world_step` | World step | yes | yes | The `sim.world_step` event at a site of each World step, and hits through the game's `hitCreature` with the mod's stun and direction | `creature_hit` |
| `creature_root` | Creature root | yes | yes | `KY_CREATURE_ROOTED`: mid hooks at the AI tick (the behaviour is not run, the mode is held at none) and at the move step (no step but a fall, no knockback) | `creature_set_flags` (the `rooted` bit) |
| `pet_ride` | Riding | yes | not yet (the function is mapped on `Cube.exe` only) | The game's ride test `is_pet_race`, detoured: its yes stands, and a mod's rule may add a yes (probe `pet-ride-0720`: a Dragon is refused without it; `pet-ride-rule-0720`) | `pet_ride_rule` |
| `creature_stamina` | Riding | yes | no (client side only) | The player's stamina, the HUD's stamina bar that climbing and gliding spend, read and written at its mapped offset (probe `player-stamina-0720`) | `creature_stamina_get`, `creature_stamina_set` |
| `creature_flying` | Riding | yes | yes (verified 2026-11-27) | `KY_CREATURE_FLYING`: mid hooks before and after the step's gravity (`gravityStartSite`, `gravityEndSite`) keep the vertical velocity a mod wrote and the fall start current (probe `flag-flying-0720`) | `creature_set_flags` (the `flying` bit) |
| `creature_disarmed` | Riding | yes | not yet | `KY_CREATURE_DISARMED`: the build-mode byte is set at `attackInputSite` and put back at `attackBlockEndSite`, so the attacks and skills block is skipped. **`attackBlockEndSite` and `build_mode` are candidates** | `creature_set_flags` (the `disarmed` bit); `ability_start` refuses a disarmed creature |
| `creature_unseen` | Riding | yes | yes (verified 2026-11-27) | `KY_CREATURE_UNSEEN`: `targetScanSite` cuts the first-target scan and a pass at `worldStepSite` erases the entry from each hostile creature's `threat` map with `creature_map_erase` (probe `unseen-0720`). | `creature_set_flags` (the `unseen` bit) |
| `creature_no_despawn` | Creature flags | yes | yes (verified 2026-11-30) | `KY_CREATURE_NO_DESPAWN`: the creature's despawn distance is raised out of reach and put back when the flag is cleared (probe `dragon-leap-despawn-0720`) | `creature_set_flags` (the `no_despawn` bit) |
| `creature_state` | Creature state | yes | yes | A creature's position, velocity, knockback, mode and mode time, stun, slow, charge and aim, read and written by their mapped offsets | `creature_state_get`, `creature_state_set` |
| `creature_detail` | Creature detail | yes | yes | A creature's health factor, experience, owner, pet, maximum health, mana, push, dodge time, riding stamina, contact, climb and glide, hit flash, stealth and lean, at their mapped offsets; `creature_get` and `creature_state_get` fill their 1.6 members from it | `creature_hp_multiplier_set` |
| `creature_threat` | Creature threat | yes | yes | A creature's threat map: read by walking it, written with the game's own insert and erase | `creature_threat_list`, `creature_threats_on`, `creature_threat_set`, `creature_threat_erase` |
| `creature_name` | Creature name | yes | yes | A creature's 16-byte name | `creature_name_get`, `creature_name_set` |
| `creature_stats` | Creature stats | yes | yes (no riding speed) | The game's damage, armor, resistance and riding speed functions | `creature_stats_get` |
| `creature_enemy` | Creature enmity | yes | yes | The combat AI's test of whether two creatures are enemies | `creature_is_enemy` |
| `creature_xp` | Creature experience | yes | yes | Experience added, then the game's level-up | `creature_xp_add` |
| `creature_max_hp` | Creature maximum health rule | yes | yes | The game's maximum health function, detoured | `creature_max_hp_rule` |
| `creature_name_tag` | Name tag rule | yes | no | The site that writes the looked-at creature's kind line | `creature_name_tag_rule` |
| `net_transport` | Network transport | yes | yes | `kyubu.channel` between `Server.exe` and a joined `Cube.exe`: one Kyubu packet on the game connection, read at each receive loop and written by each send thread between game packets, only with a join gate in force ([sides-and-networking.md](sides-and-networking.md), "Joined games") | `channel_send` (to the other end of a joined game) |
| `player_shots` | Player shots | no (Server.exe only) | yes | The projectile packets joined clients send, copied at the receive thread before the game queues them for the relay, and a projectile pushed into the server World's list, which its projectile step flies | `shot_take`, `projectile_push` |
| `worldgen` | World generation | yes | yes | The `worldgen.zone` event at `cube::World::zoneGeneratedSite`, on the zone thread of each generated zone, after the game's generators and before the saved state; every other game call is refused inside it; the block calls read and write the zone being generated | `worldgen_block_get`, `worldgen_block_set`, `worldgen_fill`, `worldgen_stamp` |
| `worldgen_objects` | World generation: objects and lights | yes | yes | Objects (the game's zone objects: doors, chests, furniture, traps) and lights (the game's plants, as its wall torches are) added from `worldgen.zone` to the zone being generated, before its saved state; plants removed in a box | `worldgen_object_add`, `worldgen_light_add`, `worldgen_plants_remove` |
| `worldgen_loot` | World generation: chest loot | yes | no | Random items of the game's own generators put into a chest added from `worldgen.zone`, which drops them when first opened | `worldgen_chest_stock` |
| `worldgen_spawns` | World generation: spawns | yes | yes | Creature spawns added from `worldgen.zone`, dressed and equipped the game's way, put before the mission population so a population refresh keeps them | `worldgen_spawn_add` |
| `worldgen_terrain` | World generation: the ground | yes | yes | The ground of a column inside `worldgen.zone`: from the zone's columns, or from the game's terrain function for any column of a loaded region | `worldgen_ground_height` |
| `worldgen_site` | World generation: the site | yes | yes | What the game put in the zone being generated: its map cell (dungeon, palace) and its scenery record (settlement, ruins) | `worldgen_site` |
| `structures` | World generation: structures | yes | yes | Mods' structures (the `structures/` folder of their assets) placed from the world seed and stamped into each generated zone at `cube::World::zoneGeneratedSite` before `worldgen.zone`: blocks through `setBlock`, props through the worldgen calls; the anchors are checked against the terrain height and the region's cells and records; placement `vanilla_dungeon` detours `cube::World::generateDungeon` to skip a claimed site | `structure_find`, `structure_layout` (and, without the game, `structure_register` and the `structure_builder_` calls) |
| `structure_titles` | World generation: structures | yes | no (Cube.exe only) | A claimed site's own name (placement `title`) on the world map and in the place banner: `cube::Speech::regionName` (the name of the dungeon's area record) detoured, the title assigned over the game's name, its `@` the game's `cube::World::randomName` for the record | none (structure files only) |
| `structure_areas` | World generation: structures | yes | yes | A claimed site's area holds the whole structure (placement `area`): `region_generate` detoured, and each claimed dungeon's area record (kind 14, where its quest starts and its tag shows) widened to `area` / 0.827 blocks, at most 640 | none (structure files only) |
| `structure_scenery` | World generation: structures | yes | no (Cube.exe only) | A claimed site's title in the sentences that name it, the quest tag's objective and a villager's talk: `cube::World::addScenery` detoured, and the sentence's '@scenery_' forms that hold the game's name of the site given the title | none (structure files only) |
| `server_hits` | Server hits | no (Server.exe only) | yes | A fix of the game, no function: Server.exe pushed each of `hitCreature`'s hits on a player twice, so a joined player lost twice the damage; the loader drops the second push | none |
| `hit_defense` | Hit defense | yes | yes (verified 2026-11-29) | The [`combat.hit_defense`](events.md#combat) event and `creature_hit`'s `KY_HIT_IGNORE_DEFENSE`: a mid hook at `hitCreature`'s one subtraction of the target's armor or resistance | none (an event and a flag) |
| `hit_events` | Hit events | yes | yes (verified 2026-11-29) | The [`combat.hit`](events.md#combat) and `combat.hit_applied` events: a mid hook at the hit list site and a detour of `cube::World::applyHit` | none (events) |
| `hit_received` | Received hits | yes | no (Cube.exe only) | `combat.hit_applied` for a joined client's own player: a mid hook where `cube::GameController::update` handles the hits the server sent | none (an event) |

Only builds with a symbol map reach the game API: on an unknown build the loader runs in passthrough and loads no
mods. A mod asks at run time with [`game_available`](#game_available); the `game` console command
([dev-tools.md](dev-tools.md)) shows each primitive with the entry that blocks it.

## Result codes

Game-API functions use the loader's result codes ([native-api.md](native-api.md)). These are the ones the guard
returns before a function does anything:

| Code | Value | When |
|---|---|---|
| `KY_E_INVALID_ARG` | -1 | Not a mod handle, a null pointer, or a creature handle that is 0 or not a handle. |
| `KY_E_PHASE` | -2 | No world is loaded: before `lifecycle.world_enter`, after `lifecycle.world_exit`, or on `Server.exe` before its first World step. |
| `KY_E_SIDE` | -3 | The calling side has no World on this host (a joined client's server side, `Server.exe`'s client side), a handle issued on the other side, or a change to a creature the calling side does not own. |
| `KY_E_UNAVAILABLE` | -5 | The function's primitive is unavailable on this build; the log and `game_available` name the entry. |
| `KY_E_UNSAFE` | -7 | Not on the game thread (for example in a `net.recv_raw` handler on the socket thread). Use `run_on_main_thread`. |
| `KY_E_FAULTED` | -16 | The calling mod was disabled after a fault. |
| `KY_E_GONE` | -19 | New in 1.1: the creature a handle named was destroyed, or the world was left. |
| `KY_E_REFUSED` | -20 | New in 1.1: the game state refuses the request: `ability_start` on a creature whose ability is on cooldown, without mp, or busy. The log and Lua's second result give the reason. |

Each refusal is written to the log once per mod, function and reason, for example
`creature_example refused: not on the game thread (use run_on_main_thread)`. In Lua a game function that fails
returns `nil, "reason"` (like the rest of the Lua API; `available` returns `false, "reason"`).

## Sides, owners and threads

### The World of each side

Each logical side ([sides-and-networking.md](sides-and-networking.md)) uses the World it would have with a real
server:

| Host | Client side | Server side |
|---|---|---|
| Single-player `Cube.exe` | the game controller's World | the same World |
| Joined `Cube.exe` | the game controller's World | none (`KY_E_SIDE`) |
| `Server.exe` | none (`KY_E_SIDE`) | the World its main loop steps (`cube::World::update`'s `this`) |

The side of a call is the side of the mod handle that makes it: a mod's client-side code passes its client handle.

### Owners

A function that changes a creature, or acts for it, works only from the side that owns the creature, in
single-player too, so a mod tested in single-player does what it would do against a real server:

- On a client, its local player (`cube::World.local_player`) is owned by the client side.
- Any other creature is owned by the server side, except players, which are owned by their own clients.
- `Server.exe` cannot tell a player's creature from a monster yet, so there the server side owns every creature.

A refused change returns `KY_E_SIDE`, and the log says which side owns the creature. Functions that only read work
on both sides. A client-side script that wants to change a monster sends a channel message to its server side.

### Creature handles

A creature crosses the API as a `KyubuCreature`, an opaque `uint64_t` (0 = none) that the loader issues. The same
creature keeps the same handle on a side while it lives, so handles compare equal and work as map keys. When the game
destroys the creature, or the world is left, its handles become invalid: using one returns `KY_E_GONE` instead of
reading freed memory. A handle is valid only on the side that issued it (`KY_E_SIDE` on the other); game ids, not
handles, cross sides.

In Lua a creature is an object, one per handle per VM, so `==` and table keys work. `c:valid()` says whether the
creature still exists, without raising, on any thread; `c:get()` is [`creature_get`](#creature_get); `tostring(c)`
gives `creature 0x<handle> (id <game id>)`, or `(gone)`. Once the creature is gone, its methods return `nil` and
`"the creature is gone"`, like any failing game function. (Properties such as `c.hp`, which will raise on a gone
creature, come with the first function that writes them.) The VM is shared by the side's mods: a method calls the
game API as the mod that got the object last.

### Game thread, the lock and safe points

- **Game thread only.** Game functions run on the thread that steps the World (`Cube.exe`'s main thread,
  `Server.exe`'s main loop). From any other thread they return `KY_E_UNSAFE`; `run_on_main_thread` is the way back.
- **The lock.** Other threads take the World's lock (`cube::World.lock`) in every mode: the zone loader, and in
  multiplayer each connection's receive and send threads. Each game-API call holds the lock for its whole run, so
  keep the work short. Inside a World step the game thread already holds it.
- **Safe points.** The loader detours `cube::World::update` and runs two queues around each step: before the step,
  and after it returns. A change to the creature map (spawn, removal) is made after the step, because the step walks
  the map and mod code can run inside it.
- **`sim.tick` on `Server.exe`** comes from the same detour: once per tick, after the step and its after-step work
  ([events.md](events.md)). On `Cube.exe` it comes from the game controller's update, as before.

## Functions

### `game_available`

Whether a primitive is available on this build, and why not.

- **C:** `KyubuResult game_available(const char* primitive, char* why, uint32_t cap)`: `KY_OK`, or an error with the
  reason in `why` (may be NULL; cut to `cap`).
- **C++:** `bool kyubu::Mod::game_available(const char* primitive, std::string* why = nullptr)`.
- **Lua:** `kyubu.game.available(primitive)` returns `true`, or `false` and the reason.
- **Primitive:** none: it works on every build, before a world is loaded, on any thread.
- **Side:** both.
- **Errors:** `KY_E_UNAVAILABLE` (the reason names the blocking entry and the build, or says that `world` is
  unavailable), `KY_E_NOT_FOUND` (no such primitive; the reason says so), `KY_E_INVALID_ARG` (`primitive` is NULL).
- **Since:** 1.1.

```lua
local game = kyubu.game                  -- nil at trust level "restricted"
local ok, why = game.available("handles")
if not ok then kyubu.warn("no creature handles: " .. why) end
```

```cpp
std::string why;
if (!mod.game_available("handles", &why)) mod.warn("no creature handles: %s", why.c_str());
```

### `game_enum`

The values of a mapped enum and their names, for enums whose mapping status is `verified` in the loader's layouts
(`cubeworld/layout.h`). The list is the running loader's, not the SDK a mod was built with.

- **C:** `KyubuResult game_enum(const char* name, uint32_t index, int64_t* value, char* buf, uint32_t cap)`: the
  `index`-th value (from 0, in value order) in `value` (may be NULL) and its name in `buf`. Walk the indexes from 0
  until `KY_E_NOT_FOUND`.
- **C++:** `std::vector<kyubu::Mod::EnumValue> kyubu::Mod::game_enum(const char* name, std::string* why = nullptr)`:
  the `{value, name}` pairs in value order; an empty list, with the reason in `why`, when the call fails.
- **Lua:** `kyubu.game.enum(name)` returns `{ {value = 0, name = "ELF_MALE"}, ... }` in value order, or `nil` and the
  reason.
- **Primitive:** none: it works on every build, before a world is loaded, on any thread.
- **Side:** both.
- **Errors:** `KY_E_UNAVAILABLE` (the enum is `candidate`; the reason in `buf` says so), `KY_E_NOT_FOUND` (past the
  last value, or no such enum; for an unknown enum the reason is in `buf`), `KY_E_BUFFER` (the name does not fit),
  `KY_E_INVALID_ARG` (`name` is NULL).
- **Since:** 1.1.

```lua
local types, why = kyubu.game.enum("cube::EntityType")
if not types then kyubu.warn("no entity types: " .. why) return end
for _, t in ipairs(types) do kyubu.info(t.value .. " " .. t.name) end
```

### `creature_get`

A creature's verified state, read through its handle.

- **C:** `KyubuResult creature_get(KyubuModHandle self, KyubuCreature c, KyubuCreatureInfo* out)`. Set `out->size`
  to `sizeof(KyubuCreatureInfo)` first: the loader fills what fits, and later versions append fields.

  | Field | Type | Unit |
  |---|---|---|
  | `entity_type` | `uint32_t` | a `cube::EntityType` value ([`game_enum`](#game_enum) names it) |
  | `id` | `int64_t` | the game's id; creatures made at run time have ids below zero |
  | `pos[3]` | `int64_t` | world units: 65,536 per block; x east, y north, z up |
  | `body_yaw` | `float` | facing, degrees counter-clockwise from north (+y); the facing vector is (-sin, cos) |
  | `hp` | `float` | health points |
  | `level` | `int32_t` | level |
  | `hostile_type` | `uint8_t` | a `cube::HostileType` value: 0 player, 1 hostile, 2 friendly, 3 named friendly, 5 pet, 6 target |
  | `flags` | `uint32_t` | 1.3: the `KyubuCreatureFlags` bits `creature_set_flags` set; 0 for none (Lua: a table `{unstoppable =, invulnerable =}` of booleans) |

- **C++:** `KyubuResult kyubu::Mod::creature_get(KyubuCreature c, KyubuCreatureInfo& out)`: sets `out.size` itself.
- **Lua:** `kyubu.game.creature_get(c)`, or `c:get()`, returns
  `{ id, type, hostile, level, hp, pos = {x =, y =, z =}, yaw, flags }`, or `nil` and the reason. Positions stay below
  2^40 units, so they fit a Lua number exactly.
- **Primitive:** `entity_state` (and `handles`).
- **Side:** both, for any creature the side has a handle of.
- **Errors:** `KY_E_GONE` (the creature no longer exists; in Lua `"the creature is gone"`), `KY_E_SIDE` (a handle
  of the other side), `KY_E_INVALID_ARG` (a handle that is 0 or not a handle, `out` NULL, or `out->size` below 8);
  and the guard's ([Result codes](#result-codes)).
- **Since:** 1.1.

### `creature_player`

The client side's own creature, its player (`cube::World.local_player`).

- **C:** `KyubuResult creature_player(KyubuModHandle self, KyubuCreature* out)`: the player's handle in `out` (0
  when the call fails).
- **C++:** `KyubuResult kyubu::Mod::creature_player(KyubuCreature& out)`.
- **Lua:** `kyubu.game.creature_player()` returns the player's creature object, or `nil` and the reason. Asked
  twice, it returns the same object.
- **Primitive:** `entity_state` (and `handles`).
- **Side:** client only (`KY_E_SIDE` from the server side: it has no "local" player).
- **Errors:** `KY_E_PHASE` (no world is loaded: at the start menu, or before the World's first step),
  `KY_E_INVALID_ARG` (`out` is NULL); and the guard's ([Result codes](#result-codes)).
- **Since:** 1.1.

```lua
local player, why = kyubu.game.creature_player()   -- client side
if not player then kyubu.warn("no player: " .. why) return end
local p = player:get()
kyubu.info(("%s at %d, %d, %d facing %.0f degrees"):format(tostring(player), p.pos.x, p.pos.y, p.pos.z, p.yaw))
```

### `creature_teleport`

Moves a creature to a position and stops it (its velocity is set to zero). The creature's own step carries on from
the new place.

- **C:** `KyubuResult creature_teleport(KyubuModHandle self, KyubuCreature c, const int64_t* pos)`: `pos` is three
  values, x east, y north, z up, in units (65,536 to a block).
- **C++:** `KyubuResult kyubu::Mod::creature_teleport(KyubuCreature c, const int64_t pos[3])`.
- **Lua:** `kyubu.game.creature_teleport(c, x, y, z)`, or `c:teleport(x, y, z)`, returns `true`, or `nil` and the
  reason. The coordinates must be whole numbers.
- **Primitive:** `entity_state` (and `handles`).
- **Side:** both, for a creature the calling side owns (on the client side, the local player: in single-player and on a client joined to a server, which follows the move because movement is client-authoritative). Nothing checks the
  ground: the target zone may not be loaded, and the creature falls until it is (the `teleport` developer mod hovers
  the player until the zone loads).
- **Errors:** `KY_E_INVALID_ARG` (`pos` NULL, or a coordinate beyond 2^47 units, about 2.1 thousand million blocks),
  `KY_E_GONE`, `KY_E_SIDE` (a creature the other side owns); and the guard's ([Result codes](#result-codes)).
- **Since:** 1.1.

```lua
local player = kyubu.game.creature_player()
local p = player:get().pos
player:teleport(p.x + 100 * 65536, p.y, p.z + 10 * 65536)   -- 100 blocks east, 10 up
```

### `creature_set_yaw`

Turns a creature: sets its body yaw, in degrees counter-clockwise from north. The position is `creature_teleport`'s.

- **C:** `KyubuResult creature_set_yaw(KyubuModHandle self, KyubuCreature c, float yaw)`.
- **C++:** `KyubuResult kyubu::Mod::creature_set_yaw(KyubuCreature c, float yaw)`.
- **Lua:** `kyubu.game.creature_set_yaw(c, yaw)`, or `c:set_yaw(yaw)`, returns `true`, or `nil` and the reason.
- **Primitive:** `entity_state`.
- **Side:** both, for a creature the calling side owns.
- **Errors:** `KY_E_INVALID_ARG` (`yaw` not finite), `KY_E_GONE`, `KY_E_SIDE`; and the guard's ([Result codes](#result-codes)).
- **Since:** 1.4.

### `creature_set_flags`

Sets a creature's flags, all at once (0 clears them). A flagged creature ignores what a hit does besides taking damage, or
ignores damage:

- `KY_CREATURE_UNSTOPPABLE` (1): a hit gives it no push, no velocity reset, no stun and no slow, and a stun above 0 is ended at
  the next hit. Threat and damage are untouched, so a taunt still works. Mods that apply a status of their own (snare, freeze,
  launch, pull) must read `flags` in `creature_get` and do nothing to an unstoppable creature.
- `KY_CREATURE_INVULNERABLE` (2): a hit's damage is cut to 0 (no hp loss, no damage number); the hit still counts as a hit (sound,
  the attacker's combo). A negative damage (a heal) is not cut. On a joined client the damage number is made on the client side, so a
  mod there may hold its own copy of a creature the server side runs invulnerable: `creature_set_flags(copy, (flags_now & ~2) | 2)`
  (or with the bit clear) is allowed from the client side on a server-owned creature when only this bit changes (every other bit given must
  be what `creature_get` reports); anything else stays `KY_E_SIDE`. The flag lives in this process only: it is not sent to the server.
- `KY_CREATURE_ROOTED` (4, add-skills-unleashed-multiplayer 10.3): the creature does not walk, is not knocked back and does not
  act. At the World's AI tick its behaviour is not run and its mode is held at none (the behaviour stays in place); at its move step
  the step is cut to a fall and its walk push, x and y velocity and knockback are zeroed. It may still turn. A player skips the AI
  tick, so a rooted player is only held in place.

The rider flags, each with its own primitive, so a mapping gap blocks only its flag:

- `KY_CREATURE_FLYING` (8): no gravity and no fall. The loader saves the creature's vertical velocity before the step's gravity and writes it back
  after, so the velocity is the one the mod wrote (a mod writes it every step, in `sim.world_step` or `frame.begin`; it does not fall by itself when
  it is left alone, and the game's collision still stops it at a block). `+0x13BC` (the fall's start) follows the height, so a landing is not a fall.
- `KY_CREATURE_DISARMED` (16): the local player's attack, skill, bar-skill and teleport input starts nothing (the game's attacks block is skipped, as in
  build mode), and `ability_start` refuses a disarmed creature (`KY_E_REFUSED`). Not covered: `useItem` (Q, ring, bags), the dodge and the glider key
  (the game ends a ride for them, probe `pet-ride-0720`).
- `KY_CREATURE_UNSEEN` (32): hostile creatures drop the creature from their threat maps and never take it as a first target. Each World step the
  loader erases its entry from every living hostile creature's `threat` with the game's own map erase (a write of -1 does not hold: the game
  floors a living target's entry at 0.01), and the first-target scan treats it as out of range. A hit by the creature puts it back for one step;
  with the flag off the monsters take it again within a second (probe `unseen-0720`: five slimes in contact, 130 hits in 12 s without it, 2 with it).
  Set from the **server side** (the side that runs the monsters), on any creature, whoever owns it.

- `KY_CREATURE_NO_DESPAWN` (64, since 1.6): the game does not delete the creature for being far from every player. Without it, a creature that is not
  a player or a pet and has no player in its threat map is deleted once every player is more than its despawn distance plus 20 blocks away (a
  straight line, height included; 220 blocks for a spawned creature), so a mod that lifts a creature high up can lose it. Setting the flag raises
  the distance out of reach; clearing it puts the old distance back.

Each side sets its own bits: the client side replaces the bits it may set and leaves `KY_CREATURE_UNSEEN` alone; the server side's call on a creature it
does not own changes `KY_CREATURE_UNSEEN` only (any other bit is `KY_E_SIDE`). A single-player game shares one table between the two sides.

The flags are the loader's and end with the creature or the world. The sleeping-wake stun write of a hit on an ability-0x54 sleeper is
not covered.

- **C:** `KyubuResult creature_set_flags(KyubuModHandle self, KyubuCreature c, uint32_t flags)`.
- **C++:** `KyubuResult kyubu::Mod::creature_set_flags(KyubuCreature c, uint32_t flags)`.
- **Lua:** `kyubu.game.creature_set_flags(c, {unstoppable = true, invulnerable = true, rooted = true, flying = true, disarmed = true, unseen = true, no_despawn = true})`, or `c:set_flags({...})`, returns `true`, or
  `nil` and the reason; a key left out is false, so `{}` clears. `creature_get` returns `flags` as the same table.
- **Primitive:** `creature_flags` for the first two bits, `creature_root` for `KY_CREATURE_ROOTED`, `creature_flying`, `creature_disarmed` and `creature_unseen` for the rider flags, `creature_no_despawn` for `KY_CREATURE_NO_DESPAWN` (and `entity_state`, `handles`).
- **Side:** both, for a creature the calling side owns. `KY_CREATURE_ROOTED`, `KY_CREATURE_FLYING` and `KY_CREATURE_UNSEEN` work on
  both exes; `KY_CREATURE_DISARMED` on `Cube.exe` only (its sites are the game controller's: `KY_E_UNAVAILABLE` on `Server.exe`).
- **Errors:** `KY_E_INVALID_ARG` (a bit that is not defined; nothing changes), `KY_E_GONE`, `KY_E_SIDE` (a creature the other
  side owns, or `KY_CREATURE_UNSEEN` from the client side); and the guard's ([Result codes](#result-codes)).
- **Since:** 1.3; the rider flags 1.5; `KY_CREATURE_NO_DESPAWN` 1.6.

```lua
local boss = kyubu.game.creature_find(id)
boss:set_flags({unstoppable = true, invulnerable = true})
```

### Creature bodies

A body replaces a creature's own parts with model pieces on a rig, posed by the Animator's own code (`tools/animator/rig.cpp` and the clip
evaluator), so a clip at a time gives the Animator's matrices. The game keeps the creature (hp, hits, threat, network, death); only its look
changes. A rig is a `.rig.toml` of the Animator; each rig node with a `model` is a piece, and each piece needs a model slot of the mod
(`Mod::model_slot`). Clips are `.anim.toml` texts. The clock of a body runs with the creature's draw (real time, at most 100 ms a frame).
Nothing is drawn until a clip plays. When the creature's hp reaches 0 the client bursts every piece into the game's lit-cube death particles at
its last matrix, once, and stops drawing the body. `Cube.exe` only for now. The entries below are since 1.4 and need the primitive
`creature_body` (the ones with a creature also `handles`).

### `body_define`

Defines a body from a rig text, one model slot or model id per rig node that has a model, and clips; returns its id.
Since 1.7 `desc->piece_models` may name each piece's model by its `kyubu:models` id (`"my_mod:head"`) in place of a slot. The rig and clips are
parsed at once; the slots are those of the world, looked up at world enter for a creature kind's body and when the body is put on otherwise. With an
id for every piece the call needs no loaded model, so it works as the mod loads and on `Server.exe`, which is how a creature kind's body is defined.

- **C:** `KyubuResult body_define(KyubuModHandle self, const KyubuBodyDesc* desc, KyubuBody* out, char* why, uint32_t why_cap)`.
- **C++:** `kyubu::Mod::body_define(desc, &body, why, cap)`.
- **Lua:** `kyubu.game.body_define{name =, rig = "<rig text>", pieces = {node = slot or "model id", ...}, clips = {name = "<clip text>", ...}}`
  returns the body id, or `nil` and the reason.
- **Side:** both; no world is needed.
- **Errors:** `KY_E_INVALID_ARG` (refused: the reason is in `why`: a rig the Animator's check refuses, a piece with no model slot, named by its node,
  a clip that fails the clip check or writes a pose value that no rig node reads, after the registries froze a model id that is not registered),
  `KY_E_UNAVAILABLE` (a piece given by slot on a build without bodies); and the guard's ([Result codes](#result-codes)).

### `body_name`

The name of piece number `index` (`kind` 0) or clip number `index` (`kind` 1) of a body, so a caller can list them.

- **C:** `KyubuResult body_name(KyubuModHandle self, KyubuBody body, uint32_t kind, uint32_t index, char* buf, uint32_t cap)`.
- **Lua:** `kyubu.game.body_name(body)` returns `{pieces = {...}, clips = {...}}`, or `nil`.
- **Side:** both.
- **Errors:** `KY_E_NOT_FOUND` (no such body or past the last), `KY_E_BUFFER`, `KY_E_INVALID_ARG`.

### `creature_body_attach`

Attaches a body to a creature with a scale in blocks a voxel; body 0 detaches. The creature's own parts are not drawn; the body ends with the
creature or the world. A creature of a [kind](#creature-kinds) needs no such call: this one replaces the kind's body (another body or another
scale), and detaching puts the kind's own back.

- **C:** `KyubuResult creature_body_attach(KyubuModHandle self, KyubuCreature c, KyubuBody body, float scale)`.
- **Lua:** `kyubu.game.creature_body_attach(c, body, scale)`; a `nil` body detaches.
- **Side:** both.
- **Errors:** `KY_E_GONE`, `KY_E_NOT_FOUND` (no such body), `KY_E_INVALID_ARG` (scale not above 0); and the guard's.

### `creature_body_play`

Plays a clip of the body by name from a start time. `KY_BODY_LOOP` loops it, otherwise it holds its last pose; `fade_ms` cross-fades from the
clip before (0 at once).

- **C:** `KyubuResult creature_body_play(KyubuModHandle self, KyubuCreature c, const char* clip, float start_ms, uint32_t flags, float fade_ms)`.
- **Lua:** `kyubu.game.creature_body_play(c, clip, {start = 0, loop = false, fade = 0})`.
- **Side:** both.
- **Errors:** `KY_E_GONE`, `KY_E_NOT_FOUND` (no body attached, or no such clip), `KY_E_INVALID_ARG`; and the guard's.

### `creature_body_offset`

Sets the offset of one pose value, added to the clip's, in a weight group (0 to 7). Part 0 to 5 is root, body, head, hand_r, hand_l, tail; channel
0 is pos, 1 rot. `v` NULL clears every offset.

- **C:** `KyubuResult creature_body_offset(KyubuModHandle self, KyubuCreature c, uint32_t part, uint32_t channel, const float* v, uint32_t group)`.
- **Lua:** `kyubu.game.creature_body_offset(c, "head", "rot", {x, y, z}, group)` (part and channel by name); `kyubu.game.creature_body_offset(c)` clears.
- **Side:** both.
- **Errors:** `KY_E_GONE`, `KY_E_NOT_FOUND` (no body), `KY_E_INVALID_ARG`; and the guard's.

### `creature_body_weight`

Sets the weight (0 or more, normally 0 to 1) of an offset group; every group starts at 1.

- **C:** `KyubuResult creature_body_weight(KyubuModHandle self, KyubuCreature c, uint32_t group, float weight)`.
- **Lua:** `kyubu.game.creature_body_weight(c, group, weight)`.
- **Side:** both.
- **Errors:** `KY_E_GONE`, `KY_E_NOT_FOUND` (no body), `KY_E_INVALID_ARG`; and the guard's.

### `creature_body_read`

Reads the playing clip (index, time, fade left, loop) and the markers passed since the last read.

- **C:** `KyubuResult creature_body_read(KyubuModHandle self, KyubuCreature c, KyubuBodyState* state, KyubuBodyMarker* markers, uint32_t cap, uint32_t* n)`.
- **Lua:** `kyubu.game.creature_body_read(c)` returns `{clip =, time =, fade_left =, loop =, markers = {"name", ...}}`, or `nil` and the reason.
- **Side:** both.
- **Errors:** `KY_E_GONE`, `KY_E_NOT_FOUND` (no body), `KY_E_INVALID_ARG`; and the guard's.

### `creature_body_point`

The world point in blocks (x east, y north, z up) of a point `p` in the voxels of a piece's model, for the playing pose (`clip` NULL) or for a clip
alone at `t_ms`, at the creature's place and yaw (`body_yaw`).

- **C:** `KyubuResult creature_body_point(KyubuModHandle self, KyubuCreature c, const char* piece, const float* p, const char* clip, float t_ms, float* out)`.
- **Lua:** `kyubu.game.creature_body_point(c, piece, {x, y, z}, clip, t_ms)` returns `x, y, z`, or `nil` and the reason.
- **Side:** both, so the server can place an attack on the rig.
- **Errors:** `KY_E_GONE`, `KY_E_NOT_FOUND` (no body, no such piece or clip), `KY_E_INVALID_ARG`; and the guard's.

### `creature_body_rate`

Sets the speed the clips of a creature's body run at: 1 as written (the start), 0 holds the pose, 8 at most. A clip ends and passes its markers at
their times divided by the rate; a clip that is fading out runs at the same rate, and the cross-fade itself keeps its real time. The rate is the
body's: it stays through `creature_body_play` until it is set again. A walk clip played at the creature's speed over the clip's own keeps the feet
in step with the ground.

- **C:** `KyubuResult creature_body_rate(KyubuModHandle self, KyubuCreature c, float rate)`.
- **Lua:** `kyubu.game.creature_body_rate(c, rate)`.
- **Side:** both.
- **Errors:** `KY_E_GONE`, `KY_E_NOT_FOUND` (no body), `KY_E_INVALID_ARG` (a rate outside 0 to 8); and the guard's.

### `creature_body_fill`

Sets the least ambient light of a creature's body, so that its sides away from a lamp stay readable in a dark place. 0 is the game's lighting
(the start), 1 is full. It is a floor: where the sun and ambient are already brighter, nothing changes. Only the body's draw is affected, not
the terrain round it. Attaching a body again clears it.

- **C:** `KyubuResult creature_body_fill(KyubuModHandle self, KyubuCreature c, float fill)`.
- **C++:** `kyubu::Mod::creature_body_fill(c, fill)`.
- **Side:** client.
- **Errors:** `KY_E_GONE`, `KY_E_NOT_FOUND` (no body), `KY_E_INVALID_ARG` (a fill outside 0 to 1); and the guard's.

### `item_define`

Gives an item kind of this mod its own name and model. A key is a `type`, a `sub_type` and an optional `material` (`KY_ITEM_MATERIAL_ANY`, -1, fits every
material; a definition for the exact material wins). Wherever the game names or draws an item of that key (the bags, the tooltip, the "received" line,
the ground, the cursor) it shows the mod's name and model. Only a consumable (type 1) with `sub_type` 10 or more (0 to 9 are the game's) and a pet item
(type 19, any `sub_type`: for a pet the name is what follows the game's "Pet: ", and the model is its icon) can be defined. `name` is printable ASCII, 1 to
40 characters, or NULL to keep the game's; `model` is a `kyubu:models` id of the caller's namespace (`<mod id>:<name>`, added with `registry_add`) or NULL to
keep the game's. The id is looked up on each draw, so the numbers a world's id map changes are followed. A mod can call it at any time; the detours go in at
the first call. Another mod's key is not taken; the same mod may define a key again to change it.

- **C:** `KyubuResult item_define(KyubuModHandle self, const KyubuItemDef* def)`.
- **C++:** `kyubu::Mod::item_define(type, sub_type, material, name, model)`.
- **Lua:** `kyubu.game.item_define{type =, sub_type =, material =, name =, model =}`.
- **Side:** client (the server never names or draws an item; its twin is not mapped).
- **Errors:** `KY_E_SIDE`, `KY_E_UNAVAILABLE` (a mapping is missing), `KY_E_INVALID_ARG` (a key the game names, a type other than 1 and 19, a bad name or model, a short def),
  `KY_E_NAMESPACE` (a model of another mod), `KY_E_CONFLICT` (the key is held by another mod).

### `item_on_use`

Sets the use callback of an item kind this mod defined with `item_define`, with exactly the same `type`, `sub_type` and `material`. Using such a consumable
(the quick-item key, a click in the bags, the ring menu: every caller of the game's `useItem`) runs `fn` on the game thread instead of the game's eat or
drink action, after the game's own stun test: a stunned player uses nothing and `fn` does not run. `fn(use, user)` gets a `KyubuItemUse` (`type`,
`sub_type`, `material`, `level`, and `count`, the items in the stack before the use) and returns nonzero to take one item from the stack, 0 to leave it; the
stack is cleared the game's way when it was the last. The callback may call the game API, with the limits of the game thread. One callback per key; a later
call replaces it; `fn` NULL removes it. A Lua reload of the mod drops its items and with them the callbacks. Only consumables (type 1) are used from the
bags, so only they take a callback.

- **C:** `KyubuResult item_on_use(KyubuModHandle self, int32_t type, int32_t sub_type, int32_t material, KyubuItemUseFn fn, void* user)`.
- **C++:** `kyubu::Mod::item_on_use(type, sub_type, material, fn, user)`.
- **Lua:** `kyubu.game.item_on_use({type = 1, sub_type =, material =}, function(use) return true end)`; `use` is `{type, sub_type, material, level, count}`;
  the function returns true to take one; `nil` for the function removes the callback.
- **Side:** client (the server never uses an item from a bag; its twin is not mapped).
- **Errors:** `KY_E_SIDE`, `KY_E_UNAVAILABLE` (the `item_use` primitive's mapping is missing), `KY_E_INVALID_ARG` (a type other than 1, a number out of range),
  `KY_E_NOT_FOUND` (this mod defined no such key), `KY_E_CONFLICT` (the key is held by another mod).

### `world_drop_item`

Drops an item on the ground with the game's own drop (`cube::World::dropItem`): it falls to the solid block below `pos`, is saved with its zone, reaches joined
clients and is picked up with the interact key. It must run inside a World step (`sim.world_step`, or later in the same step), because the drop adds the zone
to the step's changed-zone set, which the loader keeps from `cube::World::worldStepSite`; outside a step it is refused with `KY_E_PHASE`. The game picks the
item's rotation and scale. `pos` is three `int64` units (65,536 to the block); the zone of `pos` must be loaded.

- **C:** `KyubuResult world_drop_item(KyubuModHandle self, const KyubuItem* item, const int64_t* pos)` (the item as `creature_give_item` takes it).
- **C++:** `kyubu::Mod::world_drop_item(item, pos)`.
- **Lua:** `kyubu.game.world_drop_item(item, x, y, z)` (the item table of `creature_give_item`; x, y, z whole units).
- **Side:** server (the side that owns the World's items: single-player's server side, or `Server.exe`; a joined client has none). Mapped for `Server.exe` since 2026-11-27.
- **Errors:** `KY_E_SIDE`, `KY_E_UNAVAILABLE`, `KY_E_PHASE` (not inside a step), `KY_E_INVALID_ARG` (a bad item or a NULL `pos`), `KY_E_NOT_FOUND` (the zone is not loaded).

### `creature_pet_item_get`

Reads the pet item of any creature (equipment slot 12 of `cube::CreatureData.equipment`) as this side's copy of the creature holds it: a joined client sees
other players' pet slots as the server sends them. An empty slot reads as `type` 0 with every other field 0. A read: no owner check, nothing written.

- **C:** `KyubuResult creature_pet_item_get(KyubuModHandle self, KyubuCreature c, KyubuItem* out)`; the caller sets `out->size = sizeof(KyubuItem)`.
- **C++:** `kyubu::Mod::creature_pet_item_get(c, &item)`: sets `item.size` itself.
- **Lua:** `kyubu.game.creature_pet_item_get(c)` or `c:pet_item()`: `{type, sub_type, rarity, material, modifier, level}`, or nil and the reason.
- **Side:** both (fields only, so `Server.exe` too).
- **Errors:** `KY_E_UNAVAILABLE` (the field mappings are missing), `KY_E_INVALID_ARG` (NULL or a too small `out`), `KY_E_NOT_FOUND` (the creature is gone).

### `creature_pet_item_equip`

Equips a pet item on the local player the way the game's own click on the pet slot does: the item in the slot, if any, goes into the bags with `inventory_add` (the whole
`ItemData`, so its upgrades and the name the game keeps in them survive; `creature_give_item` cannot carry them), then `item` is written to equipment slot 12. The game's World
step sees `equipment.pet != m_lastPetItem` and rebuilds the player's companion from the item, or creates one (`creature.pet_built`); no companion is created while the owner glides.
The game never refuses a pet for room: `inventory_add` appends a stack to a bag with no empty slot (the window scrolls), so there is no "bags full" result. `item` must be type 19.
Nothing changes on a refusal.

- **C:** `KyubuResult creature_pet_item_equip(KyubuModHandle self, KyubuCreature c, const KyubuItem* item)` (the item as `creature_give_item` takes it).
- **C++:** `kyubu::Mod::creature_pet_item_equip(c, item)`: sets `item.size` itself.
- **Lua:** `kyubu.game.creature_pet_item_equip(c, {type = 19, sub_type =, level =, rarity =, material =, modifier =})` or `c:equip_pet{...}`: true, or nil and the reason.
- **Primitive:** `pet_equip` (and `entity_state`'s `handles`).
- **Side:** client only, for the local player's slot and bags (the client's own data; the server reads the slot from the client's entity data). Cube.exe only for now.
- **Errors:** `KY_E_SIDE`, `KY_E_UNAVAILABLE`, `KY_E_INVALID_ARG` (a bad item, or a type other than 19), `KY_E_NOT_FOUND` (the creature is gone).
- **Since:** 1.5.

### `creature_combat_target`

Gives the id of the creature the game's combat AI targets for `c`, 0 for none. A pet (hostile type 5) whose owner is in the World takes what its owner has hit most (the largest
count in the owner's `hit_counts`, the first of a tie, only a creature still in the World); any other creature, or a pet whose owner is gone, takes the top of its `threat` map (a tie to
the later key), when that creature is in the World. It is worked out from the fields, so it answers while `c` is `rooted` (a rooted creature's AI step never picks). Not modelled: a
rider's pet (the owner in the ride-pet ability), which the game gives no target.

- **C:** `KyubuResult creature_combat_target(KyubuModHandle self, KyubuCreature c, int64_t* out)`.
- **C++:** `kyubu::Mod::creature_combat_target(c, &id)`.
- **Lua:** `kyubu.game.creature_combat_target(c)` or `c:combat_target()`: the id (0 for none), or nil and the reason.
- **Side:** server (the side that runs the combat AI).
- **Errors:** `KY_E_SIDE`, `KY_E_UNAVAILABLE`, `KY_E_INVALID_ARG` (a NULL `out`), `KY_E_NOT_FOUND` (the creature is gone).

### Creature kinds

A creature kind is a creature type of a mod's own, declared by `[[creature_kind]]` in its manifest ([mods.md](mods.md), "Creature kinds").
The loader gives each kind a type number from 156 to 255, above the game's own types, which the game stores, saves and replicates as any type:
a client knows what a creature is from the first update it gets, with no message from the mod.

- **Numbers.** By mod id, then kind id. A world keeps them in its id map (`Save/world_<name>.kyubu-idmap.json`): a kind added later takes a free
  number, and a removed kind's number stays reserved. `Server.exe` sends its numbers to each player who connects. A pet item holds a type in one
  byte, so 100 numbers serve all mods together; in a world whose map has none left a new kind has none and `creature_spawn` refuses it.
- **Look.** The game's appearance switch knows no number above 155, so the creature has no part models and the game draws nothing of its own. Its
  hit box is the kind's `size`, written at the spawn and again when the game rebuilds it as a companion. The creature has no name of its own:
  its name plate shows the kind's `name` where a creature of the game's shows its type, with the same colour, rank and name tag rules.
- **Body.** The loader puts the kind's `body` on the creature at its first draw, at the kind's `scale`, looping its `clip`; the mod attaches
  nothing. The [`creature_body_*`](#creature-bodies) calls work on such a creature at once, drawn yet or not. The models are bound at world enter,
  and each is drawn once out of sight in the first frame. A companion that comes back after its death gets its body again, and a creature whose
  type changes loses it. A type number that no mod of this game has is drawn empty and logged once.
- **Traits.** The game reads an unknown number as its default. With `like`, a kind answers as that type in these places only:

  | Trait | `like` gives |
  |---|---|
  | The boss rule: 20 times the kill experience, the stun chance, the walk speed, the boss fight, no dodging | yes, when the type is a boss (`dragon`) |
  | Riding, and the "Ridable" line of the pet item | yes, when the type can be ridden; [`pet_ride_rule`](#pet_ride_rule) takes a kind's number too |
  | The rider's seat | yes |
  | Combat stats the type's look gives: the damage of its bite or fists, and the extra armor and resistance of an unarmored creature | yes |

  The name in the companion bar and in "Pet: " is the kind's `name`. Not taken from `like`: the level range (the world generators never pick a
  kind), sounds and drops (the default), and the code that compares with one type number itself, such as the vanilla Dragon's flying and breathing
  attacks.

### `creature_kind_of`

The kind id of a creature.

- **C:** `KyubuResult creature_kind_of(KyubuModHandle self, KyubuCreature creature, char* buf, uint32_t cap)`.
- **C++:** `kyubu::Mod::creature_kind_of(c, buf, cap)`.
- **Lua:** `kyubu.game.creature_kind_of(c)`: the id; `nil` alone for a creature of a type of the game's; `nil` and the reason when the call fails.
- **Side:** both.
- **Primitive:** `creature_kinds` (and `handles`).
- **Errors:** `KY_E_NOT_FOUND` (a type of the game's, or of a kind no mod registers any more), `KY_E_BUFFER`, `KY_E_INVALID_ARG`, and the guard's
  ([Result codes](#result-codes)).
- **Since:** 1.7.

### `creature_kind_list`

The registered kinds, by id: call with `index` 0 and up until `KY_E_NOT_FOUND`.

- **C:** `KyubuResult creature_kind_list(KyubuModHandle self, uint32_t index, KyubuCreatureKind* out)`; set `out->size`. `number` is the kind's type
  in this world (0 when it has none), `like` a `cube::EntityType` value or -1, `box` in blocks.
- **C++:** `kyubu::Mod::creature_kind_list(index, kind)`.
- **Lua:** `kyubu.game.creature_kind_list()`: `{{id =, name =, number =, like =, box = {x, y, z}}, ...}`.
- **Side:** both.
- **Errors:** `KY_E_NOT_FOUND` (past the last), `KY_E_INVALID_ARG`.
- **Since:** 1.7.

### `creature_box_set`

Writes a creature's hit box (`appearance.scale`, in blocks, centred on the position), the value `creature_state_get` returns as `box` and `creature_state_set` never writes. Each side
must be 0.05 to 64 (NaN is refused). The game may reset a pet's box when it rebuilds it, so a mod writes it again on `creature.pet_built`. The feet stay at `pos z - box z / 2`, so a
taller box on the ground needs a position write as well.

- **C:** `KyubuResult creature_box_set(KyubuModHandle self, KyubuCreature c, const float* box)`; `box` is {x, y, z}.
- **C++:** `kyubu::Mod::creature_box_set(c, box)`.
- **Lua:** `kyubu.game.creature_box_set(c, x, y, z)` or `c:set_box(x, y, z)`: true, or nil and the reason.
- **Side:** both; the owner check of `creature_state_set` (a mod writes the creatures its own side owns).
- **Errors:** `KY_E_SIDE`, `KY_E_UNAVAILABLE`, `KY_E_INVALID_ARG` (a NULL `box`, a side outside the range), `KY_E_NOT_FOUND` (the creature is gone).
- **Since:** 1.5.

### `pet_ride_rule`

Sets (or, with `fn` NULL, removes) this mod's rule for the pets whose entity type is `entity_type` (19 to 255). The game decides whether the local player may ride a pet with
one function, `is_pet_race(race)`, which the "[R] Ride" prompt, every riding step (false ends the ride) and the pet item tooltip's "Ridable" line call. The loader detours it:
the game's own yes stands, and where the game says no, the rule of that race is asked and its yes makes the answer yes everywhere (prompt, step and tooltip). The rule gets
`{size, race, pet, pet_id}`: the local player's companion of that race (a pet creature whose owner is the local player), as a handle good for the call, and its id; both 0 when
there is none (e.g. a companion not built yet, or the tooltip of a bagged pet item). It returns nonzero for yes; 0 leaves the game's answer (no). The game's other conditions
stay: at least one point of Pet Riding, the local player's own pet, hostile type pet, hp not below 0. A mod's rules end with the mod (a reload); one mod holds a type.
(Where the pet is level 50 or more, say, the rule reads the pet it is given: `creature_pet_item_get` on the owner has the level.)

- **C:** `KyubuResult pet_ride_rule(KyubuModHandle self, int32_t entity_type, KyubuRideRuleFn fn, void* user)`; `int32_t fn(const KyubuRideQuery*, void*)`.
- **C++:** `kyubu::Mod::pet_ride_rule(type, fn, user)`.
- **Lua:** `kyubu.game.pet_ride_rule(type, fn)` with `fn({race, pet_id, pet})` returning true to allow it (`pet` absent when there is no companion of that race); `fn` nil removes it.
- **Primitive:** `pet_ride` (and `handles` for the `pet` handle). **Side:** client only. Cube.exe only for now.
- **Errors:** `KY_E_SIDE`, `KY_E_UNAVAILABLE`, `KY_E_INVALID_ARG` (a type outside 19 to 255), `KY_E_CONFLICT` (another mod holds the type).
- **Since:** 1.5.

### `creature_stamina_get`

Reads the player's stamina, 0 to 1: the HUD's stamina bar, drawn while it is below 1, which climbing, gliding fast, swimming and the dodge spend. It is not the riding stamina, the drops
under the pet. The game neither saves it nor sends it to other players.

- **C:** `KyubuResult creature_stamina_get(KyubuModHandle self, KyubuCreature c, float* out)`. **C++:** `kyubu::Mod::creature_stamina_get(c, &value)`. **Lua:** `kyubu.game.creature_stamina_get(c)`.
- **Primitive:** `creature_stamina`. **Side:** client only. Cube.exe only for now.
- **Errors:** `KY_E_SIDE`, `KY_E_UNAVAILABLE`, `KY_E_GONE`, `KY_E_INVALID_ARG` (a NULL `out`).
- **Since:** 1.5.

### `creature_stamina_set`

Writes the player's stamina, 0 to 1, for a creature the client side owns. The game's step refills it at 0.1 a second unless the creature is gliding or on a wall, so a mod that holds a value
writes it every step.

- **C:** `KyubuResult creature_stamina_set(KyubuModHandle self, KyubuCreature c, float value)`. **C++:** `kyubu::Mod::creature_stamina_set(c, value)`. **Lua:** `kyubu.game.creature_stamina_set(c, value)`.
- **Primitive:** `creature_stamina`. **Side:** client only. Cube.exe only for now.
- **Errors:** `KY_E_SIDE`, `KY_E_UNAVAILABLE`, `KY_E_GONE`, `KY_E_INVALID_ARG` (outside 0 to 1, or NaN).
- **Since:** 1.5.

### `creature_list`

The creatures of the calling side's World, by ascending game id. A query narrows them: `hostile_mask` (bit n keeps
`hostile_type` n; 0 keeps every type) and `radius` in blocks from `pos` (world units; 0 is the whole World).

- **C:** `KyubuResult creature_list(KyubuModHandle self, const KyubuCreatureQuery* query, KyubuCreature* out, uint32_t cap, uint32_t* count)`. `query` may be NULL. Up to `cap` handles are written; `*count` is how many match. **C++:** `kyubu::Mod::creature_list(...)`. **Lua:** `kyubu.game.creature_list(query?)`, the whole list.
- **Primitive:** `entity_state`. **Side:** both, each its own World.
- **Errors:** `KY_E_UNAVAILABLE`, `KY_E_PHASE`, `KY_E_INVALID_ARG` (NULL `count`, NULL `out` with `cap` above 0, a short query, a radius that is not a number or below 0).
- **Since:** 1.6.

### `creature_threat_list`

Whom a creature is angry at: the entries of its threat map as this side holds it (`id` of the other creature, `value`
the threat), by ascending id. The game keeps entries of 0. The side that runs a monster has its map; a joined client's
copy says little.

- **C:** `KyubuResult creature_threat_list(KyubuModHandle self, KyubuCreature c, KyubuThreat* out, uint32_t cap, uint32_t* count)`. **C++:** `kyubu::Mod::creature_threat_list(...)`. **Lua:** `kyubu.game.creature_threat_list(c)`.
- **Primitive:** `creature_threat`. **Side:** both.
- **Errors:** `KY_E_UNAVAILABLE`, `KY_E_GONE`, `KY_E_INVALID_ARG`, `KY_E_INTERNAL`.
- **Since:** 1.6.

### `creature_threats_on`

The reverse: the creatures that hold threat for `target`. Each entry's `id` is the holder's, `value` the threat it
holds. `radius` (blocks from `target`; 0 for the whole World) limits the search. It walks every creature's map, so a
mod that polls it does so a few times a second, not every step.

- **C:** `KyubuResult creature_threats_on(KyubuModHandle self, KyubuCreature target, float radius, KyubuThreat* out, uint32_t cap, uint32_t* count)`. **C++:** `kyubu::Mod::creature_threats_on(...)`. **Lua:** `kyubu.game.creature_threats_on(c, radius?)`.
- **Primitive:** `creature_threat`. **Side:** both.
- **Errors:** `KY_E_UNAVAILABLE`, `KY_E_GONE`, `KY_E_INVALID_ARG`, `KY_E_INTERNAL`.
- **Since:** 1.6.

### `creature_threat_set`

Sets the threat `c` holds for the creature with game id `id`, adding the entry when it is missing, through the game's
own map. The calling side must own `c`.

- **C:** `KyubuResult creature_threat_set(KyubuModHandle self, KyubuCreature c, int64_t id, float value)`. **C++:** `kyubu::Mod::creature_threat_set(...)`. **Lua:** `kyubu.game.creature_threat_set(c, id, value)`.
- **Primitive:** `creature_threat`. **Side:** both; the owner of `c`.
- **Errors:** `KY_E_UNAVAILABLE`, `KY_E_GONE`, `KY_E_SIDE`, `KY_E_INVALID_ARG` (a value that is not finite).
- **Since:** 1.6.

### `creature_threat_erase`

Removes the entry `c` holds for `id` with the game's own erase. The calling side must own `c`.

- **C:** `KyubuResult creature_threat_erase(KyubuModHandle self, KyubuCreature c, int64_t id)`. **C++:** `kyubu::Mod::creature_threat_erase(...)`. **Lua:** `kyubu.game.creature_threat_erase(c, id)`.
- **Primitive:** `creature_threat`. **Side:** both; the owner of `c`.
- **Errors:** `KY_E_UNAVAILABLE`, `KY_E_GONE`, `KY_E_SIDE`, `KY_E_NOT_FOUND` (no entry).
- **Since:** 1.6.

### `creature_hp_multiplier_set`

Sets the factor of a creature's maximum health (`creature_get`'s `hp_multiplier`). The factor is not 1 for an ordinary
creature (a spawned slime and a companion have 100): scale the value read. `hp` is not changed, and the game
may write the field again when it rebuilds the creature. The calling side must own the creature.

- **C:** `KyubuResult creature_hp_multiplier_set(KyubuModHandle self, KyubuCreature c, float multiplier)`. **C++:** `kyubu::Mod::creature_hp_multiplier_set(...)`. **Lua:** `kyubu.game.creature_hp_multiplier_set(c, m)`.
- **Primitive:** `creature_detail`. **Side:** both; the owner.
- **Errors:** `KY_E_UNAVAILABLE`, `KY_E_GONE`, `KY_E_SIDE`, `KY_E_INVALID_ARG` (not above 0 and at most 1,000,000).
- **Since:** 1.6.

### `creature_name_get`

A creature's name as this side holds it, up to 16 bytes; `""` for none.

- **C:** `KyubuResult creature_name_get(KyubuModHandle self, KyubuCreature c, char* out, uint32_t cap)`; 17 bytes always fit. **C++:** `kyubu::Mod::creature_name_get(...)`. **Lua:** `kyubu.game.creature_name_get(c)`.
- **Primitive:** `creature_name`. **Side:** both.
- **Errors:** `KY_E_UNAVAILABLE`, `KY_E_GONE`, `KY_E_INVALID_ARG` (NULL `out`, or a `cap` the name does not fit).
- **Since:** 1.6.

### `creature_name_set`

Writes a creature's name, at most 15 bytes, to this side's copy. A local player's name is also what the game saves in
the character. The calling side must own the creature.

- **C:** `KyubuResult creature_name_set(KyubuModHandle self, KyubuCreature c, const char* name)`. **C++:** `kyubu::Mod::creature_name_set(...)`. **Lua:** `kyubu.game.creature_name_set(c, name)`.
- **Primitive:** `creature_name`. **Side:** both; the owner.
- **Errors:** `KY_E_UNAVAILABLE`, `KY_E_GONE`, `KY_E_SIDE`, `KY_E_INVALID_ARG` (NULL or longer than 15 bytes).
- **Since:** 1.6.

### `creature_equipment_get`

The item in equipment slot 0 to 12 of any creature (12 is the pet item), as this side's copy holds it. An empty slot
reads as type 0.

- **C:** `KyubuResult creature_equipment_get(KyubuModHandle self, KyubuCreature c, uint32_t slot, KyubuItem* out)`; set `out->size` first. **C++:** `kyubu::Mod::creature_equipment_get(...)`. **Lua:** `kyubu.game.creature_equipment_get(c, slot)`.
- **Primitive:** `pet_item`. **Side:** both; a read, so no owner check.
- **Errors:** `KY_E_UNAVAILABLE`, `KY_E_GONE`, `KY_E_INVALID_ARG` (a slot above 12, a NULL or short `out`).
- **Since:** 1.6.

### `creature_stats_get`

The numbers the game fights with, computed by its own functions: `damage` (level, multiplier and held weapons), `armor`
(taken off a physical hit), `resistance` (taken off a magic hit) and `riding_speed` (the speed factor of the Pet Riding
points, 0 with none; always 0 on `Server.exe`).

- **C:** `KyubuResult creature_stats_get(KyubuModHandle self, KyubuCreature c, KyubuCreatureStats* out)`; set `out->size` first. **C++:** `kyubu::Mod::creature_stats_get(...)`. **Lua:** `kyubu.game.creature_stats_get(c)`, `{damage, armor, resistance, riding_speed}`.
- **Primitive:** `creature_stats`. **Side:** both; a read, so no owner check.
- **Errors:** `KY_E_UNAVAILABLE`, `KY_E_GONE`, `KY_E_INVALID_ARG` (a NULL or short `out`), `KY_E_INTERNAL`.
- **Since:** 1.6.

### `creature_is_enemy`

Whether the game counts two creatures as enemies, with the test its combat AI picks targets by. A creature that already
holds threat for another may fight it whatever this says.

- **C:** `KyubuResult creature_is_enemy(KyubuModHandle self, KyubuCreature a, KyubuCreature b, int32_t* out)`. **C++:** `kyubu::Mod::creature_is_enemy(...)`. **Lua:** `kyubu.game.creature_is_enemy(a, b)`, a boolean.
- **Primitive:** `creature_enemy`. **Side:** both.
- **Errors:** `KY_E_UNAVAILABLE`, `KY_E_GONE`, `KY_E_INVALID_ARG` (NULL `out`), `KY_E_INTERNAL`.
- **Since:** 1.6.

### `creature_xp_add`

Gives a creature experience and runs the game's level-up: each level taken raises the level and fills the hp. A mod that
hooks the game's level-up (its own XP table) is run by it.

- **C:** `KyubuResult creature_xp_add(KyubuModHandle self, KyubuCreature c, int32_t amount)`. **C++:** `kyubu::Mod::creature_xp_add(...)`. **Lua:** `kyubu.game.creature_xp_add(c, amount)`.
- **Primitive:** `creature_xp`. **Side:** both; the owner of `c` (a player: its client).
- **Errors:** `KY_E_UNAVAILABLE`, `KY_E_GONE`, `KY_E_SIDE`, `KY_E_INVALID_ARG` (below 1, an overflow, a creature without a level).
- **Since:** 1.6.

### `creature_max_hp_rule`

A rule over the game's maximum health: every time the game asks for a creature's maximum health, each mod's rule is
given the result so far and returns the one to use. A result that is not finite or not above 0 is ignored. One rule per
mod; NULL removes it. The rules run on whatever thread asks, the render included, with plain values
(`KyubuMaxHpQuery`: id, entity type, level, hostile type, health factor): a rule must be quick and must not call the
Kyubu API. The creature's `hp` is not changed. In single-player `Cube.exe` one rule covers both Worlds.

- **C:** `KyubuResult creature_max_hp_rule(KyubuModHandle self, KyubuMaxHpRuleFn fn, void* user)`. **C++:** `kyubu::Mod::creature_max_hp_rule(...)`. **Lua:** none (the game asks from several threads).
- **Primitive:** `creature_max_hp`. **Side:** both. On a joined game give it to the client and the server.
- **Errors:** `KY_E_UNAVAILABLE`, `KY_E_FAULTED`.
- **Since:** 1.6.

### `creature_name_tag_rule`

A rule over the second line of the name tag of the creature on the crosshair (the kind, such as "Slime" or "Dog +2").
The rule is given the line as the game or an earlier rule made it and may return another. One rule per mod; NULL removes
it. It runs on the main thread every frame the tag is shown.

- **C:** `KyubuResult creature_name_tag_rule(KyubuModHandle self, KyubuNameTagFn fn, void* user)`. **C++:** `kyubu::Mod::creature_name_tag_rule(...)`. **Lua:** `kyubu.game.creature_name_tag_rule(function(text, tag) return text end)`; `tag` is `{id, creature}`; return nothing to leave the line.
- **Primitive:** `creature_name_tag`. **Side:** client only. `Cube.exe` only.
- **Errors:** `KY_E_UNAVAILABLE`, `KY_E_SIDE`, `KY_E_FAULTED`.
- **Since:** 1.6.

### `creature_give_item`

Puts an item into a creature's bags (its inventory), the way loot does: with the game's own insert.

- **C:** `KyubuResult creature_give_item(KyubuModHandle self, KyubuCreature c, const KyubuItem* item)`. Set
  `item->size` first. `KyubuItem` has `type` (1 to `KY_ITEM_TYPE_MAX`, 3 is a weapon), `sub_type`, `rarity` (0 to 4),
  `material`, `modifier` (the seed of the stat roll) and `level` (1 to 32767).
- **C++:** `KyubuResult kyubu::Mod::creature_give_item(KyubuCreature c, KyubuItem item)`: sets `item.size` itself.
- **Lua:** `kyubu.game.creature_give_item(c, {type =, sub_type =, level =, rarity =, material =, modifier =})`, or
  `c:give_item{...}`, returns `true`, or `nil` and the reason. Only `type` is required; the other fields default to 0,
  and `level` to 1. A field of the wrong type or range raises.
- **Primitive:** `items` (and `entity_state`'s `handles`).
- **Side:** client only, for the local player's bags, in single-player and on a client joined to a server (the bags are the client's own: the server never sees them). Cube.exe only for now: on `Server.exe` the primitive is
  unavailable ("not mapped for Server.exe yet").
- **What the game does:**
  - `level` is the item's stored level; the game shows its power (stored 21 is power 51, stored 1981 is power 100).
  - Coins (`type` 12) go to the coin counter, not a slot: `material` 10 is copper, 12 silver, 11 gold, and `level` is the
    amount.
  - The other stackable types (`type` 0x0B with sub_type 0x0E, 0x14, 0x15, 0x17, 0x18 and 0x19) take `level` as
    the quantity, and the game stores level 1.
  - Everything else goes into the first empty slot of the bag the type belongs to, and a bag with no empty slot grows.
  - An inventory window that is already open shows the item when it is opened again.
- **Errors:** `KY_E_INVALID_ARG` (`item` NULL, `size` too small, `type`, `rarity` or `level` out of range, or coins
  with another material; the log names the field and nothing is added), `KY_E_GONE`, `KY_E_SIDE` (a creature the
  server side owns); and the guard's ([Result codes](#result-codes)).
- **Since:** 1.1.

```lua
local player = kyubu.game.creature_player()
player:give_item{ type = 3, sub_type = 17, level = 21, rarity = 2 }    -- a weapon (stored level 21: power 51)
player:give_item{ type = 12, material = 11, level = 500 }              -- 500 gold coins
```

### `creature_find`

The creature with a game id, as a handle on the calling side. The server side has no handle of the player (only the
client side has, [`creature_player`](#creature_player)), so a client script sends `creature_get`'s `id` over a channel
and the server side finds the creature with it: the `owner` of a companion, for one.

- **C:** `KyubuResult creature_find(KyubuModHandle self, int64_t id, KyubuCreature* out)`: the handle in `out` (0
  when the call fails).
- **C++:** `KyubuResult kyubu::Mod::creature_find(int64_t id, KyubuCreature& out)`.
- **Lua:** `kyubu.game.creature_find(id)` returns the creature object, or `nil` and the reason.
- **Primitive:** `entity_state` (and `handles`).
- **Side:** both. The handle belongs to the calling side, and a creature the other side owns (the player, seen from
  the server side) can be read and named as an `owner`, not changed.
- **Errors:** `KY_E_NOT_FOUND` (this side's World has no creature with that id; one spawned during the current World
  step enters the map after it), `KY_E_INVALID_ARG` (`out` is NULL); and the guard's ([Result codes](#result-codes)).
- **Since:** 1.1.

```lua
-- client side: send the player's id; server side: find the player and spawn a companion for it
local id = kyubu.game.creature_player():get().id
kyubu.channel.send("my_mod:pet", kyubu.channel.SERVER, { owner = id })
-- server side
local owner = kyubu.game.creature_find(msg.owner)
```

### `creature_spawn`

Builds a creature the way the game builds its own run-time creatures (the recipe in
[`primitives.md`](../mapping/atlas/primitives.md), Spawn): the id is the game's rule (the lowest id, but not above 0,
minus 1), then the game's allocator, the creature's constructor, the fields, `hp` set to the game's max hp, the type's
look (a random variation), and the game's creature-map insert. The game treats it like its own: it removes the
creature when its hp reaches 0 or when it is left behind, and its handle then reports `KY_E_GONE`. By default it has
no behaviour and stands still; the other kinds give it one of the game's own behaviours (recipe step 8), a sequence
of the classes the game builds for that kind, each built with the game's constructor:

| Kind | The sequence | What the creature does |
|---|---|---|
| `KY_SPAWN_STILL` (0) | none | stands still |
| `KY_SPAWN_MONSTER` (1) | combat, look at player, random walk | the zone default of a monster: it fights (its hostile type decides whom: a hostile creature comes to the player and hits it), turns towards the player within about 9 blocks, and wanders |
| `KY_SPAWN_FRIENDLY` (2) | combat, look at player, random walk | turns towards the player, wanders, and fights the creatures that are hostile to it when they come close (the hostile type decides who those are: a creature of the player's side, type 2, 3 or 5, fights the hostile ones, type 1, and no one else) |
| `KY_SPAWN_COMPANION` (3) | combat, companion | follows `owner` (2 to 3 blocks, over any distance) and fights what its owner fights, as a pet or a summon does; needs `owner`, whose id the creature also keeps (`parent_owner`), as the game's pet and summon store it. Type 3 is a summon (a name and a talk prompt), type 2 a nameless creature of the player's side. Do not use type 5 (the game's pet) for a spawn: the game kills a type-5 creature that is not the one pet its owner has registered (the owner's creature holds the pet's id at +0x11C8, and the check is at 0x60D441), so a spawned type-5 creature disappears within a few seconds |
| `KY_SPAWN_GUARD` (4) | combat, walk path | fights and walks the waypoints of `path` in turn; needs `path` |
| `KY_SPAWN_DEFAULT` (5) | as the game would | what the game gives a creature nobody chose a behaviour for: the zone default (the monster's) and, for a target (hostile type 6), nothing |

The game has no rule that gives a behaviour by entity type: its region generators choose one per spawn, and the zone
default covers a spawn without one, so `KY_SPAWN_DEFAULT` follows the hostility only. The game's other per-kind
exception (no walk for some classes) is not applied. The behaviour's objects belong to the creature: the game frees
only the sequence's own block when the creature goes, so the children (and a path's waypoints) stay allocated, a small
leak per creature that the game has with its own.

A creature that wanders (friendly, monster, default) has no leash, because `SpawnLocationBehavior` is not wired: after
a few minutes it may walk away in a straight line, and the game removes it when it is far from the player (probe
`entity-spawner-behaviors`: two friendly slimes walked to about 215 blocks and were gone). A hostile creature fights
the player only when its hostile type says so (type 1); the same behaviour on a friendly one (type 2) stands next to the
player and does no harm.

- **C:** `KyubuResult creature_spawn(KyubuModHandle self, const KyubuSpawn* spawn, KyubuCreature* out)`: the new
  creature's handle in `out` (0 when the call fails). Set `spawn->size` to `sizeof(KyubuSpawn)`.

  | Field | Type | Unit |
  |---|---|---|
  | `entity_type` | `uint32_t` | a `cube::EntityType` value: exactly the values [`game_enum`](#game_enum) lists; 0 with a `kind` |
  | `hostile_type` | `uint8_t` | a `cube::HostileType` value other than 0 (a player): 1 hostile, 2 friendly, 3 named friendly (it has a name and a talk prompt), 5 pet (accepted, but the game removes a spawned one: see `KY_SPAWN_COMPANION`), 6 target |
  | `behavior` | `uint8_t` | `KY_SPAWN_STILL` (0), `KY_SPAWN_MONSTER` (1), `KY_SPAWN_FRIENDLY` (2), `KY_SPAWN_COMPANION` (3), `KY_SPAWN_GUARD` (4) or `KY_SPAWN_DEFAULT` (5), as above |
  | `reserved` | `uint16_t` | 0 |
  | `level` | `int32_t` | 1 or more |
  | `pos[3]` | `int64_t` | world units: 65,536 per block; x east, y north, z up |
  | `body_yaw` | `float` | facing, degrees counter-clockwise from north (+y) |
  | `path_count` | `uint32_t` | `KY_SPAWN_GUARD`: the number of waypoints in `path`, 1 to `KY_SPAWN_PATH_MAX` (64); ignored for the other kinds |
  | `owner` | `KyubuCreature` | `KY_SPAWN_COMPANION`: a handle, on the spawning (server) side, of the creature to follow: one it spawned, or any creature [`creature_find`](#creature_find) gives it (the player); the behaviour keeps its game id. Ignored for the other kinds |
  | `path` | `const int64_t (*)[3]` | `KY_SPAWN_GUARD`: `path_count` waypoints in world units (x east, y north, z up); ignored for the other kinds |
  | `quest` | `uint32_t` | 1.5: `KY_SPAWN_QUEST_NONE` (0) or `KY_SPAWN_QUEST_DUNGEON` (1): the creature is the target of a dungeon quest, as a vanilla dungeon's guards are. Its death by a player's hit completes the dungeon quest of the area holding `quest_zone`, with the game's rewards, while that area has one (the game gives two areas of a region a quest each day). Read only when `size` covers it: a 1.1 caller's 64-byte struct leaves it out |
  | `quest_zone[2]` | `int32_t` | 1.5, `KY_SPAWN_QUEST_DUNGEON`: the zone (x, y; 256 blocks a side, 0 to 65535) of the dungeon, e.g. the zone of a site a `vanilla_dungeon` structure claims |
  | `kind` | `const char*` | 1.7: a [creature kind](#creature-kinds) (`"my_mod:serpent"`), or NULL. The creature gets the kind's type number and box, and its plate the kind's name. Read only when `size` covers it and `reserved2` |
  | `reserved2` | `uint32_t` | 1.7: 0 |

- **C++:** `KyubuResult kyubu::Mod::creature_spawn(KyubuSpawn spawn, KyubuCreature& out)`: sets `spawn.size` itself.
- **When:** outside a World step the creature is in the creature map when the call returns. Inside a step (code the
  step calls, such as a hook) it is built at once and enters the map after the step; its handle works in between,
  and two spawns in one step get different ids.
- **Lua:** `kyubu.game.creature_spawn{ type = 37, hostile = 1, level = 5, pos = {x, y, z}, yaw = 90 }` returns the
  creature object, or `nil` and the reason. `pos` is `{x, y, z}` or `{x =, y =, z =}` (as `creature_get` gives it; a
  fraction of a unit is dropped); `yaw` is 0 when left out; `behavior`, when given, is `"still"` (the default),
  `"monster"`, `"friendly"`, `"companion"`, `"guard"` or `"default"`; `owner` is a creature object (a `"companion"`
  follows it) and `path` a list of points `{x, y, z}` or `{x =, y =, z =}` (a `"guard"` walks it); `quest_zone = {x, y}`
  makes it a dungeon quest's target (`KY_SPAWN_QUEST_DUNGEON`); `kind = "my_mod:serpent"` takes the place of `type`. A field of the wrong type raises.
- **Primitive:** `spawn` (and `entity_state`, `handles`; `behavior` too for any behaviour, `behavior_companion` for
  `KY_SPAWN_COMPANION` and `behavior_path` for `KY_SPAWN_GUARD`; `creature_kinds` for a kind; `spawn_quest` for a quest, refused whole with
  `KY_E_UNAVAILABLE` without it).
- **Side:** server only (`KY_E_SIDE` from the client side: a new creature belongs to the server side, and its handle
  is a server-side handle). A client-side script sends a channel message to its server side, and the server sends
  back the game id, not the handle.
- **Errors:** `KY_E_INVALID_ARG` (`spawn` or `out` NULL, or a field out of range: the reason names it, for example
  `entity_type is 999, not a value of cube::EntityType`; a companion without an `owner` fails with `owner required`
  and a guard without `path` with `path required`; nothing is built), `KY_E_NOT_FOUND` (no such `kind`, or this world has no number
  for it; nothing is built), `KY_E_GONE` (the `owner` no longer exists),
  `KY_E_UNAVAILABLE` (a kind whose primitive is, for example on `Server.exe` `behavior_path is unavailable: not
  mapped for Server.exe yet`; nothing is built), and the guard's
  ([Result codes](#result-codes)).
- **Since:** 1.1.

```lua
-- server side: a green slime two blocks north of a position
local slime, why = kyubu.game.creature_spawn{ type = 37, hostile = 1, level = 5,
                                              pos = {x = x, y = y + 2 * 65536, z = z}, yaw = 180 }
if not slime then kyubu.warn("no slime: " .. why) return end
kyubu.info("spawned " .. tostring(slime))
```

```cpp
KyubuSpawn s{};   // server side: the same slime from C++
s.entity_type = 37;
s.hostile_type = 1;
s.level = 5;
s.pos[0] = x, s.pos[1] = y + 2 * 65536, s.pos[2] = z;
s.body_yaw = 180;
KyubuCreature slime = 0;
if (KyubuResult r = mod.creature_spawn(s, slime); r != KY_OK) mod.warn("no slime: result %d", r);
```

### `ability_get`

Reads the ability a creature is in: its number, its registry id (vanilla or a mod's) and the milliseconds since it started.

- **C:** `KyubuResult ability_get(KyubuModHandle self, KyubuCreature c, KyubuAbilityInfo* out)`. Set `out->size` first.
  `KyubuAbilityInfo` has `number` (0 when the creature is in no ability), `elapsed_ms` (the creature's mode time) and
  `id` (a string of up to `KY_ABILITY_ID_MAX - 1` characters; empty for number 0 or for a number the registry has no
  name for).
- **Lua:** `kyubu.game.ability_get(c)`, or `c:ability()`, returns `{number =, id =, elapsed_ms =}`, or `nil` and the
  reason. `number == 0` means "in no ability".
- **Primitive:** `ability_state` (and `handles`).
- **Side:** both, for any creature the calling side has a handle of.
- **Errors:** `KY_E_INVALID_ARG` (`out` NULL, or `out->size` below 8), `KY_E_GONE`, `KY_E_SIDE` (a handle of the other
  side); and the guard's ([Result codes](#result-codes)).
- **Since:** 1.1.

```lua
local player = kyubu.game.creature_player()
local a = player:ability()
if a.number ~= 0 then kyubu.info(("%s for %d ms"):format(a.id, a.elapsed_ms)) end   -- "cubeworld:smash for 120 ms"
```

### `ability_cooldown`

The milliseconds of cooldown a creature has left for an ability: vanilla or a mod's, from the creature's own cooldown
map. A cooldown starts at the ability's first World step, so it reads 0 until then.

- **C:** `KyubuResult ability_cooldown(KyubuModHandle self, KyubuCreature c, uint32_t number, uint32_t* out_ms)`:
  `out_ms` is 0 when the creature has no cooldown for `number` (and when the call fails).
- **Lua:** `kyubu.game.ability_cooldown(c, ability)`, or `c:cooldown(ability)`, returns the milliseconds, or `nil` and
  the reason. `ability` is the number (0 to 255) or the id (`"demo:burst"`).
- **Primitive:** `ability_state` (and `handles`).
- **Side:** both, for any creature the calling side has a handle of.
- **Errors:** `KY_E_INVALID_ARG` (`out_ms` NULL, or `number` above 255), `KY_E_GONE`, `KY_E_SIDE`; and the guard's
  ([Result codes](#result-codes)).
- **Since:** 1.1.

### `ability_cooldown_set`

Sets the milliseconds of cooldown a creature has left for an ability; 0 gives the cooldown back. The creature's own
cooldown map is written when it has an entry for the number: the game makes one at the ability's first World step, and
this call makes none. On `Server.exe` it also sets when the server admits a remote player's start of that ability again
([abilities.md](abilities.md), "The server refuses what the player cannot afford"): an ability that gives its cooldown back
on the client (a fizzled charge) does the same in its server module, so the player's next start is not refused.

- **C:** `KyubuResult ability_cooldown_set(KyubuModHandle self, KyubuCreature c, uint32_t number, uint32_t ms)`.
- **Lua:** `kyubu.game.ability_cooldown_set(c, ability, ms)`, or `c:set_cooldown(ability, ms)`, returns `true`, or
  `nil` and the reason. `ability` is the number (1 to 255) or the id; `ms` a whole number from 0 to 3,600,000.
- **Primitive:** `ability_state` (and `handles`).
- **Side:** both, for a creature the calling side owns (the client side: the local player; on `Server.exe`, every
  creature).
- **Errors:** `KY_E_INVALID_ARG` (`number` 0 or above 255, `ms` above 3,600,000), `KY_E_GONE`, `KY_E_SIDE`; and the
  guard's ([Result codes](#result-codes)).
- **Since:** add-skills-unleashed-multiplayer 8.1 (appended last to `KyubuApi`).

```lua
-- Server.exe: a run that cast nothing gives its cooldown back, as the client did
on_end = function(ctx) if not ctx.state.cast then kyubu.game.ability_cooldown_set(ctx.creature, ctx.number, 0) end end
```

```lua
local left = kyubu.game.creature_player():cooldown("cubeworld:smash")
kyubu.info(("smash: %d ms left"):format(left))
```

### `ability_start`

Starts a **mod** ability on a creature, with the checks of a press of key 4 except the key. The step runner then runs
it: `on_start`, `on_step`, `on_end`, its mp taken once, its cooldown started by the game.

- **C:** `KyubuResult ability_start(KyubuModHandle self, KyubuCreature c, uint32_t number)`.
- **Lua:** `kyubu.game.ability_start(c, ability)` returns `true`, or `nil` and the reason (a refusal says why: `on
  cooldown: 3377 ms left`, `not enough mp`, `busy`). `ability` is the number or the id.
- **Primitive:** `ability_use` (the game's `modeInterruptible` and `canUseAbility`), with `ability_state` and the
  fourth slot's five primitives.
- **Side:** both, for a creature the calling side owns (on the client side, the local player; on the server side, the
  monsters of a single-player World), and only a creature the step runner serves (the local player, and monsters in
  single-player). On `Server.exe` the step runner exists (`ability_step`, `ability_stats`) but `ability_use` does not:
  there the call skips the `modeInterruptible` and `canUseAbility` checks and refuses only a creature already in a mode.
  A remote player's own start is not made by this call: the server admits it by itself (rank, cooldown, mp), see
  [abilities.md](abilities.md), "Limits".
- **What it checks, in this order:** the number is a defined mod ability; the creature is owned and served; its cooldown
  for the ability is 0; its mp is at least the ability's cost; the game's `modeInterruptible` allows a new ability;
  the game's `canUseAbility` allows it. Then it writes the ability's number to the creature's mode and 0 to its mode
  time, as the game's input does. It takes no mp and writes no cooldown: the first World step does.
- **Errors:** `KY_E_INVALID_ARG` (a number that is not a defined mod ability, a vanilla one too: the creature is
  unchanged), `KY_E_REFUSED` (the game state refuses: on cooldown, not enough mp, busy, or a creature the step runner
  does not serve; the reason is in the log and in Lua's second result), `KY_E_UNAVAILABLE` (the fourth slot or
  `ability_use` is not available on this build), `KY_E_GONE`, `KY_E_SIDE` (a creature the other side owns); and the
  guard's ([Result codes](#result-codes)).
- **Since:** 1.1.

```lua
local player = kyubu.game.creature_player()
local ok, why = kyubu.game.ability_start(player, "demo:burst")
if not ok then kyubu.info("burst refused: " .. why) end
```

### `ability_end`

Ends the creature's current mod ability. At the next safe point after the World step the mode is set to 0 and `on_end`
runs with the reason `cancelled`.

- **C:** `KyubuResult ability_end(KyubuModHandle self, KyubuCreature c)`.
- **Lua:** `kyubu.game.ability_end(c)` returns `true`, or `nil` and the reason.
- **Primitive:** `ability_state` (and `handles`), with the fourth slot's five primitives.
- **Side:** both, for a creature the calling side owns, as for [`ability_start`](#ability_start).
- **Errors:** `KY_E_NOT_FOUND` (the creature is in no mod ability, or only in a watched one: [abilities.md](abilities.md#watching-another-player)), `KY_E_UNAVAILABLE` (the fourth slot is not
  available), `KY_E_GONE`, `KY_E_SIDE`; and the guard's ([Result codes](#result-codes)). An ability started by
  `ability_start` that has not had its first World step is taken back at once, and no callback runs.
- **Since:** 1.1.

```lua
kyubu.game.ability_end(kyubu.game.creature_player())
```

### `ability_rank_get`

Reads the local player's rank in a mod ability: the number kept in `Save\characters.kyubu-abilities.json` next to the
game's character save, keyed by the character's slot and checked against its name. A character with no entry has rank 1.

- **C:** `KyubuResult ability_rank_get(KyubuModHandle self, uint32_t number, uint32_t* out_rank)`.
- **Lua:** `kyubu.game.ability_rank_get(ability)` returns the rank, or `nil` and the reason.
- **Primitive:** `ability_ranks`.
- **Side:** client only (`KY_E_SIDE` from the server side): the ranks are the local player's.
- **Errors:** `KY_E_INVALID_ARG` (not a defined mod ability: a vanilla one has no rank; or `out_rank` is `NULL`),
  `KY_E_UNAVAILABLE` (the ranks are not mapped for this build: the reason names the blocking entry, and every rank reads
  1), `KY_E_REFUSED` (no character is selected yet); and the guard's ([Result codes](#result-codes)).
- **Since:** 1.1.

```lua
local rank = kyubu.game.ability_rank_get("demo:burst")
```

### `ability_rank_set`

Sets that rank. The value is clamped to 0 up to the ability's `max_rank`, written to the ranks file at once, and slot "4"
follows within one frame: rank 0 empties the slot. The console does the same: `ability rank <id> [rank]`.

- **C:** `KyubuResult ability_rank_set(KyubuModHandle self, uint32_t number, uint32_t rank, uint32_t* out_rank)`;
  `out_rank` may be `NULL` and gets the rank stored.
- **Lua:** `kyubu.game.ability_rank_set(ability, rank)` returns the rank stored, or `nil` and the reason.
- **Primitive:** `ability_ranks`.
- **Side:** client only.
- **Errors:** as for [`ability_rank_get`](#ability_rank_get); `KY_E_REFUSED` also when the file could not be written (the
  rank then holds until the game exits).
- **Since:** 1.1.

```lua
kyubu.game.ability_rank_set("demo:burst", 3)
```

### `animation_define_from_text`

A call for dev mods (`add-ability-animation`; the standalone Animator does not call it): validates the text of a clip as
the loader validates an `.anim.toml` file and publishes it as the clip `<caller's id>:<name>` in a new registry snapshot,
with no file written. A clip of that id that a file gives is replaced for as long as the game runs: a scan of the files
(the dev poll, `anim reload`) does not read that file again. The next draw can use the clip, and `anim list` shows it.

- **C:** `KyubuResult animation_define_from_text(KyubuModHandle self, const char* name, const char* text, char* err, uint32_t err_cap)`;
  `name` is 1 to 64 characters of `a-z`, `0-9`, `_`, `-` and `.`. `err` may be `NULL`; a bad clip leaves its errors there,
  one per line, `<source>:<line>: <path>: <message>`, cut to `err_cap`.
- **C++:** `kyubu::Mod::animation_define_from_text(name, text, err, err_cap)`.
- **Lua:** `kyubu.game.animation_define_from_text(name, text)` returns `true`, or `nil` and the errors.
- **Primitive:** none: it holds no game memory.
- **Side:** client only.
- **Errors:** `KY_E_TRUST` (not full trust), `KY_E_DEV_ONLY` (not dev mode), `KY_E_SIDE` (the server side),
  `KY_E_INVALID_ARG` (a bad name, a bad text or a NULL pointer: the registry is unchanged).
- **Since:** 1.1.

### `animation_preview`

The preview clock: the local player is drawn in the pose of a clip at a time, whatever its real mode, until
`animation_preview_clear`. No ability starts, so no mp, cooldown or cast happens. A second call moves the clock. The loader's pose
provider reads the clock.

- **C:** `KyubuResult animation_preview(KyubuModHandle self, const char* clip_id, double t_ms)`; `t_ms` is 0 or more.
- **C++:** `kyubu::Mod::animation_preview(clip_id, t_ms)`.
- **Lua:** `kyubu.game.animation_preview(clip, t_ms)` returns `true`, or `nil` and the reason.
- **Primitive:** none.
- **Side:** client only.
- **Errors:** as for `animation_define_from_text`, and `KY_E_NOT_FOUND` (no such clip), `KY_E_INVALID_ARG` (a NULL id, or a
  `t_ms` below 0 or not finite).
- **Since:** 1.1.

### `animation_preview_clear`

Turns the preview clock off: the local player is drawn in the game's pose again. `KY_OK` when it was off.

- **C:** `KyubuResult animation_preview_clear(KyubuModHandle self)`.
- **C++:** `kyubu::Mod::animation_preview_clear()`.
- **Lua:** `kyubu.game.animation_preview_clear()` returns `true`.
- **Primitive:** none.
- **Side:** client only.
- **Errors:** as for `animation_define_from_text` without the argument errors.
- **Since:** 1.1.

```lua
kyubu.game.animation_define_from_text("slam", io.open("slam.anim.toml"):read("*a"))
kyubu.game.animation_preview("demo:slam", 240)
kyubu.game.animation_preview_clear()
```

### `ability_animation_bind`

Binds an animation clip to an ability: the ability is drawn with the clip while it runs (the clip format is in [animations.md](animations.md)). A clip is data, so every trust level may
call it for its own ability. The ability must exist: define it first with `ability_define`. One clip per ability: binding again
replaces the first. A binding works in any phase after the ability exists, so a dev tool can rebind while the game runs.
`kyubu.ability.define` does the same through its `anim` key, after the definition: a clip that is not there fails the call with
`nil` and the reason, and the ability stays defined, without a clip. A server side only records the binding, so that the registry
can give the clip's duration and markers.

- **C:** `KyubuResult ability_animation_bind(KyubuModHandle self, const char* ability_id, const char* clip_id)`.
- **C++:** `kyubu::Mod::ability_animation_bind(ability_id, clip_id)`.
- **Lua:** `kyubu.animation.bind(ability_id, clip_id)` returns `true`, or `nil` and the reason (any trust level; full-trust mods also have it as `kyubu.game.ability_animation_bind`); `anim = "<mod>:<clip>"` in `kyubu.ability.define`.
- **Primitive:** `animation_pose`, on the client side only (the call needs no World, so it works in the Register phase).
- **Side:** both.
- **Errors:** `KY_E_NAMESPACE` (another mod's ability), `KY_E_INVALID_ARG` (a vanilla ability, `kyubu:placeholder`, or a NULL
  argument), `KY_E_NOT_FOUND` (no such ability, or no such clip: the reason names the id), `KY_E_UNAVAILABLE` (client side: the
  pose provider's entries are not verified for this build; the reason is `game_available("animation_pose")`'s). Nothing changes on an error.
- **Since:** 1.1.

### `ability_animation_bind_for`

Binds an animation clip to an ability for one creature, named by its game id (`creature:get().id`): while that creature runs the
ability it is drawn with this clip, and its steps' markers come from it; every other creature keeps the ability's own clip
(`ability_animation_bind`). A Fire Mage's release clip after its charge is one: with the ability's clip rebound instead, every
other Fire Mage in sight would switch clips too. A NULL (Lua `nil`) clip drops the creature's binding. A binding lasts until it is
dropped, the creature is destroyed or the world is left. The checks are `ability_animation_bind`'s.

- **C:** `KyubuResult ability_animation_bind_for(KyubuModHandle self, const char* ability_id, uint64_t creature_id, const char* clip_id)`.
- **C++:** `kyubu::Mod::ability_animation_bind_for(ability_id, creature_id, clip_id)`.
- **Lua:** `kyubu.animation.bind_for(ability_id, creature_id, clip_id)` returns `true`, or `nil` and the reason (any trust level; full-trust mods also have it as `kyubu.game.ability_animation_bind_for`). A creature id that is not a whole number from 1 is a Lua error.
- **Primitive:** `animation_pose`, on the client side only, as for `ability_animation_bind`.
- **Side:** both; any thread.
- **Errors:** those of `ability_animation_bind`, and `KY_E_INVALID_ARG` for creature id 0. Nothing changes on an error.
- **Since:** 1.4 (appended after `creature_set_yaw`).

```lua
kyubu.ability.define("demo:slam", { duration_ms = 700, cooldown_ms = 6000, anim = "demo:slam" })
kyubu.animation.bind("demo:slam", "demo:slam_wide")   -- replaces it
```

### `ui_node_find`

Finds a node of the UI's scene tree by name. The tree is plasma's: one root node (named `root`) whose children are the HUD, the
menu panels, the start scene with the title logo and the other screens, all present from the first frame
([mapping/atlas/ui.md](../mapping/atlas/ui.md), "The title screen and the scene tree" lists what is in it). The walk is
depth-first in the order the nodes are drawn in, and names repeat (each of the logo's four letter layers has a `C`), so `nth`
counts the matches: 0 is the first.

```c
KyubuUiNode n = {0};
n.size = sizeof n;
if (api->ui_node_find(self, "cubeworld", 0, &n) == KY_OK) {
    /* n.node is the logo's address, n.children is 7, n.colour is {1, 1, 1, 1} */
}
```

- **C:** `KyubuResult ui_node_find(KyubuModHandle self, const char* name, uint32_t nth, KyubuUiNode* out)`. `out->size` is set by
  the caller; `KyubuUiNode` has `children`, `depth`, `node`, `parent` (addresses of `plasma::Node` objects, 0 for the root's
  parent), `colour` (RGBA of the node's display colour row, `1, 1, 1, 1` when it has none) and `name` (UTF-8, at most 63 bytes). Since 1.6 also
  `flags`: `KY_UI_NODE_VISIBLE` (its own visible switch), `KY_UI_NODE_WIDGET`, `KY_UI_NODE_TEXT`, `KY_UI_NODE_MESH` (Lua:
  `visible`, `widget`, `text`, `mesh`).
- **C++:** `kyubu::Mod::ui_node_find(name, nth, &out)`.
- **Lua:** `kyubu.game.ui_node_find(name, nth)` returns `{node, parent, name, children, depth, colour}`, or `nil` and the
  reason (full trust, as all of `kyubu.game`).
- **Primitive:** `ui`.
- **Side:** client only (Cube.exe). Main thread only: the call that draws and changes the tree; use `run_on_main_thread` from
  another thread. Any phase after the game controller has its engine (the first frame).
- **Errors:** `KY_E_NOT_FOUND` (fewer than `nth + 1` nodes have the name), `KY_E_PHASE` (the engine does not exist yet),
  `KY_E_INVALID_ARG` (a NULL `name`, a NULL `out` or an `out->size` below 8), `KY_E_UNSAFE` (not the main thread),
  `KY_E_SIDE` (the server side), `KY_E_UNAVAILABLE` (the `ui` primitive's entries are not verified for this build).
- **Since:** 1.1.
- **Limits:** the walk visits at most 20,000 nodes and goes 40 levels down; a node's first 256 children are walked.

### `ui_node_get`

Describes the node at an address: one a `KyubuUiNode` gave, or the `node` a hooked `plasma::D3D9Drawing::draw` call was given,
which is how a draw hook asks "which node is this?". The address is not trusted: it is read only through guarded reads and is
accepted only when the tree holds it (its parent links lead to the root and each node on the way is in its parent's child
list), so the address of a node that was freed is `KY_E_GONE`. The check costs a few reads, not a walk. Address 0 is the root.

- **C:** `KyubuResult ui_node_get(KyubuModHandle self, uintptr_t node, KyubuUiNode* out)`.
- **C++:** `kyubu::Mod::ui_node_get(node, &out)`.
- **Lua:** `kyubu.game.ui_node_get(node)` (nil is the root) returns the node table, or `nil` and the reason.
- **Primitive:** `ui`.
- **Side:** client only; main thread only.
- **Errors:** `KY_E_GONE` (the tree does not hold that address), `KY_E_PHASE`, `KY_E_INVALID_ARG`, `KY_E_UNSAFE`, `KY_E_SIDE`,
  `KY_E_UNAVAILABLE`, as for `ui_node_find`.
- **Since:** 1.1.

### `ui_node_child`

The `index`th child of a node, in drawing order, to walk a subtree without knowing its names (the logo's letters, a panel's
buttons). The node is located as `ui_node_get` locates it.

- **C:** `KyubuResult ui_node_child(KyubuModHandle self, uintptr_t node, uint32_t index, KyubuUiNode* out)`.
- **C++:** `kyubu::Mod::ui_node_child(node, index, &out)`.
- **Lua:** `kyubu.game.ui_node_child(node, index)` returns the node table, or `nil` and the reason.
- **Primitive:** `ui`.
- **Side:** client only; main thread only.
- **Errors:** `KY_E_NOT_FOUND` (`index` is past the last child, or past the first 256), and those of `ui_node_get`.
- **Since:** 1.1.

```lua
-- the letters of the logo's first layer, in order
local logo = kyubu.game.ui_node_find("cubeworld")
local layer = kyubu.game.ui_node_child(logo.node, 0)
for i = 0, layer.children - 1 do
  print(kyubu.game.ui_node_child(layer.node, i).name)   -- C U B E W O L R D
end
```

### `ui_node_game`

A node the game itself keeps, by the name of its `cube::GameController` field. The game builds its whole interface once, at
startup, so these nodes are there from the first frame. Some are not in the tree: the game keeps templates there to copy its
panels and buttons from, and the calls accept them and the nodes under them.

| Key | What it is |
|---|---|
| `life_bar`, `minimap`, `riding_bar`, `crosshair`, `land_name`, `landscape`, `info`, `quest_tag`, `small_quest_tag` | parts of the HUD: the player's life bar, the minimap, the riding bar, the crosshair, the region banner and the place name, the quest tags |
| `text_fx`, `wait` | the floating texts and the "please wait" panel |
| `start_scene`, `logo`, `picroma`, `start_menu_node` | the title screen, its logo, the studio's mark and the title menu |
| `character_select`, `world_select`, `world_create`, `options_panel` | the screens of the menus and the options panel |
| `character_name`, `server_name`, `world_seed`, `world_name` | the menus' text fields |
| `templates` | the hidden group the HUD's parts sit in |
| `blackwidget_template`, `creation_back_button` | the dark panel the game copies its frames from (outside the tree) and the creation screen's Back button, a grey plate button |

- **C:** `KyubuResult ui_node_game(KyubuModHandle self, const char* key, KyubuUiNode* out)`.
- **C++:** `kyubu::Mod::ui_node_game(key, &out)`.
- **Lua:** `kyubu.game.ui_node_game(key)` returns the node table, or `nil` and the reason.
- **Primitive:** `ui_write` (and `ui`).
- **Side:** client only (`Cube.exe`); main thread only.
- **Errors:** `KY_E_NOT_FOUND` (another name), `KY_E_PHASE` (the game has not made the node yet), `KY_E_INVALID_ARG`,
  `KY_E_SIDE`, `KY_E_UNSAFE`, `KY_E_UNAVAILABLE`.
- **Since:** 1.6.

### `render_get`

The game's Direct3D 9 device and the size of what the engine draws into, for a mod that is not inside a `render.*` event: a
hooked `plasma::D3D9Drawing::draw` call, or a task on the main thread. The device is the game's own and is not reference
counted: use it and do not `Release` it. A draw hook should read `plasma::D3D9Engine.world_view` through the `cubeworld/` headers
for the transform of the shape it is given, and draw its own triangles after the last node of the screen, not inside the
game's draw call (the atlas page [rendering](../mapping/atlas/rendering.md), "How a plasma shape is drawn", says why).

- **C:** `KyubuResult render_get(KyubuModHandle self, KyubuRenderData* out)`; `out->device` is an `IDirect3DDevice9*` and
  `out->width` and `out->height` the client size in pixels (the window's, not `options.cfg`'s).
- **C++:** `kyubu::Mod::render_get(&out)`.
- **Lua:** `kyubu.game.render_get()` returns `{device = address, width =, height =}`, or `nil` and the reason.
- **Primitive:** `ui`.
- **Side:** client only; main thread only.
- **Errors:** `KY_E_PHASE` (no device yet), `KY_E_INVALID_ARG` (a NULL `out`), `KY_E_UNSAFE`, `KY_E_SIDE`, `KY_E_UNAVAILABLE`.
- **Since:** 1.1.

### `ui_node_clone`

Copies a node and everything under it with the game's own clone, under `parent` (0: the root), drawn after the parent's other
children. The copy has its own shapes, transformations and widgets, so changing it leaves the source alone; it keeps no click
handlers, and a copy of a hidden node is hidden. There is no call to destroy a copy: hide it. The loader hides a mod's copies
when the mod is unloaded.

- **C:** `KyubuResult ui_node_clone(KyubuModHandle self, uintptr_t node, uintptr_t parent, uintptr_t* out)`.
- **C++:** `kyubu::Mod::ui_node_clone`.
- **Lua:** `kyubu.game.ui_node_clone(node, parent)` returns the copy's address, or `nil` and the reason.
- **Primitive:** `ui_write` (and `ui`).
- **Side:** client only (`Cube.exe`); main thread only.
- **Errors:** `KY_E_INVALID_ARG` (a NULL `out`, the root, or a parent that is the node or under it), `KY_E_GONE`, `KY_E_PHASE`, `KY_E_SIDE`, `KY_E_UNSAFE` (another thread, or inside a widget's draw), `KY_E_UNAVAILABLE`.
- **Since:** 1.6.

```lua
local g = kyubu.game
local back = g.ui_node_game("creation_back_button")
local button = g.ui_node_clone(back.node, g.ui_node_game("start_scene").node)
g.ui_node_set_visible(button, true)   -- the Back button is hidden here, so its copy is too
g.ui_node_set_text(button, nil, "News")
g.ui_node_transform_set(button, {left = 40, top = 200, width = 220, height = 50})
g.ui_node_on_click(button, function() kyubu.info("clicked") end)
```

### `ui_node_set_parent`

Moves a node under `parent` (0: the root) and draws it after the parent's other children. Giving the parent it already has
brings it to the front.

- **C:** `KyubuResult ui_node_set_parent(KyubuModHandle self, uintptr_t node, uintptr_t parent)`.
- **C++:** `kyubu::Mod::ui_node_set_parent`.
- **Lua:** `kyubu.game.ui_node_set_parent(node, parent)`.
- **Primitive:** `ui_write` (and `ui`).
- **Side:** client only (`Cube.exe`); main thread only.
- **Errors:** `KY_E_INVALID_ARG` (the root, or a parent that is the node or under it), `KY_E_GONE`, `KY_E_PHASE`, `KY_E_SIDE`, `KY_E_UNSAFE` (another thread, or inside a widget's draw), `KY_E_UNAVAILABLE`.
- **Since:** 1.6.

### `ui_node_set_visible`

Shows or hides a node and what is under it. The game switches some of its own panels again as the player moves through
the screens: set those when they change (`ui.title_update`, or `frame.begin`).

- **C:** `KyubuResult ui_node_set_visible(KyubuModHandle self, uintptr_t node, int visible)`.
- **C++:** `kyubu::Mod::ui_node_set_visible`.
- **Lua:** `kyubu.game.ui_node_set_visible(node, visible)`.
- **Primitive:** `ui_write` (and `ui`).
- **Side:** client only (`Cube.exe`); main thread only.
- **Errors:** `KY_E_ACCESS` (no visible switch), `KY_E_GONE`, `KY_E_PHASE`, `KY_E_SIDE`, `KY_E_UNSAFE` (another thread, or inside a widget's draw), `KY_E_UNAVAILABLE`.
- **Since:** 1.6.

### `ui_node_set_text`

Sets texts with the game's own functions. With `child` NULL every text at and under the node gets `utf8`; with a name,
the texts of the nodes of that name at or under the node (the game's texts come in pairs, an outline and a fill, under one
name). A name no node has changes nothing and is not an error.

- **C:** `KyubuResult ui_node_set_text(KyubuModHandle self, uintptr_t node, const char* child, const char* utf8)`.
- **C++:** `kyubu::Mod::ui_node_set_text`.
- **Lua:** `kyubu.game.ui_node_set_text(node, child, text)` (`child` may be nil).
- **Primitive:** `ui_write` (and `ui`).
- **Side:** client only (`Cube.exe`); main thread only.
- **Errors:** `KY_E_INVALID_ARG` (`utf8` NULL or over 1023 bytes, an empty or long `child`), `KY_E_GONE`, `KY_E_PHASE`, `KY_E_SIDE`, `KY_E_UNSAFE` (another thread, or inside a widget's draw), `KY_E_UNAVAILABLE`.
- **Since:** 1.6.

### `ui_node_transform_get`

Reads where a node is and how big. `fields` says what the node has: `KY_UI_ANCHOR` (`x`, `y`: the anchor in its parent's
units), `KY_UI_SCALE` (`scale_x`, `scale_y`), and for a widget node `KY_UI_CORNER` (`left`, `top`: the top-left corner) and
`KY_UI_SIZE` (`width`, `height`). A widget's corner and size are in the frame of the nearest parent that has a widget, which
is the window's pixels when none does.

- **C:** `KyubuResult ui_node_transform_get(KyubuModHandle self, uintptr_t node, KyubuUiTransform* out)`.
- **C++:** `kyubu::Mod::ui_node_transform_get`.
- **Lua:** `kyubu.game.ui_node_transform_get(node)` returns the values the node has.
- **Primitive:** `ui_write` (and `ui`).
- **Side:** client only (`Cube.exe`); main thread only.
- **Errors:** `KY_E_INVALID_ARG` (a NULL or short `out`), `KY_E_GONE`, `KY_E_PHASE`, `KY_E_SIDE`, `KY_E_UNSAFE` (another thread, or inside a widget's draw), `KY_E_UNAVAILABLE`.
- **Since:** 1.6.

### `ui_node_transform_set`

Writes the members `fields` names, in this order: the size, the corner (a widget is placed by its corner), the scale, the
anchor. Moving the anchor moves a widget's corner with it. Writing the scale replaces the node's whole deformation, so a
turn the game had given it is lost.

- **C:** `KyubuResult ui_node_transform_set(KyubuModHandle self, uintptr_t node, const KyubuUiTransform* in)`.
- **C++:** `kyubu::Mod::ui_node_transform_set`.
- **Lua:** `kyubu.game.ui_node_transform_set(node, t)` writes the pairs `t` gives (`x` with `y`, and so on).
- **Primitive:** `ui_write` (and `ui`).
- **Side:** client only (`Cube.exe`); main thread only.
- **Errors:** `KY_E_INVALID_ARG` (no field, an unknown one, a corner or size without a widget, an anchor or scale the node has not, a value that is not finite or a negative size), `KY_E_GONE`, `KY_E_PHASE`, `KY_E_SIDE`, `KY_E_UNSAFE` (another thread, or inside a widget's draw), `KY_E_UNAVAILABLE`.
- **Since:** 1.6.

### `ui_node_stretch`

Lengthens every panel mesh at and under a node in its middle, by `add_width` and `add_height` in the mesh's units, with
the engine's own stretch: the ends and corners keep their shape. The change adds to what was there, so a mod that follows a
value keeps what it has added. Use it on a copy: a node the game itself drew from a shared mesh changes with every node that
shares it.

- **C:** `KyubuResult ui_node_stretch(KyubuModHandle self, uintptr_t node, float add_width, float add_height)`.
- **C++:** `kyubu::Mod::ui_node_stretch`.
- **Lua:** `kyubu.game.ui_node_stretch(node, add_width, add_height)`.
- **Primitive:** `ui_write` (and `ui`).
- **Side:** client only (`Cube.exe`); main thread only.
- **Errors:** `KY_E_NOT_FOUND` (no panel mesh), `KY_E_INVALID_ARG`, `KY_E_GONE`, `KY_E_PHASE`, `KY_E_SIDE`, `KY_E_UNSAFE` (another thread, or inside a widget's draw), `KY_E_UNAVAILABLE`.
- **Since:** 1.6.

### `ui_text_style_get`

Reads the look of a text node's own text: `pixel_size`, `outline` (the radius of the black edge) and `centre` (whether the
text is centred on its anchor's x).

- **C:** `KyubuResult ui_text_style_get(KyubuModHandle self, uintptr_t node, KyubuUiTextStyle* out)`.
- **C++:** `kyubu::Mod::ui_text_style_get`.
- **Lua:** `kyubu.game.ui_text_style_get(node)` returns `{pixel_size, outline, centre}`.
- **Primitive:** `ui_write` (and `ui`).
- **Side:** client only (`Cube.exe`); main thread only.
- **Errors:** `KY_E_NOT_FOUND` (the node's shape is not a text: look at its children), `KY_E_INVALID_ARG`, `KY_E_GONE`, `KY_E_PHASE`, `KY_E_SIDE`, `KY_E_UNSAFE` (another thread, or inside a widget's draw), `KY_E_UNAVAILABLE`.
- **Since:** 1.6.

### `ui_text_style_set`

Writes the members `fields` names (`KY_UI_TEXT_PIXEL_SIZE`, `KY_UI_TEXT_OUTLINE`, `KY_UI_TEXT_CENTRE`). The game's texts
come in pairs, the outline and the fill: change both.

- **C:** `KyubuResult ui_text_style_set(KyubuModHandle self, uintptr_t node, const KyubuUiTextStyle* in)`.
- **C++:** `kyubu::Mod::ui_text_style_set`.
- **Lua:** `kyubu.game.ui_text_style_set(node, {pixel_size, outline, centre})`.
- **Primitive:** `ui_write` (and `ui`).
- **Side:** client only (`Cube.exe`); main thread only.
- **Errors:** `KY_E_NOT_FOUND`, `KY_E_INVALID_ARG` (a size outside above 0 to 512, an outline outside 0 to 64), `KY_E_GONE`, `KY_E_PHASE`, `KY_E_SIDE`, `KY_E_UNSAFE` (another thread, or inside a widget's draw), `KY_E_UNAVAILABLE`.
- **Since:** 1.6.

### `ui_node_cursor`

Where the mouse is in the frame of a widget node: `0, 0` is its corner, so the mouse is over it when `0 <= x < width` and
`0 <= y < height` (`ui_node_transform_get`).

- **C:** `KyubuResult ui_node_cursor(KyubuModHandle self, uintptr_t node, float* x, float* y)`.
- **C++:** `kyubu::Mod::ui_node_cursor`.
- **Lua:** `kyubu.game.ui_node_cursor(node)` returns `x, y`, or `nil` and the reason.
- **Primitive:** `ui_write` (and `ui`).
- **Side:** client only (`Cube.exe`); main thread only.
- **Errors:** `KY_E_INVALID_ARG` (no widget, a NULL `x` or `y`), `KY_E_GONE`, `KY_E_PHASE`, `KY_E_SIDE`, `KY_E_UNSAFE`, `KY_E_UNAVAILABLE`.
- **Since:** 1.6.

### `ui_node_on_click`

Calls `fn(node, user)` when the player clicks a widget node, with the game's own click handling: press and release on it,
while it is shown. Only a widget whose click is free can be connected: the game's own buttons already answer theirs, so copy
one. `*out` is the handle for `ui_remove`. The callback runs on the main thread and may change the interface.

- **C:** `KyubuResult ui_node_on_click(KyubuModHandle self, uintptr_t node, KyubuUiClickFn fn, void* user, KyubuId* out)`.
- **C++:** `kyubu::Mod::ui_node_on_click`.
- **Lua:** `kyubu.game.ui_node_on_click(node, fn)` returns the handle, or `nil` and the reason.
- **Primitive:** `ui_widgets` (and `ui`).
- **Side:** client only (`Cube.exe`); main thread only.
- **Errors:** `KY_E_CONFLICT` (the widget already answers clicks), `KY_E_INVALID_ARG` (no widget, a NULL argument), `KY_E_GONE`, `KY_E_PHASE`, `KY_E_SIDE`, `KY_E_UNSAFE` (another thread, or inside a widget's draw), `KY_E_UNAVAILABLE`.
- **Since:** 1.6.

### `ui_widget_create`

Makes a node of the mod's own under `parent` (0: the root), drawn after the parent's other children, that calls
`fn(draw, user)` each time the game draws it. `draw` gives the node, the Direct3D device, the window's size and
`transform`, the node's units to window pixels (`X = x*t[0] + y*t[2] + t[4]`, `Y = x*t[1] + y*t[3] + t[5]`). Draw with
`ui_text_draw` or the device (restore any state you set). A widget under a node the game deletes goes with it. `ui_remove`
and a mod's unload end the calls and hide the node.

- **C:** `KyubuResult ui_widget_create(KyubuModHandle self, uintptr_t parent, KyubuUiDrawFn fn, void* user, uintptr_t* node, KyubuId* out)`.
- **C++:** `kyubu::Mod::ui_widget_create`.
- **Lua:** `kyubu.game.ui_widget_create(parent, fn)` returns `node, handle`, or `nil` and the reason.
- **Primitive:** `ui_widgets` (and `ui`).
- **Side:** client only (`Cube.exe`); main thread only.
- **Errors:** `KY_E_INVALID_ARG`, `KY_E_GONE`, `KY_E_PHASE`, `KY_E_SIDE`, `KY_E_UNSAFE` (another thread, or inside a widget's draw), `KY_E_UNAVAILABLE`.
- **Since:** 1.6.

### `ui_text_draw`

One line in the font of the game's menus, inside a widget's draw. `x`, `y` and `text_size` are window pixels; the loader
turns them into the widget's units. `outline` adds the black edge the game's menus have (3 or 4), `rgba` is `0xRRGGBBAA`.

- **C:** `KyubuResult ui_text_draw(KyubuModHandle self, const KyubuUiText* text)`.
- **C++:** `kyubu::Mod::ui_text_draw`.
- **Lua:** `kyubu.game.ui_text_draw{text, x, y, size, outline, rgba, centre_x, centre_y}`.
- **Primitive:** `ui_widgets` (and `ui`).
- **Side:** client only (`Cube.exe`); main thread only.
- **Errors:** `KY_E_PHASE` (not inside a widget's draw), `KY_E_INVALID_ARG` (a text over 255 bytes, a size or outline out of range, unknown flags), `KY_E_SIDE`, `KY_E_UNSAFE`, `KY_E_UNAVAILABLE`.
- **Since:** 1.6.

### `ui_text_width`

The width in pixels that `ui_text_draw` gives a line at a text size, for centring boxes and cutting long texts.

- **C:** `KyubuResult ui_text_width(KyubuModHandle self, const char* utf8, float text_size, float* width)`.
- **C++:** `kyubu::Mod::ui_text_width`.
- **Lua:** `kyubu.game.ui_text_width(text, size)` returns the width, or `nil` and the reason.
- **Primitive:** `ui_widgets` (and `ui`).
- **Side:** client only (`Cube.exe`); main thread only.
- **Errors:** `KY_E_PHASE` (no font yet), `KY_E_INVALID_ARG`, `KY_E_SIDE`, `KY_E_UNSAFE`, `KY_E_UNAVAILABLE`.
- **Since:** 1.6.

### `title_item_add`

Adds a row to the title menu, above Exit, in the order the rows were added (up to `KY_TITLE_ITEMS_MAX`, 4, all mods
together). The row is drawn and highlighted as the game's rows are and `on_click(user)` is called when it is clicked. With
rows added the loader draws Exit itself, below them, or in the bottom-left corner in a window too short for it (below 480
pixels with one row, 100 more for each further one).

- **C:** `KyubuResult title_item_add(KyubuModHandle self, const KyubuTitleItem* item, KyubuId* out)`.
- **C++:** `kyubu::Mod::title_item_add`.
- **Lua:** `kyubu.game.title_item_add(label, fn)` returns the handle, or `nil` and the reason.
- **Primitive:** `ui_title` (and `ui`).
- **Side:** client only (`Cube.exe`); main thread only.
- **Errors:** `KY_E_TOO_LARGE` (the menu is full), `KY_E_INVALID_ARG` (a label empty or over 63 bytes, no `on_click`), `KY_E_SIDE`, `KY_E_UNSAFE`, `KY_E_UNAVAILABLE`.
- **Since:** 1.6.

### `title_items_hide`

While 1, the title menu draws no row and takes no click, for a mod that shows its own page on the title screen. The rows
stay hidden while any mod asks; 0 withdraws this mod's request.

- **C:** `KyubuResult title_items_hide(KyubuModHandle self, int hidden)`.
- **C++:** `kyubu::Mod::title_items_hide`.
- **Lua:** `kyubu.game.title_items_hide(hidden)`.
- **Primitive:** `ui_title` (and `ui`).
- **Side:** client only (`Cube.exe`); main thread only.
- **Errors:** `KY_E_SIDE`, `KY_E_UNSAFE`, `KY_E_UNAVAILABLE`.
- **Since:** 1.6.

### `ui_remove`

Ends a click handler, a widget (its node is hidden) or a title row of the calling mod, by the handle its call stored.

- **C:** `KyubuResult ui_remove(KyubuModHandle self, KyubuId id)`.
- **C++:** `kyubu::Mod::ui_remove`.
- **Lua:** `kyubu.game.ui_remove(handle)`.
- **Primitive:** `ui_widgets` (and `ui`).
- **Side:** client only (`Cube.exe`); main thread only.
- **Errors:** `KY_E_NOT_FOUND` (no such handle of this mod), `KY_E_SIDE`, `KY_E_UNSAFE` (another thread, or inside a widget's draw).
- **Since:** 1.6.

### `particle_spawn`

Starts one of the game's own particle effects: `count` small cubes that fly out of a position and fall, such as the spray of a hit
or a bomb. It is what the game's hits and spells use, so the effect looks like theirs.

- **C:** `KyubuResult particle_spawn(KyubuModHandle self, const KyubuParticle* p)`. Set `p->size` first. `KyubuParticle` has `type`
  (`KY_PARTICLE_SOLID` 0, `KY_PARTICLE_BOMB` 1, `KY_PARTICLE_NO_SPREAD` 2, `KY_PARTICLE_NO_ACCELERATION` 3 and
  `KY_PARTICLE_NO_GRAVITY` 4: cuwo's names, of which the game's own sites use 1 and 2), `pos` (world units, 65,536 to a block),
  `accel` (the velocity the particles start with, blocks a second; the game's hit effect has 0, 0, 10), `color` (RGBA, 0 to 1), `scale` (above 0 to 16; the sites use 0.1 to 0.5), `count`
  (1 to `KY_PARTICLE_COUNT_MAX`, 1000; the sites make 3 to 20) and `spreading` (0 to 64; the sites use 3 and 8).
- **C++:** `KyubuResult kyubu::Mod::particle_spawn(KyubuParticle p)`: sets `p.size` itself.
- **Lua:** `kyubu.game.particle_spawn{pos = {x, y, z}, type =, count =, scale =, spreading =, accel = {x, y, z}, color = {r, g, b, a}}`
  returns `true`, or `nil` and the reason. Only `pos` is required; the defaults are the bomb type, 8 particles, scale 0.25, spreading 3,
  acceleration 0, 0, 10 and white. A field of the wrong type raises. Full trust only, as the rest of `kyubu.game`.
- **Primitive:** `particles`.
- **Side:** client only, in single-player and on a client joined to a server. Cube.exe only for now: on `Server.exe` the primitive is
  unavailable ("not mapped for Server.exe yet"). The effect is local: it is put on the client's own World step output, which the
  controller plays, and it is not sent to a server or to other players.
- **What the game does:**
  - The call queues the effect; the loader pushes it on the output of the next World step, after the game's own particles of that step
    (at most about 20 ms later).
  - The effect plays like the game's: the game decides the look of each type.
  - At most 512 effects wait for a step.
- **Errors:** `KY_E_INVALID_ARG` (`p` NULL, `size` too small, a number that is not finite, `type`, `count`, `scale`, `spreading` or a
  colour out of its range; the log names the field and nothing is queued), `KY_E_REFUSED` (512 are waiting), `KY_E_SIDE` (called from
  the server side); and the guard's ([Result codes](#result-codes)).
- **Life and motion (1.6).** The members after `spreading` change the particles after the game made them. All zero, or a
  `size` that ends before them, leaves them as the game's. `flags`: `KY_PARTICLE_COLLIDE` (they stop at solid blocks and rest
  where they land, by the game's own rule) and `KY_PARTICLE_SEEK`. `life_ms` (0: the game's 4000; at most 60,000) and
  `life_jitter_ms` (each life is cut by up to this much, at random). `scale_end` (above 0: the size goes from `scale` to it
  over the life). `drag` (the speed is multiplied by e^(-drag x seconds)) and `rise` (an upward acceleration; gravity is 30
  down). With `KY_PARTICLE_SEEK`: they fly to `target` at `seek_speed` and end within `seek_reach` blocks of it; with
  `seek_shrink` above 0 and `scale_end`, the size follows the way left instead of the age, from `scale` that many blocks out to
  `scale_end` at the target. Seeking sets the velocity, so `drag` and `rise` do nothing with it; type 3 does not move and
  cannot seek. In Lua: `collide = true, life_ms =, life_jitter_ms =, scale_end =, drag =, rise =, seek = {target =, speed =,
  reach =, shrink =}`.
  - They are written into the live particles once a World step, from the step after the game made them, so a particle has one
    frame of the game's own motion first. They need the `particle_steer` primitive; without it such a call is
    `KY_E_UNAVAILABLE` and a plain one still works.
  - The size of such an effect is moved by a few units in the last place: the loader knows its particles by it.
- **Since:** 1.1; life and motion 1.6.

### `sound_play`

Plays a file of the game's sound archive by name: a mod's own `assets/sounds/<name>` (a 16-bit PCM wav; [assets](assets.md)) or
one of the game's, such as `smash1.wav`.

- **C:** `KyubuResult sound_play(KyubuModHandle self, const char* name, const KyubuSound* s)`. `s` may be NULL (volume 1, pitch 1,
  no place). Else set `s->size`; `flags` is `KY_SOUND_AT` when `pos` (world units) is the sound's place; `volume` (0 to 16; 1 is
  the file as it is at the player's sound option), `pitch` (above 0 to 2) and `range` (blocks, 0 for 100, at most 1000).
- **C++:** `kyubu::Mod::sound_play(name)` or `sound_play(name, KyubuSound)`.
- **Lua:** `kyubu.game.sound_play(name, {pos = {x, y, z}, volume =, pitch =, range =})`; the table and each key are optional.
- **Primitive:** `sound`. **Side:** client only, main thread. `Cube.exe` only. It works at the title screen too.
- **What the game does:** the loader makes the two calls the game makes for its own sounds: the engine loads the name (and keeps
  it), then plays it. With a place, the volume falls in a straight line from the camera to nothing at `range`. The sound option is
  applied. Nothing is sent to other players.
- **Errors:** `KY_E_NOT_FOUND` (no such file in the archive, or not a wav the engine reads), `KY_E_INVALID_ARG`, `KY_E_PHASE` (no
  sound engine yet), `KY_E_UNSAFE`, `KY_E_SIDE`, `KY_E_UNAVAILABLE`, `KY_E_FAULTED`.
- **Since:** 1.6.

### `sound_play_game`

Plays one of the game's own sounds by id (0 to 100; the list is in [the audio page](../mapping/atlas/audio.md), Sound ids).

- **C:** `KyubuResult sound_play_game(KyubuModHandle self, uint32_t id, const KyubuSound* s)`. As `sound_play`, but `range` must
  be 0: the game's 100 blocks are kept. **C++:** `kyubu::Mod::sound_play_game(id[, KyubuSound])`. **Lua:**
  `kyubu.game.sound_play_game(id, {pos =, volume =, pitch =})`.
- **Primitive:** `sound`. **Side:** client only, main thread. `Cube.exe` only.
- **What the game does:** it calls the game's own `play_sound`. Without a place the sound is at the camera.
- **Errors:** as `sound_play`.
- **Since:** 1.6.

### `game_option_get`

The player's sound or music option, 0 to 100, for a mod that plays its own audio. `sound_play` already applies the sound option.

- **C:** `KyubuResult game_option_get(KyubuModHandle self, uint32_t option, int32_t* value)`, `option` being
  `KY_OPTION_SOUND_VOLUME` or `KY_OPTION_MUSIC_VOLUME`. **C++:** `kyubu::Mod::game_option_get(option, value)`. **Lua:**
  `kyubu.game.option_get("sound_volume")` or `"music_volume"`.
- **Primitive:** `game_options`. **Side:** client only, main thread. `Cube.exe` only.
- **Errors:** `KY_E_INVALID_ARG`, `KY_E_PHASE`, `KY_E_UNSAFE`, `KY_E_SIDE`, `KY_E_UNAVAILABLE`, `KY_E_FAULTED`.
- **Since:** 1.6.

### `world_time_get`

The time of day of the calling side's World, in milliseconds from midnight (0 to 86,400,000).

- **C:** `KyubuResult world_time_get(KyubuModHandle self, int32_t* ms_of_day)`. **C++:** `kyubu::Mod::world_time_get(ms)`.
  **Lua:** `kyubu.game.world_time_get()`.
- **Primitive:** `world_time`. **Side:** both.
- **Errors:** `KY_E_INVALID_ARG` and the guard's ([Result codes](#result-codes)).
- **Since:** 1.6.

### `world_time_set`

Sets the time of day (0 to 86,400,000). The day count does not change.

- **C:** `KyubuResult world_time_set(KyubuModHandle self, int32_t ms_of_day)`. **C++:** `kyubu::Mod::world_time_set(ms)`.
  **Lua:** `kyubu.game.world_time_set(ms)`.
- **Primitive:** `world_time`. **Side:** both, on the side that runs the World: single-player, or the server. A joined client's
  call is `KY_E_SIDE`; the clients get a server's time with its next time packet.
- **What the game does:** the clock goes on from the new time; sky, light and creature schedules follow it.
- **Errors:** `KY_E_INVALID_ARG`, `KY_E_SIDE` and the guard's.
- **Since:** 1.6.

### `camera_get`

Where the camera is and looks.

- **C:** `KyubuResult camera_get(KyubuModHandle self, KyubuCamera* out)`. Set `out->size`. `eye` and `focus` are world units,
  `forward` a unit vector, `rotation` the game's angles in degrees (x the pitch: 90 is level and more looks down; z the yaw).
  `focus` follows the player; zoomed all the way in, `eye` is `focus`. **C++:** `kyubu::Mod::camera_get(out)`. **Lua:**
  `kyubu.game.camera_get()` returns `{eye, focus, forward, rotation}`, each `{x, y, z}` as an array.
- **Primitive:** `camera`. **Side:** client only, main thread. `Cube.exe` only.
- **What the game does:** while a world is loading, and for a moment after, it holds the camera 100 blocks above the player.
- **Errors:** `KY_E_INVALID_ARG`, `KY_E_PHASE`, `KY_E_UNSAFE`, `KY_E_SIDE`, `KY_E_UNAVAILABLE`, `KY_E_FAULTED`.
- **Since:** 1.6.

### `render_draw_register`

Registers a callback that runs once a frame on the client, at the end of the game's plant pass: after the terrain and the near
plants, before the creatures and the sky. The game's shader is set for the world there, so a model drawn from the callback takes
the frame's lights and fog.

- **C:** `KyubuResult render_draw_register(KyubuModHandle self, KyubuDrawFn fn, void* user, KyubuId* out_id)`.
- **C++:** `KyubuResult kyubu::Mod::render_draw_register(KyubuDrawFn fn, void* user, KyubuId* id)`.
- **Lua:** none yet.
- **Units:** `fn` gets a `KyubuDrawFrame`, valid only during the call: `view`, `projection` (16 floats each, row-vector layout, the
  translation in elements 12 to 14), `tint` (3 floats), `eye` and `forward` (the camera, in the draw space) and `origin` (x and y in
  world units, 65536 a block). The draw space follows the camera's focus and changes every frame: world x and y plus `origin` is the
  draw position, and z is not moved. Add them as integers before converting to float, which cannot hold a world position.
- **When:** on the game thread with a world loaded, so from `lifecycle.world_enter` through `run_on_main_thread`. A callback
  registered or unregistered from inside a callback takes effect next frame. Callbacks end with their mod.
- **Primitive:** `render_draw`. **Side:** client only; a handle of the server side gets `KY_E_SIDE`.
- **Errors:** `KY_E_INVALID_ARG` for a NULL `fn` or `out_id`; `KY_E_REFUSED` when `KY_DRAW_CALLBACK_MAX` (16, all mods together) are
  registered; `KY_E_PHASE` with no world loaded; `KY_E_SIDE`; and the guard's ([Result codes](#result-codes)).
- **Since:** 1.5 (`add-dragon-den` 3.2).

### `render_draw_register_at`

`render_draw_register` at a chosen moment of the frame.

- **C:** `KyubuResult render_draw_register_at(KyubuModHandle self, uint32_t stage, KyubuDrawFn fn, void* user, KyubuId* out_id)`.
  **C++:** `kyubu::Mod::render_draw_register_at`. **Lua:** none.
- **Stages:** `KY_DRAW_AFTER_PLANTS` is `render_draw_register`'s moment. `KY_DRAW_AFTER_WORLD` is after all of the world
  (creatures, water, sky) and before the game clears the depth for the interface: what is drawn there is not painted over by
  see-through things of the world. The game's shader is not set up at that moment: draw with the device (`render_get`) and put its
  state back. `render_model_draw` and `render_model_draw_look` give `KY_E_PHASE` there. The matrices are the plant pass's.
- **Map screen:** `KyubuDrawFrame.flags` has `KY_DRAW_FRAME_MAP` for a frame of the map screen. In the test neither stage ran at all
  while the map was open.
- **Primitive:** `render_draw`. **Side:** client only. `render_draw_unregister` ends it; the 16 callbacks are shared.
- **Errors:** as `render_draw_register`, and `KY_E_INVALID_ARG` for an unknown stage.
- **Since:** 1.6.

### `creature_set_tint`

Multiplies the colour a creature is drawn with.

- **C:** `KyubuResult creature_set_tint(KyubuModHandle self, KyubuCreature creature, const float* rgb)`; `rgb` is three numbers from
  0 to `KY_TINT_MAX` (8), NULL ends this mod's tint. **C++:** `kyubu::Mod::creature_set_tint`. **Lua:**
  `kyubu.game.creature_set_tint(c, {r, g, b} or nil)`.
- **Rules of all creature visuals** (this function to `creature_part_transform`): client side, main thread, `Cube.exe` only. They
  change what is drawn and nothing else, are not sent to other players, and end when the creature is destroyed, the world is left or
  the mod is unloaded.
- Several mods' tints of one creature multiply. Colour alpha is not changed.
- **Side:** client only, main thread.
- **Primitive:** `creature_tint`. **Errors:** `KY_E_INVALID_ARG`, `KY_E_GONE`, `KY_E_SIDE`, `KY_E_UNSAFE`, `KY_E_PHASE`,
  `KY_E_UNAVAILABLE`, `KY_E_FAULTED`. **Since:** 1.6.

### `creature_marker_set`

Draws a model over a creature where the game draws its stun mark.

- **C:** `KyubuResult creature_marker_set(KyubuModHandle self, KyubuCreature creature, int32_t model_slot, float max_scale)`.
  `model_slot` is a slot of the game's model table (below `KY_MODEL_SLOT_MAX`), -1 ends this mod's mark. `max_scale` above 0 caps the
  size, which the game makes as the creature's hit box width times 0.1. **Lua:** `kyubu.game.creature_marker_set(c, slot or nil, max)`.
- The first mod to mark a creature wins. While a creature really is stunned, the marker takes the stun mark's place. A slot with no
  model leaves the game's own mark. The mark sits and turns as the stun's does.
- **Side:** client only, main thread.
- **Primitive:** `creature_marker`. **Errors:** as `creature_set_tint`. **Since:** 1.6.

### `creature_pose_freeze`

Draws a creature in one pose until turned off.

- **C:** `KyubuResult creature_pose_freeze(KyubuModHandle self, KyubuCreature creature, int frozen)`. **Lua:**
  `kyubu.game.creature_pose_freeze(c, true)`.
- The pose is the one of the next draw. Only the picture stands still: the creature moves, turns and acts as before (hold it with
  `creature_state_set` or `creature_set_flags`). Copies made by `creature_copy_set` are not frozen.
- **Side:** client only, main thread.
- **Primitive:** `creature_pose_freeze`. **Errors:** as `creature_set_tint`. **Since:** 1.6.

### `creature_copy_set`

Draws a creature once more somewhere else: a shadow, an afterimage, a mirror image. No creature is made.

- **C:** `KyubuResult creature_copy_set(KyubuModHandle self, KyubuCreature creature, const KyubuCreatureCopy* copy, KyubuId* id)`.
  `*id` 0 makes a copy and writes its id; a copy's id changes it. Set `copy->size`. **Lua:**
  `kyubu.game.creature_copy_set(c, {pos =, yaw =, color =, opacity =, mode =, mode_ms =}, id)` returns the id; `pos` is required,
  `color` is white and `opacity` 1 unless given, `yaw` 0, `mode` -1.
- `pos` is in world units like the creature's own, `yaw` in degrees, `color` multiplies (0, 0, 0 is a black shape), `opacity` below 1
  makes it see-through. `mode` -1 keeps the creature's pose; another value draws the pose of that mode at `mode_ms`, which for a mod
  ability's number is its clip.
- The game draws it with the creature's looks and items, only in frames in which it draws the creature, so a copy of a creature that
  is out of view is not drawn. It has no shadow, collision or hit box and shows through walls as little as a creature does.
- At most `KY_CREATURE_COPY_MAX` (64) copies, all mods together. **Primitive:** `creature_copy`.
- **Side:** client only, main thread.
- **Errors:** `KY_E_INVALID_ARG`, `KY_E_NOT_FOUND` for an id that is not this mod's, `KY_E_REFUSED` past the limit, and as
  `creature_set_tint`. **Since:** 1.6.

### `creature_copy_remove`

Ends a copy of `creature_copy_set`.

- **C:** `KyubuResult creature_copy_remove(KyubuModHandle self, KyubuId id)`. **Lua:** `kyubu.game.creature_copy_remove(id)`.
- **Side:** client only, main thread.
- **Errors:** `KY_E_NOT_FOUND` for an id that is not this mod's. **Since:** 1.6.

### `creature_part_transform`

Where a part of a creature was in its last draw: for something held in a hand, or worn on the head.

- **C:** `KyubuResult creature_part_transform(KyubuModHandle self, KyubuCreature creature, uint32_t part, KyubuCreaturePart* out)`.
  `part` is `KY_PART_*`; set `out->size`. **Lua:** `kyubu.game.creature_part_transform(c, part)` returns `{matrix, pos, model_size,
  hand_scale, weapon_scale, look_pitch}`.
- `matrix` is in the space render draws in (world position plus `KyubuDrawFrame.origin`): rows 0 to 2 are the model's axes, each one
  voxel long, row 3 the place of the model's origin (its minimum corner). `pos` is row 3 as a world position. `model_size` is filled
  for the body, head, hands and the weapon part.
- **Side:** client only, main thread.
- **Primitive:** `creature_parts`. **Errors:** `KY_E_PHASE` when the creature was not drawn lately (never, or it is out of view);
  `KY_E_NOT_FOUND` for a part this creature does not draw; and as `creature_set_tint`. **Since:** 1.6.

### `render_draw_unregister`

Removes a callback this mod registered.

- **C:** `KyubuResult render_draw_unregister(KyubuModHandle self, KyubuId id)`.
- **C++:** `KyubuResult kyubu::Mod::render_draw_unregister(KyubuId id)`.
- **Lua:** none yet.
- **When:** on the game thread with a world loaded. From inside a callback it takes effect next frame.
- **Primitive:** `render_draw`. **Side:** client only; a handle of the server side gets `KY_E_SIDE`.
- **Errors:** `KY_E_NOT_FOUND` for an id that is not one of this mod's callbacks; `KY_E_PHASE`; `KY_E_SIDE`; and the guard's
  ([Result codes](#result-codes)).
- **Since:** 1.5 (`add-dragon-den` 3.2).

### `render_model_draw`

Draws one of the game's loaded models at a world matrix, with the frame's tint, lights and fog, the way the game draws a plant. The
model has no collision and does not sway.

- **C:** `KyubuResult render_model_draw(KyubuModHandle self, const KyubuDrawFrame* frame, int32_t model_slot, const float world[16], float opacity)`.
- **C++:** `KyubuResult kyubu::Mod::render_model_draw(const KyubuDrawFrame* frame, int32_t model_slot, const float world[16], float opacity = 1.0f)`.
- **Lua:** none yet.
- **Units:** `model_slot` is a slot from `model_slot` (a world's id map can renumber them: read it again on `registry.remapped`).
  `world` is 16 floats in the game's row-vector layout and in the draw space (see `render_draw_register`). It maps model voxels to
  blocks, with the model's origin at its voxel corner, so a scale of 0.05 makes 20 voxels one block wide. `opacity` is 0 to 1.
- **When:** only inside a draw callback, with the `frame` it was given.
- **Primitive:** `render_draw`. **Side:** client only; a handle of the server side gets `KY_E_SIDE`.
- **Errors:** `KY_E_PHASE` outside a callback or with another frame; `KY_E_INVALID_ARG` for a slot outside 0 to
  `KY_MODEL_SLOT_MAX` - 1, a NULL `world`, an entry that is not finite or an opacity out of range; `KY_E_NOT_FOUND` when the slot holds
  no model; `KY_E_UNAVAILABLE`; `KY_E_SIDE`; and the guard's ([Result codes](#result-codes)).
- **Since:** 1.5 (`add-dragon-den` 3.2).

### `render_model_draw_look`

Draws a model as `render_model_draw` does, lit like the terrain round it. A model's vertices carry no block light, so the plain call shows
it in full daylight even in a cave. This call scales the sun and ambient by the block's light, can use the point lights of the model's
chunk, and can turn on the game's metal shimmer. The shader is put back when the callbacks end or a plain `render_model_draw` follows.

- **C:** `KyubuResult render_model_draw_look(KyubuModHandle self, const KyubuDrawFrame* frame, int32_t model_slot, const float world[16], const KyubuModelLook* look)`.
- **C++:** `KyubuResult kyubu::Mod::render_model_draw_look(const KyubuDrawFrame* frame, int32_t model_slot, const float world[16], const KyubuModelLook& look)`.
- **Lua:** none yet.
- **Units:** `model_slot` and `world` as in `render_model_draw`. `KyubuModelLook` has `size` (set it), `flags`, `opacity`, `block_light`
  and `shininess` (0 to 1) and `light_block` (world block x and y). For an open block, `block_light` is `world_block`'s `color[0]` / 255.
  With `KY_MODEL_LOOK_CHUNK_LIGHTS` the model takes the point lights of the chunk holding `light_block`. Without it, or when that chunk
  is not loaded, it takes the frame's, the ten nearest the camera. Shimmer applies to the whole model.
- **When:** only inside a draw callback, with the `frame` it was given.
- **Primitive:** `render_draw`. **Side:** client only; a handle of the server side gets `KY_E_SIDE`.
- **Errors:** those of `render_model_draw`, and `KY_E_INVALID_ARG` for a NULL or short `look`, an unknown flag, or an `opacity`,
  `block_light` or `shininess` outside 0 to 1.
- **Since:** 1.5 (`add-dragon-den` 5.6). A loader built before it has a shorter table: the C++ wrapper returns `KY_E_UNAVAILABLE`.

### `light_spawn`

Starts a point light: it lights the models, the particles and the ground round a position, as the game's lamps, projectiles and spell
flashes do. The Fire Mage's circle (SkillsUnleashed) is lit this way.

- **C:** `KyubuResult light_spawn(KyubuModHandle self, const KyubuLight* l, uint32_t* out_id)`. Set `l->size` first. `KyubuLight` has
  `flags` (0), `pos` (world units, 65,536 to a block), `radius` (blocks, above 0 to `KY_LIGHT_RADIUS_MAX`, 256; a lamp of rarity 4
  reaches 42), `color` (red, green, blue, 0 to `KY_LIGHT_COLOR_MAX`, 16: the strength is in it; the game's lamps give 0.45 to 1.05),
  `life_ms` (0: until it is removed) and `fade_ms` (the last part of the life over which it dims to nothing; at most `life_ms`).
  `*out_id` gets the light's id, 1 or more.
- **C++:** `KyubuResult kyubu::Mod::light_spawn(KyubuLight l, uint32_t* id)`: sets `l.size` itself.
- **Lua:** `kyubu.game.light_spawn{pos = {x, y, z}, radius =, color = {r, g, b}, life_ms =, fade_ms =}` returns the id, or `nil` and
  the reason. `pos` (world units) and `radius` are required; `color` defaults to a warm white (1, 0.8, 0.6), `life_ms` and `fade_ms`
  to 0. A field of the wrong type raises. Full trust only, as the rest of `kyubu.game`.
- **Primitive:** `lights`.
- **Side:** client only. Cube.exe only: Server.exe draws nothing. The light is local: it is drawn by the client that made it and sent
  to no one.
- **What the game does:**
  - Every frame the render fills a vector of `cube::Light` (one per lit lamp, projectile, spell flash and lit world object), sorts it
    by the squared distance to the camera, hands each light to the terrain regions its radius reaches (16 a region) and gives the
    first 16 to the models (the vertex shader uses 10). The loader pushes the lights of mods just before the sort, with a sort key of
    0, so they come first in both.
  - The lighting is per vertex. Daylight hides it: a light shows at night and in dark places.
  - At most `KY_LIGHT_MAX` (16) lights of mods are alive at once, all mods together.
  - A light ends when its life is over, when `light_remove` ends it, when the world is left, when its mod faults or is disabled, and
    when its mod's Lua scripts are reloaded.
- **Errors:** `KY_E_INVALID_ARG` (`l` or `out_id` NULL, `size` too small, `flags` not 0, a number that is not finite, `radius`, a
  colour or `fade_ms` out of its range; the log names the field), `KY_E_REFUSED` (16 are alive), `KY_E_SIDE` (called from the server
  side); and the guard's ([Result codes](#result-codes)).
- **Since:** 1.1.

### `light_set`

Gives a light of the mod new fields: call it every frame to make the light follow something, or to pulse or flicker it.

- **C:** `KyubuResult light_set(KyubuModHandle self, uint32_t id, const KyubuLight* l)`. Every field of `*l` is taken; a `life_ms`
  above 0 counts again from now, and 0 makes the light live until it is removed.
- **C++:** `KyubuResult kyubu::Mod::light_set(uint32_t id, KyubuLight l)`.
- **Lua:** `kyubu.game.light_set(id, {pos =, radius =, color =, life_ms =, fade_ms =})` returns `true`, or `nil` and the reason.
- **Primitive:** `lights`. **Side:** client only.
- **Errors:** `KY_E_NOT_FOUND` (no light of this mod has that id: it ended, or it is another mod's), and those of `light_spawn`.
- **Since:** 1.1.

### `light_remove`

Ends a light of the mod now.

- **C:** `KyubuResult light_remove(KyubuModHandle self, uint32_t id)`.
- **C++:** `KyubuResult kyubu::Mod::light_remove(uint32_t id)`.
- **Lua:** `kyubu.game.light_remove(id)` returns `true`, or `nil` and the reason.
- **Primitive:** `lights`. **Side:** client only.
- **Errors:** `KY_E_NOT_FOUND` (no light of this mod has that id), and the guard's.
- **Since:** 1.1.

### `prop_group_set`

Sets a group of model props: the mod's own voxel models (`add_model`), placed in the world and drawn by the loader every frame,
lit and culled as the terrain round them. A zone's coin piles or a hall's furniture are one group each, replaced in one call. The
loader draws every mod's props from one place of its own in the plant pass, so they take none of the `KY_DRAW_CALLBACK_MAX` draw
callbacks.

- **C:** `KyubuResult prop_group_set(KyubuModHandle self, uint64_t key, const KyubuModelProp* props, uint32_t count, const KyubuPropGroup* group)`.
  `key` is any number the mod picks (a hash of the zone or the hall); keys are per mod, so two mods may use the same one. The props
  are copied: the array may be freed on return. A `count` of 0 ends the group. Each `KyubuModelProp` (set `size`) has `flags`
  (`KY_PROP_*`), `pos` (world units, 65,536 to a block: where the pivot goes), `model` (`"<mod id>:<name>"`, or a game model `"cubeworld:<name>"`), `yaw` (radians about
  z; a quarter turn is k x pi/2), `scale` (blocks a voxel, above 0), `pivot` (voxels, with `KY_PROP_PIVOT`; without it the middle of
  the model's footprint at its bottom), `xf` (9 floats, row-major, the model's x, y and z axes in blocks, with `KY_PROP_XF`, which
  replaces `yaw` and `scale`), `opacity` (0 to 1: a zeroed prop is invisible) and `shininess` (0 to 1, the game's metal shimmer).
  `KY_PROP_BLOCK_LIGHT` lights it as the terrain round it; `KY_PROP_GLOW` draws it in full light (and wins); with neither it is drawn
  in full light. `group` (may be NULL; set `size`) has `cull` (blocks from the camera past which none is drawn: 0 for 200, at most
  400) and `bounds` (blocks, the widest prop's reach from its pivot, for the behind-the-camera test: 0 for 3, at most 64).
- **C++:** `KyubuResult kyubu::Mod::prop_group_set(uint64_t key, std::span<KyubuModelProp> props, const KyubuPropGroup* group = nullptr)`:
  sets each prop's `size` itself.
- **Lua:** `kyubu.game.prop_group_set(key, {{model =, pos = {x, y, z}, yaw =, scale =, pivot = {x, y, z}, xf = {9 numbers}, glow =,
  block_light =, opacity =, shininess =}, ...}, {cull =, bounds =})` returns `true`, or `nil` and the reason. `model`, `pos` and
  `scale` (or `xf`) are required; `pivot` and `xf` set their flags, `glow` and `block_light` are booleans, `opacity` defaults to 1.
  `key` is a whole number from 0 to 2^53. A field of the wrong type raises.
- **Primitive:** `model_props`.
- **Side:** client only, on the game thread, with a world loaded. Cube.exe only: Server.exe draws nothing. The props are local:
  drawn by the client that set them and sent to no one.
- **What the game does:**
  - Each frame, at the end of the plant pass (where `render_draw`'s callbacks run, before them), the loader looks each group's model
    ids up in `kyubu:models` (so a world's id map that renumbers them needs nothing), culls each prop by its distance from the camera
    and, past 4 blocks, by being behind it by more than the group's `bounds`, builds the game's row-vector matrix in the frame's
    moved space and draws it as `render_model_draw_look` does, with the point lights of the chunk under it.
  - A prop with `KY_PROP_BLOCK_LIGHT` takes the mean light of the open blocks whose middles lie in its footprint, at the height of its
    bottom, with the game's least light of an open block (5) as a floor. The loader reads 24 props of each group a frame in turn, so
    a large group settles over a few frames; until its first read a prop is drawn at that floor.
  - A model id the registry does not hold is kept and not drawn; the log names it once.
  - At most `KY_PROP_GROUP_MAX` (4096) props in a group and `KY_PROP_MAX` (16384) alive in all groups of all mods.
  - A group ends when it is replaced or removed, when its mod faults or is disabled (from the next frame), when its mod's Lua scripts
    are reloaded, and when the world is left.
  - Once a session, after the first 300 frames that drew any prop, the log has one line: the props a frame and the milliseconds
    a frame they took.
- **Errors:** `KY_E_INVALID_ARG` (`props` NULL with a count above 0, a `size` below the fields up to `shininess`, an unknown flag, a
  number that is not finite, a `scale` of 0 or below, an `opacity` or `shininess` outside 0 to 1, a NULL or empty `model`, a bad
  `group`; the log names the prop and the field, "prop 4: scale is 0"), `KY_E_NAMESPACE` (a model of another mod's namespace),
  `KY_E_REFUSED` (above 4096 in the group, or 16384 in all, with the numbers), `KY_E_PHASE` (no world is loaded), `KY_E_SIDE`
  (called from the server side); and the guard's ([Result codes](#result-codes)). A refused call leaves the old group.
- **Since:** 1.10.

### `prop_group_remove`

Ends one of the mod's groups of model props now.

- **C:** `KyubuResult prop_group_remove(KyubuModHandle self, uint64_t key)`.
- **C++:** `KyubuResult kyubu::Mod::prop_group_remove(uint64_t key)`.
- **Lua:** `kyubu.game.prop_group_remove(key)` returns `true`, or `nil` and the reason.
- **Primitive:** `model_props`. **Side:** client only.
- **Errors:** `KY_E_NOT_FOUND` (this mod has no group `key`), and the guard's.
- **Since:** 1.10.

### `world_block`

The block at a point of the calling side's World. A rule that needs the ground or a wall gets the same answer on `Server.exe`
as on `Cube.exe`, and it can tell an unloaded place from rock: `cube::World::getBlock` answers a static solid block for both.

- **C:** `KyubuResult world_block(KyubuModHandle self, int32_t x, int32_t y, int32_t z, KyubuBlock* out)`.
- **C++:** `KyubuResult kyubu::Mod::world_block(int32_t x, int32_t y, int32_t z, KyubuBlock* out)`.
- **Lua:** `kyubu.game.world_block(x, y, z)` returns the type byte and the red, green and blue, or `nil` and `"unknown"`, or
  `nil` and the reason. The coordinates are rounded down.
- **Units:** x east, y north, z up, in blocks (65,536 units to a block). The kind is `type & KY_BLOCK_KIND_MASK` (`type % 32`
  in Lua): 0 air, 1 solid, 2 water, 3 wet ground, 4 and up the ground kinds.
- **What it answers:** in a loaded zone, the stored block; under a column, the game's solid block (grey 200, kind 1); above a
  column, its water block (white, kind 2) at z 0 and below, else its air block (white, kind 0); a stored air block at z 0 and
  below that is not inside a building (`KY_BLOCK_INTERIOR`) reads as water. These are `cube::World::getBlock`'s rules.
- **When:** on the game thread (a World step, `frame.begin`, `sim.tick`). The call holds `cube::World.lock`, under which the
  zone thread clears a zone's slot before it deletes the zone, and a zone enters its slot only when it is built.
- **Primitive:** `terrain`. **Side:** either.
- **Errors:** `KY_E_NOT_FOUND` when the point is in no loaded zone, x or y outside 0 to 2^24 - 1 included (never read it as
  air); `KY_E_INVALID_ARG` when `out` is NULL; and the guard's.
- **Since:** 1.4 (`add-skills-unleashed-multiplayer` 10.1).

### `creature_hit`

A hit by one creature on another through the game's own `cube::World::hitCreature`, as a melee hit: armor (resistance for a
spell), dodge, block and mana shield, the hit flash, the damage number, the kill, its XP and the threat. The stun and the knock
are the mod's, exactly: no damage-free second hit for a stun, and no frame offset. The [combat events](events.md#combat) are
raised for it as for the game's own hits.

- **C:** `KyubuResult creature_hit(KyubuModHandle self, KyubuCreature attacker, KyubuCreature target, const KyubuHit* hit, int* landed)`.
- **C++:** `KyubuResult kyubu::Mod::creature_hit(KyubuCreature attacker, KyubuCreature target, const KyubuHit* hit, int* landed)`.
- **Lua:** `kyubu.game.hit(attacker, target, {damage =, stun_ms =, knock = {x, y, z}, magic =, ignore_defense =})` (also `kyubu.game.creature_hit`) returns `true` when the hit
  went through, `false` when it was void (a dead target), dodged or blocked, or `nil` and the reason. `attacker` may be `nil`.
- **Units:** `damage` before armor (negative heals); `stun_ms` 0 to `KY_HIT_STUN_MAX` (60000); `knock` x east, y north, z up, in
  blocks per second, the direction the game's own hits carry (applyHit turns it into the knockback); `KY_HIT_MAGIC` takes the
  target's resistance off instead of its armor. `KY_HIT_IGNORE_DEFENSE` (1.6) takes neither off and raises no
  `combat.hit_defense`, so `damage` reaches the target in full (a mana shield, a block and `combat.hit` handlers still apply).
  A hit with no attacker has nothing taken off with or without it.
- **When:** inside a World step: a `sim.world_step` handler, or later in the same step. Elsewhere `KY_E_PHASE`. The step's
  output and set of changed zones are the loader's (`cube::World::worldStepSite`).
- **Joined client:** the game does not apply a client's hit there but sends it to the server, as it does its own; the target
  may not be the client's own player (the game skips it: `false`).
- **Primitive:** `world_step`. **Side:** either.
- **Errors:** `KY_E_INVALID_ARG` for a NULL `hit`, a `size` below `sizeof(KyubuHit)`, a number that is not finite, `stun_ms` out of
  range or an undefined flag; `KY_E_PHASE` outside a step; `KY_E_UNSAFE` from inside another `creature_hit` or a combat event
  handler; `KY_E_UNAVAILABLE` for `KY_HIT_IGNORE_DEFENSE` where `hit_defense` is unavailable; `KY_E_GONE`; and the guard's.
- **Since:** 1.4 (`add-skills-unleashed-multiplayer` 10.2).

### `creature_state_get`

Reads a creature's movement and combat state into a `KyubuCreatureState`: position (units), velocity, knockback (`extra_vel`), mode,
ms in the mode, stun left, slow left, charge (`charged_mp`) and aim (`ray_hit`, blocks from the position), and, read only, the
hitbox `box` (`AppearanceData.scale`, blocks, centred on the position: the feet are at `pos z - box z / 2`). The caller sets `size`;
a `size` that ends before `box` (the 10.3 struct) gets everything but `box`. `fields` comes back as `KY_STATE_ALL`.
A 1.6 caller also gets `hp`, `accel`, `mp`, `roll_ms`, `riding_stamina`, `hit_flash`, `stealth` (0 to 1), `body_roll`
(the lean, degrees) and, read only, `contact` (`KY_CONTACT_GROUND`, `_WATER`, `_WALL`, from the last movement step) and
`moves` (`KY_MOVE_CLIMBING`, `_GLIDING`). Lua also has `on_ground`, `in_water`, `at_wall`, `climbing` and `gliding`.

- **C:** `KyubuResult creature_state_get(KyubuModHandle self, KyubuCreature c, KyubuCreatureState* out)`.
- **C++:** `KyubuResult kyubu::Mod::creature_state_get(KyubuCreature c, KyubuCreatureState* out)`.
- **Lua:** `kyubu.game.creature_state_get(c)`, or `c:state()`, returns `{pos = {x, y, z}, velocity, knock, aim, box, mode, mode_ms,
  stun_ms, slowed_ms, charge}`, or `nil` and the reason.
- **Primitive:** `creature_state` (and `handles`).
- **Side:** both, any creature of the calling side's World, on the game thread.
- **Errors:** `KY_E_INVALID_ARG` (a NULL or short `out`), `KY_E_GONE`; and the guard's.
- **Since:** 1.4 (add-skills-unleashed-multiplayer 10.3).

### `creature_state_set`

Writes the parts of a `KyubuCreatureState` that its `fields` names (`KY_STATE_POS`, `_VELOCITY`, `_KNOCK`, `_MODE`, `_MODE_MS`,
`_STUN`, `_SLOWED`, `_CHARGE`, `_AIM`; since 1.6 also `_HP`, `_ACCEL`, `_MP`, `_ROLL_MS`, `_RIDING_STAMINA`,
`_HIT_FLASH`, `_STEALTH`, `_BODY_ROLL`, none of them in `KY_STATE_ALL`). A rooted creature is still held at its next move step,
whatever is written. The game fades `hit_flash` and `body_roll` and raises or drains `stealth` every step.

- **C:** `KyubuResult creature_state_set(KyubuModHandle self, KyubuCreature c, const KyubuCreatureState* in)`.
- **C++:** `KyubuResult kyubu::Mod::creature_state_set(KyubuCreature c, const KyubuCreatureState* in)`.
- **Lua:** `kyubu.game.creature_state_set(c, t)`, or `c:set_state(t)`: writes the keys `t` has (those `creature_state` returns; a
  vector's part left out keeps its value); returns `true`, or `nil` and the reason.
- **Primitive:** `creature_state` (and `handles`).
- **Side:** both, for a creature the calling side owns, on the game thread.
- **Errors:** `KY_E_INVALID_ARG` (a NULL or short `in`, a field bit that is not defined, a float that is not finite, a mode above
  255, a position beyond 2^47 units), `KY_E_GONE`, `KY_E_SIDE`; and the guard's.
- **Since:** 1.4 (add-skills-unleashed-multiplayer 10.3).

### `shot_take`

The projectile packets (packet 9) the joined clients sent since the last take, oldest first. Each `KyubuShot` holds the connection
it came on (the player's creature id + 1) and the game's 0x70-byte `cube::Projectile` as sent: the shooter's id, the start, the
velocity, the client's damage, the kind. The game's own packet is not changed: the server still relays it to the other clients.
Packets are kept only from a mod's first call on, at most 256 (past that the oldest go, logged once).

- **C:** `KyubuResult shot_take(KyubuModHandle self, KyubuShot* out, uint32_t max, uint32_t* count)`.
- **C++:** `KyubuResult kyubu::Mod::shot_take(KyubuShot* out, uint32_t max, uint32_t* count)`.
- **Lua:** `kyubu.game.shots()` returns a list of `{ connection =, data = }` (data is the 0x70 bytes as a string), an empty list
  when none, or `nil` and the reason.
- **Primitive:** `player_shots`.
- **Side:** server, Server.exe only, on the game thread.
- **Errors:** `KY_E_INVALID_ARG` (a NULL `count`, a NULL `out` with `max` above 0, a short `out[i]`); and the guard's.
- **Since:** 1.4 (add-skills-unleashed-multiplayer 10.9).

### `projectile_push`

Copies one `cube::Projectile` into the server World's projectile list with the game's own push. The World's projectile step flies it
from the next step on, stops it on blocks and makes its hits, as for a monster's shot. It is not sent to the clients.

- **C:** `KyubuResult projectile_push(KyubuModHandle self, const uint8_t* data, uint32_t len)` (`len` is `KY_SHOT_DATA_SIZE`).
- **C++:** `KyubuResult kyubu::Mod::projectile_push(const uint8_t* data, uint32_t len)`.
- **Lua:** `kyubu.game.projectile_push(data)` (a 0x70-byte string) returns `true`, or `nil` and the reason.
- **Primitive:** `player_shots`.
- **Side:** server, Server.exe only; inside a World step (`sim.world_step`, or later in the same step).
- **Errors:** `KY_E_PHASE` outside a step, `KY_E_INVALID_ARG` (a NULL `data`, another `len`); and the guard's.
- **Since:** 1.4 (add-skills-unleashed-multiplayer 10.9).

### `worldgen_block_get`

A block of the zone being generated. `world_block` cannot see that zone (it is not in its region slot yet).

- **C:** `KyubuResult worldgen_block_get(KyubuModHandle self, int32_t x, int32_t y, int32_t z, KyubuBlock* out)`.
- **C++:** `KyubuResult kyubu::Mod::worldgen_block_get(int32_t x, int32_t y, int32_t z, KyubuBlock* out)`.
- **Lua:** `kyubu.game.worldgen_block_get(x, y, z)` returns the type byte and the red, green and blue, or `nil` and
  `"outside"`, or `nil` and the reason. The coordinates are rounded down.
- **Units:** blocks; x east, y north, z up. The answer follows `world_block`'s rules (solid under a column, water or air above).
- **When:** only inside a `worldgen.zone` handler, on the zone thread, for the zone of that event (block x from `zone_x * 256`,
  y from `zone_y * 256`, 256 columns each way). No lock is taken: the zone is not yet in its region slot, so only that thread
  sees it.
- **Primitive:** `worldgen`. **Side:** the side `worldgen.zone` runs on (the server side in single player and on `Server.exe`,
  the client side on a joined `Cube.exe`); a handle of the other side gets `KY_E_SIDE`.
- **Errors:** `KY_E_NOT_FOUND` when x, y is outside the zone; `KY_E_INVALID_ARG` when `out` is NULL; `KY_E_PHASE` outside
  the event; `KY_E_SIDE`; `KY_E_UNAVAILABLE` where `worldgen` is.
- **Since:** 1.4 (`add-structure-generation` 5.2).

### `worldgen_block_set`

Writes one block of the zone being generated.

- **C:** `KyubuResult worldgen_block_set(KyubuModHandle self, int32_t x, int32_t y, int32_t z, const KyubuBlock* block)`.
- **C++:** `KyubuResult kyubu::Mod::worldgen_block_set(int32_t x, int32_t y, int32_t z, const KyubuBlock& block)`.
- **Lua:** `kyubu.game.worldgen_block_set(x, y, z, type, r, g, b)` returns `true`, or `nil` and `"outside"` (not written),
  or `nil` and the reason. The colour defaults to 0.
- **Units:** blocks. The type byte is the kind in bits 0 to 4 (1 solid; 4 and up the ground kinds) and `KY_BLOCK_INTERIOR`
  for a block inside a building, as the game's own buildings have.
- **The write:** the game's own `cube::World::setBlock` with the zone given. A column grows up or down to hold z (when it
  grows down, the blocks it gains are rock); air above a column is not stored; at z 0 and below a block with no kind and
  without `KY_BLOCK_INTERIOR` is stored as water. Writes outside the zone's columns, or outside `KY_WORLDGEN_Z_MIN` (-256) to
  `KY_WORLDGEN_Z_MAX` (1023), are not made: they are counted, and the loader logs each mod's count once per zone.
  Generation runs again each time the zone is generated, so a write is not saved: make it again in every event.
- **When:** only inside a `worldgen.zone` handler, on the zone thread, for the zone of that event (block x from `zone_x * 256`,
  y from `zone_y * 256`, 256 columns each way). No lock is taken: the zone is not yet in its region slot, so only that thread
  sees it.
- **Primitive:** `worldgen`. **Side:** the side `worldgen.zone` runs on (the server side in single player and on `Server.exe`,
  the client side on a joined `Cube.exe`); a handle of the other side gets `KY_E_SIDE`.
- **Errors:** `KY_E_REFUSED` when the block is outside the zone or the z range (nothing written); `KY_E_INVALID_ARG` when
  `block` is NULL; `KY_E_PHASE` outside the event; `KY_E_SIDE`; `KY_E_UNAVAILABLE`.
- **Since:** 1.4 (`add-structure-generation` 5.2).

### `worldgen_blocks_get`

`worldgen_block_get` for many blocks in one call, for a mod that reads thousands of them.

- **C:** `KyubuResult worldgen_blocks_get(KyubuModHandle self, KyubuWorldgenCell* cells, uint32_t count)`.
- **C++:** `KyubuResult kyubu::Mod::worldgen_blocks_get(KyubuWorldgenCell* cells, uint32_t count)`.
- **Lua:** `kyubu.game.worldgen_blocks_get({x, y, z, x, y, z, ...})` returns a flat list of type, red, green and blue for each
  cell, or `nil` and the reason.
- **Units:** a `KyubuWorldgenCell` is the block's x, y and z and a `KyubuBlock`, which the call fills in by `worldgen_block_get`'s rules.
- **When:** as `worldgen_block_get`: only inside a `worldgen.zone` handler, for the zone of that event.
- **Primitive:** `worldgen`. **Side:** the side `worldgen.zone` runs on; a handle of the other side gets `KY_E_SIDE`.
- **Errors:** `KY_E_NOT_FOUND`, with nothing read, when a cell's column is outside the zone; `KY_E_INVALID_ARG` when `cells` is
  NULL with a count; `KY_E_PHASE` outside the event; `KY_E_SIDE`; `KY_E_UNAVAILABLE`, also from a 1.5 loader built before this call.
- **Since:** 1.5 (appended to the table: check its size).

### `worldgen_blocks_set`

`worldgen_block_set` for many blocks in one call.

- **C:** `KyubuResult worldgen_blocks_set(KyubuModHandle self, const KyubuWorldgenCell* cells, uint32_t count, uint32_t* written)`.
- **C++:** `KyubuResult kyubu::Mod::worldgen_blocks_set(const KyubuWorldgenCell* cells, uint32_t count, uint32_t* written = nullptr)`.
- **Lua:** `kyubu.game.worldgen_blocks_set({x, y, z, type, r, g, b, ...})` returns the cells written, or `nil` and the reason.
- **Units:** a `KyubuWorldgenCell` is the block's x, y and z and a `KyubuBlock`. Cells are written in order, each by
  `worldgen_block_set`'s rules.
- **When:** as `worldgen_block_set`: only inside a `worldgen.zone` handler, for the zone of that event.
- **Primitive:** `worldgen`. **Side:** the side `worldgen.zone` runs on; a handle of the other side gets `KY_E_SIDE`.
- **Errors:** a cell outside the zone or the z range is not made and not counted in `*written`, and the call still returns `KY_OK`.
  `KY_E_INVALID_ARG` when `cells` is NULL with a count; `KY_E_PHASE`; `KY_E_SIDE`; `KY_E_UNAVAILABLE`, also from a 1.5 loader built
  before this call.
- **Since:** 1.5 (appended to the table: check its size).

### `worldgen_fill`

Fills a box of the zone being generated with one block (air included: a box of air carves).

- **C:** `KyubuResult worldgen_fill(KyubuModHandle self, int32_t x0, int32_t y0, int32_t z0, int32_t x1, int32_t y1, int32_t z1, const KyubuBlock* block, uint32_t* written, uint32_t* clipped)`.
- **C++:** `KyubuResult kyubu::Mod::worldgen_fill(int32_t x0, int32_t y0, int32_t z0, int32_t x1, int32_t y1, int32_t z1, const KyubuBlock& block, uint32_t* written, uint32_t* clipped)`.
- **Lua:** `kyubu.game.worldgen_fill(x0, y0, z0, x1, y1, z1, type, r, g, b)` returns the cells written and the cells left
  out, or `nil` and the reason.
- **Units:** blocks; the box holds the cells x0 <= x < x1, y0 <= y < y1, z0 <= z < z1. `*written` and `*clipped` (each may
  be NULL) get the cells written and the cells outside the zone or the z range.
- **The write:** the game's own `cube::World::setBlock` with the zone given. A column grows up or down to hold z (when it
  grows down, the blocks it gains are rock); air above a column is not stored; at z 0 and below a block with no kind and
  without `KY_BLOCK_INTERIOR` is stored as water. Writes outside the zone's columns, or outside `KY_WORLDGEN_Z_MIN` (-256) to
  `KY_WORLDGEN_Z_MAX` (1023), are not made: they are counted, and the loader logs each mod's count once per zone.
  Generation runs again each time the zone is generated, so a write is not saved: make it again in every event.
- **When:** only inside a `worldgen.zone` handler, on the zone thread, for the zone of that event (block x from `zone_x * 256`,
  y from `zone_y * 256`, 256 columns each way). No lock is taken: the zone is not yet in its region slot, so only that thread
  sees it.
- **Primitive:** `worldgen`. **Side:** the side `worldgen.zone` runs on (the server side in single player and on `Server.exe`,
  the client side on a joined `Cube.exe`); a handle of the other side gets `KY_E_SIDE`.
- **Errors:** `KY_E_INVALID_ARG` when `block` is NULL, a max is below its min, or the box has more than 2^24 cells;
  `KY_E_PHASE` outside the event; `KY_E_SIDE`; `KY_E_UNAVAILABLE`. A box wholly outside the zone is `KY_OK` with 0 written.
- **Since:** 1.4 (`add-structure-generation` 5.2).

### `worldgen_stamp`

Stamps a voxel model into the zone being generated, turned by quarter turns, with the loader's own block loop (design D3), so
what a structure piece looks like in `kyubu-structures` is what the game gets.

- **C:** `KyubuResult worldgen_stamp(KyubuModHandle self, const KyubuVoxelModel* model, int32_t x, int32_t y, int32_t z, int32_t rotation, uint32_t flags, uint32_t* written, uint32_t* clipped)`.
- **C++:** `KyubuResult kyubu::Mod::worldgen_stamp(const KyubuVoxelModel& model, int32_t x, int32_t y, int32_t z, int32_t rotation, uint32_t flags, uint32_t* written, uint32_t* clipped)`.
- **Lua:** `kyubu.game.worldgen_stamp({size_x =, size_y =, size_z =, voxels =}, x, y, z, rotation, {air =, interior =})`
  returns the cells written and the cells left out, or `nil` and the reason. `voxels` is a string of 4 bytes a voxel (red,
  green, blue, type); `rotation` and the options may be left out.
- **Units:** `KyubuVoxelModel` holds `size_x`, `size_y`, `size_z` (1 to `KY_STAMP_MAX_SIDE`, 256) and the voxels, voxel
  (x, y, z) at `voxels[x + size_x * (y + size_y * z)]`. `rotation` is quarter turns counter-clockwise about z, taken mod 4
  (the turn of `structgen`'s pieces); x, y, z is the lowest corner of the turned model, in blocks. A voxel of kind 0 is empty:
  skipped, or written as air with `KY_STAMP_AIR`; `KY_STAMP_INTERIOR` adds `KY_BLOCK_INTERIOR` to every block written (air
  included). Empty voxels skipped count in neither `*written` nor `*clipped`.
- **The write:** the game's own `cube::World::setBlock` with the zone given. A column grows up or down to hold z (when it
  grows down, the blocks it gains are rock); air above a column is not stored; at z 0 and below a block with no kind and
  without `KY_BLOCK_INTERIOR` is stored as water. Writes outside the zone's columns, or outside `KY_WORLDGEN_Z_MIN` (-256) to
  `KY_WORLDGEN_Z_MAX` (1023), are not made: they are counted, and the loader logs each mod's count once per zone.
  Generation runs again each time the zone is generated, so a write is not saved: make it again in every event.
- **When:** only inside a `worldgen.zone` handler, on the zone thread, for the zone of that event (block x from `zone_x * 256`,
  y from `zone_y * 256`, 256 columns each way). No lock is taken: the zone is not yet in its region slot, so only that thread
  sees it.
- **Primitive:** `worldgen`. **Side:** the side `worldgen.zone` runs on (the server side in single player and on `Server.exe`,
  the client side on a joined `Cube.exe`); a handle of the other side gets `KY_E_SIDE`.
- **Errors:** `KY_E_INVALID_ARG` for a NULL or short model (`size` below `sizeof(KyubuVoxelModel)`), a side outside 1 to
  256, NULL voxels or an unknown flag; `KY_E_PHASE` outside the event; `KY_E_SIDE`; `KY_E_UNAVAILABLE`.
- **Since:** 1.4 (`add-structure-generation` 5.2).

### `worldgen_object_add`

Adds an object to the zone being generated: a door, a chest, furniture or a trap, as the game's generators add theirs (its
constructor, then its push into the zone's object list), with an empty inventory.

- **C:** `KyubuResult worldgen_object_add(KyubuModHandle self, const KyubuWorldgenObject* object, uint32_t* index)`.
- **C++:** `KyubuResult kyubu::Mod::worldgen_object_add(const KyubuWorldgenObject& object, uint32_t* index)`.
- **Lua:** `kyubu.game.worldgen_object_add{type =, pos = {x, y, z}, rotation =, box = {x, y, z}, state =}` returns the
  object's index in the zone's list (from 0), or `nil` and `"outside"`, or `nil` and the reason. `rotation` 0 and `state` 1
  when absent.
- **Units:** `type` is a game object type, 0 to 127 (1 door, 2 big door, 3 window, 7 spike trap, 10 chest, 12 table, 16 stool,
  19 bed, 24 barrel; `mapping/types/world.toml`, `cube::ZoneObject.type`). `pos` is world units (65,536 per block): the middle
  of the footprint, at its bottom. `rotation` is quarter turns about z, taken mod 4. `box` is the size in blocks before the turn
  (a door is 2 x 1 x 3), each side 0 to 64. `state` 1 is a closed door (it collides) or an unopened chest, 0 open or used, 2 a
  stocked chest that spills its inventory (empty here) on first use.
- **Saved state:** the event runs before the zone's saved state is applied. The game restores one state byte per object when
  the zone has as many objects as when it was saved, so an object added in every event keeps its state (an opened chest stays
  open); adding a different number of objects on another run voids the zone's saved object states, the game's own included.
- **When:** as `worldgen_block_set`: only inside a `worldgen.zone` handler, for the zone of that event. `KY_E_REFUSED` when
  `pos` is outside the zone's columns or the z range.
- **Primitive:** `worldgen_objects`. **Side:** the side `worldgen.zone` runs on; a handle of the other side gets `KY_E_SIDE`.
- **Errors:** `KY_E_INVALID_ARG` for a NULL or short `object`, a type outside 0 to 127, a box side outside 0 to 64, a state
  above 2; `KY_E_REFUSED`; `KY_E_PHASE`; `KY_E_SIDE`; `KY_E_UNAVAILABLE`.
- **Since:** 1.4 (`add-structure-generation` 5.3).

### `worldgen_light_add`

Adds a light to the zone being generated: a game plant model (a torch, a lantern) drawn without collision, lit as the game's
wall torches are.

- **C:** `KyubuResult worldgen_light_add(KyubuModHandle self, const KyubuWorldgenLight* light)`.
- **C++:** `KyubuResult kyubu::Mod::worldgen_light_add(const KyubuWorldgenLight& light)`.
- **Lua:** `kyubu.game.worldgen_light_add{type =, pos =, scale =, rotation =, color = {r, g, b}, lit =, support =, sway =}`
  returns `true`, or `nil` and `"outside"`, or `nil` and the reason. `scale` 0.0625 (the game's wall torch), `rotation` 0,
  `color` white and `lit` true when absent.
- **Units:** `type` is a plant model, 0 to 127 (13 lantern, 14 plant torch, 51 to 54 torches red, green, blue, yellow,
  56 chandelier; `cube::Plant.type`). `pos` is world units. `scale` is blocks per voxel of the model, above 0 and at most 4;
  `rotation` degrees about z; `color` the light's red, green, blue, 0 to 4 (the game's yellow torch is 0.8, 0.7, 0.2).
  `flags`: `KY_WG_LIGHT_LIT` gives light, `KY_WG_LIGHT_SUPPORT` has the saved state remove it when the block under it is gone,
  `KY_WG_LIGHT_SWAY` sways. The game fills the light's daylight at the end of the zone's generation.
- **When:** as `worldgen_block_set`. `KY_E_REFUSED` when `pos` is outside the zone or the z range.
- **Primitive:** `worldgen_objects`. **Side:** the side `worldgen.zone` runs on; a handle of the other side gets `KY_E_SIDE`.
- **Errors:** `KY_E_INVALID_ARG` for a NULL or short `light`, a type outside 0 to 127, a scale outside (0, 4], a colour
  outside 0 to 4, an unknown flag; `KY_E_REFUSED`; `KY_E_PHASE`; `KY_E_SIDE`; `KY_E_UNAVAILABLE`.
- **Since:** 1.4 (`add-structure-generation` 5.3).

### `worldgen_chest_stock`

Puts random loot into a chest that `worldgen_object_add` added, so that it drops items when first opened.

- **C:** `KyubuResult worldgen_chest_stock(KyubuModHandle self, uint32_t index, int32_t level, int32_t rarity, uint32_t count)`.
- **C++:** `KyubuResult kyubu::Mod::worldgen_chest_stock(uint32_t index, int32_t level, int32_t rarity, uint32_t count)`.
- **Lua:** none yet.
- **Units:** `index` is the one `worldgen_object_add` gave in this event; the object must be a chest (type 10). `level` is the
  item level (the zone's is `worldgen_site`'s `cell_level`), `rarity` 0 to 4, `count` 1 to 8 items. The items come from the
  game's own random generators, as a new creature's loot does. The chest's state becomes 2.
- **Saved state:** as `worldgen_object_add`: an opened chest stays open. The items are not saved, so a chest not yet opened is
  stocked again, with new items, when its zone is generated again.
- **When:** only inside a `worldgen.zone` handler (or `structure.built`), after the chest was added.
- **Primitive:** `worldgen_loot`. **Side:** the side `worldgen.zone` runs on. Cube.exe only (`KY_E_UNAVAILABLE` on
  Server.exe).
- **Errors:** `KY_E_NOT_FOUND` for an index with no object; `KY_E_INVALID_ARG` for an object that is no chest or a number out
  of range; `KY_E_PHASE`; `KY_E_SIDE`; `KY_E_UNAVAILABLE`.
- **Since:** after 1.6; not in a release yet.

### `worldgen_plants_remove`

Removes the plants of the zone being generated whose position lies in a block box. Grass, flowers and reeds are not blocks but
entries of the zone's plant list, each standing at a position, so a write that cuts the ground leaves the grass of that column
hanging in the air (or buried in a block written over it); this takes them away.

- **C:** `KyubuResult worldgen_plants_remove(KyubuModHandle self, const int32_t min[3], const int32_t max[3], uint32_t* removed)`.
- **C++:** `KyubuResult kyubu::Mod::worldgen_plants_remove(const int32_t min[3], const int32_t max[3], uint32_t* removed)`.
- **Lua:** none yet.
- **Units:** `min` and `max` are block coordinates, both ends included. A plant stands at its base: a blade of grass on the
  ground block at z is at z + 1, so a column cut down to z is cleared by a box from z to its top. `*removed` (may be NULL) gets
  how many plants went.
- **When:** as `worldgen_block_set`: only inside a `worldgen.zone` handler, for the zone of that event.
- **Primitive:** `worldgen_objects`. **Side:** the side `worldgen.zone` runs on; a handle of the other side gets `KY_E_SIDE`.
- **Errors:** `KY_E_INVALID_ARG` for a NULL `min` or `max`, or a min above its max; `KY_E_PHASE`; `KY_E_SIDE`;
  `KY_E_UNAVAILABLE`.
- **Since:** 1.4 (`add-dragon-den`, the den's hood).

### `worldgen_spawn_add`

Adds a creature spawn to the zone being generated. The game makes the creature from it when a player comes within its radius,
as for its own spawns, and remembers its death with the zone.

- **C:** `KyubuResult worldgen_spawn_add(KyubuModHandle self, const KyubuWorldgenSpawn* spawn, int64_t* creature_id)`.
- **C++:** `KyubuResult kyubu::Mod::worldgen_spawn_add(const KyubuWorldgenSpawn& spawn, int64_t* creature_id)`.
- **Lua:** `kyubu.game.worldgen_spawn_add{type =, hostile =, level =, pos =, rotation =, radius =, flags =, power_base =}`
  returns the id the creature will have, or `nil` and `"outside"`, or `nil` and the reason. `hostile` 1, `rotation` 0,
  `radius` 0, `flags` 0 and `power_base` 0 when absent.
- **Units:** `entity_type` is a `cube::EntityType` (`game_enum`), `hostile_type` a `cube::HostileType` (1 hostile, 2 friendly,
  6 a target: the game's dungeon chests are spawns of type 6), `level` 1 or more, `pos` world units, `rotation` degrees about
  z, `radius` blocks (0: the game's 200). `appearance_flags` are ORed into the appearance flags (0x200 elite, 0x1000 a dungeon
  monster, which gets no elite roll); `power_base` is the "+N" after the name, 0 to 4.
- **What the loader does:** a `cube::Spawn` from the game's allocator and constructor; the appearance from the entity type and
  the worn items at the level, by the game's own calls, as `generateZone` dresses its spawns. The game puts the mission
  population after the zone's own spawns and deletes it from `base_spawn_count` on when it refreshes the population; the spawn is
  put in at `base_spawn_count` and the count raised, so a refresh keeps it. Its id is the game's rule, `((zone_y << 16) +
  zone_x) << 8 + index`, with the index counted down from 255, so it never meets an id the game gives.
- **When:** only inside a `worldgen.zone` handler. **Side:** only where creatures are owned, the server side (`Server.exe`,
  single player); on a joined `Cube.exe` the event runs on the client side and the call gets `KY_E_SIDE` (its zones get the
  server's creatures).
- **Limits:** at most `KY_WORLDGEN_SPAWNS_MAX` (64) a zone, and none when the zone already holds 192 spawns: `KY_E_REFUSED`.
- **Primitive:** `worldgen_spawns`.
- **Errors:** `KY_E_INVALID_ARG` for a NULL or short `spawn`, a level below 1, a hostile type outside 1 to 255, a power_base
  above 4, a negative radius; `KY_E_REFUSED` (outside the zone or the z range, or the limits); `KY_E_PHASE`; `KY_E_SIDE`;
  `KY_E_UNAVAILABLE`.
- **Since:** 1.4 (`add-structure-generation` 5.3).

### `worldgen_ground_height`

The ground at a block column: the z of the highest solid block (a kind other than air and water), so the block at that z is
solid and the one above it is not.

- **C:** `KyubuResult worldgen_ground_height(KyubuModHandle self, int32_t x, int32_t y, uint32_t flags, int32_t* z)`.
- **C++:** `KyubuResult kyubu::Mod::worldgen_ground_height(int32_t x, int32_t y, int32_t* z, uint32_t flags)`.
- **Lua:** `kyubu.game.worldgen_ground_height(x, y, terrain)` returns z, or `nil` and `"outside"`, or `nil` and the reason.
  `terrain` true is `KY_GROUND_TERRAIN`.
- **Units:** x, y, z in blocks.
- **What the loader does:** without flags it reads the zone being generated, as the game left it at the event (its trees,
  houses and dungeons included); a column with no solid block stored answers the one under it (the game's rock). With
  `KY_GROUND_TERRAIN` it calls the game's terrain function `cube::World::terrainHeight` with no zone and answers
  floor(height) + 1: the top of a plain column before trees, cliffs, rivers and buildings (probe `worldgen-site-0720`: a plain
  column's top block is at floor(height) + 1, and the height is the same with the zone and without). It works for any column
  whose region is loaded, so a structure can ask about columns of zones not generated yet; the height comes from the seed and the
  loaded regions' records, so a column near a region not made yet may get another answer once it is.
- **When:** only inside a `worldgen.zone` handler. **Side:** the side `worldgen.zone` runs on.
- **Flags of the zone's blocks (1.7):** `KY_GROUND_BELOW` searches down from the z that `*z` holds on the way in, and the answer
  is never above it (under a column it is that z: the game's rock). `KY_GROUND_NO_TREES` passes trunks and leaves (block kinds 7
  and 8), so the answer is the ground under a tree. Neither goes with `KY_GROUND_TERRAIN`. A loader before 1.7 answers
  `KY_E_INVALID_ARG`.
- **Primitive:** `worldgen_terrain`.
- **Errors:** `KY_E_NOT_FOUND` for a column outside the zone (no flags) or in no loaded region (`KY_GROUND_TERRAIN`);
  `KY_E_INVALID_ARG` for a NULL `z` or an unknown flag; `KY_E_PHASE`; `KY_E_SIDE`; `KY_E_UNAVAILABLE`.
- **Since:** 1.4 (`add-structure-generation` 5.4).

### `worldgen_site`

What the game put in the zone being generated: its map cell (a dungeon, a palace, a portal, a city quarter) and the scenery
record of its 8 by 8 square (a settlement, ruins, a castle, ...).

- **C:** `KyubuResult worldgen_site(KyubuModHandle self, KyubuWorldgenSite* out)`.
- **C++:** `KyubuResult kyubu::Mod::worldgen_site(KyubuWorldgenSite* out)`.
- **Lua:** `kyubu.game.worldgen_site()` returns a table: the booleans `dungeon`, `palace`, `settlement`, `ruins`, `claimed`,
  and `flags`, `cell_kind`, `cell_style`, `cell_level`, `cell_power`, `record_kind`, `structure` (a claimed site only); or
  `nil` and the reason.
- **Units:** `flags` are `KY_SITE_` bits: `KY_SITE_DUNGEON` (cell kind 3, the game ran its dungeon generator), `KY_SITE_PALACE`
  (cell kind 5, the large one), `KY_SITE_SETTLEMENT` and `KY_SITE_RUINS` (record kinds 1 and 5, the game ran its house generator
  for the zone). `cell_style` is a dungeon's kind (0 castle, 1 ruins, 2 catacombs, 3 palace, 4 temple, 5 pyramid);
  `cell_level` the zone's level; `cell_power` the "+N", 0 to 4. `record_kind`: 1 settlement, 2 mountain, 3 forest, 4 lake,
  5 ruins, 10 portal, 14 castle (the names past 1 and 14 are Infinite-Cubes', not seen in play). `KY_SITE_STRUCTURE`: a mod
  structure with placement `vanilla_dungeon` claimed the zone's dungeon, so the game did not build it; `KY_SITE_DUNGEON` is
  clear and `structure` (C: `const char*`, good while the game runs; NULL otherwise) is its `"<mod id>:<id>"`
  ([structures.md](structures.md), Placement). The cell fields stay the game's.
- **What the loader does:** reads the zone's cell from `cube::Region.cells` and the record from `cube::Region.records`, in
  the zone's region, the two `generateZone` tests before its dungeon and house generators; for a dungeon cell, asks the
  structure registry whether a structure claimed it.
- **When:** only inside a `worldgen.zone` handler. **Side:** the side `worldgen.zone` runs on.
- **Primitive:** `worldgen_site`.
- **Errors:** `KY_E_INVALID_ARG` for a NULL or short `out`; `KY_E_NOT_FOUND` when the zone's region is not loaded (not seen:
  the game reads it to generate the zone); `KY_E_PHASE`; `KY_E_SIDE`; `KY_E_UNAVAILABLE`.
- **Since:** 1.4 (`add-structure-generation` 5.4).

### `structure_register`

Lays one of the caller's structures with a custom generator instead of the built-in grower. A mod's structures are the
`<id>.structure.toml` files directly in the `structures/` folder of its assets, with the piece folders they name, loaded at boot;
each is named `<mod id>:<id>`. The loader places them in the world from the seed and builds the part of each instance that lies
in a zone when the zone is generated, before `worldgen.zone` (event `structure.built` after each).

- **C:** `KyubuResult structure_register(KyubuModHandle self, const char* id, KyubuStructureGenerator generator, void* user)`,
  with `typedef void (KYUBU_CALL* KyubuStructureGenerator)(KyubuModHandle self, KyubuStructureBuilder* builder, void* user)`.
- **Units:** `id` is the structure's own id, without the `<mod id>:` prefix. A NULL `generator` gives the grower back.
- **What the loader does:** the structure file's pieces, rules, terrain and placement stand; the generator lays each attempt
  through the `structure_builder_` calls, and the attempt is validated as the grower's (no overlap, all connectors closed,
  reachable, the requirements): an invalid one is tried again with the next attempt's seed, `growth.layout_tries` times, and the
  last is marked failed and not built. A layout that leaves `growth.reach` is refused (a zone it reaches into could not find
  it). The layouts already made are dropped. The generator runs on the zone thread while a zone is generated (or on the caller's
  thread for `structure_layout`) and must not call the game.
- **Lua:** `kyubu.structure_register(id, fn)` (every trust level): `fn(b)` gets a builder object whose methods are the builder
  calls below; `nil` for `fn` gives the grower back. Returns `true`, or `nil` and the reason. A Lua error in `fn` is logged and
  fails the attempt ([structures.md](structures.md#lua)).
- **When:** any time; usually in `kyubu_mod_init`. **Side:** either.
- **Primitive:** none (data).
- **Errors:** `KY_E_NOT_FOUND` when the caller has no structure `id`; `KY_E_INVALID_ARG` for a NULL `id` or a handle that is no
  mod's.
- **Since:** 1.4 (`add-structure-generation` 5.5).

### `structure_builder_attempt`

The attempt a custom generator is laying: the anchor block (its column, its z by the structure's terrain rule) and the attempt's
number, 0 first.

- **C:** `KyubuResult structure_builder_attempt(KyubuModHandle self, KyubuStructureBuilder* b, KyubuStructureAttempt* out)`.
- **Lua:** `b:attempt()` returns `{x =, y =, z =, attempt =}`.
- **When:** inside the generator's call, with its builder (for every `structure_builder_` call). **Side:** either.
- **Errors:** `KY_E_PHASE` for another builder or outside the call; `KY_E_INVALID_ARG` for a NULL or short `out`.
- **Since:** 1.4 (`add-structure-generation` 5.5).

### `structure_builder_random`

A number in [0, `bound`) from the attempt's generator, the whole 32 bits for `bound` 0. The same on every build and both exes;
the C library's `rand()` must not be used (it would change the game's zones).

- **C:** `KyubuResult structure_builder_random(KyubuModHandle self, KyubuStructureBuilder* b, uint32_t bound, uint32_t* out)`.
- **Lua:** `b:random([bound])` returns the number.
- **Side:** either.
- **Errors:** `KY_E_PHASE`; `KY_E_INVALID_ARG` for a NULL `out`.
- **Since:** 1.4 (`add-structure-generation` 5.5).

### `structure_builder_piece`

The index of a piece of the structure by its name (its `.cub`'s stem).

- **C:** `KyubuResult structure_builder_piece(KyubuModHandle self, KyubuStructureBuilder* b, const char* name, int32_t* index)`.
- **Lua:** `b:piece(name)` returns the index, or `nil` and `"not found"`.
- **Side:** either.
- **Errors:** `KY_E_NOT_FOUND` for no such piece; `KY_E_PHASE`; `KY_E_INVALID_ARG` for a NULL `name` or `index`.
- **Since:** 1.4 (`add-structure-generation` 5.5).

### `structure_builder_connector`

The index of a connector of a piece by its name (the sidecar's `name`).

- **C:** `KyubuResult structure_builder_connector(KyubuModHandle self, KyubuStructureBuilder* b, uint32_t piece, const char* name,
  int32_t* index)`.
- **Lua:** `b:connector(piece, name)` returns the index, or `nil` and `"not found"`.
- **Side:** either.
- **Errors:** `KY_E_NOT_FOUND` for no such piece or connector; `KY_E_PHASE`; `KY_E_INVALID_ARG` for a NULL `name` or `index`.
- **Since:** 1.4 (`add-structure-generation` 5.5).

### `structure_builder_place`

Puts a piece turned by `rotation` quarter turns counter-clockwise about z, with the lowest corner of the turned piece at x, y, z
(world blocks). `*placed` (may be NULL) gets its index in the layout.

- **C:** `KyubuResult structure_builder_place(KyubuModHandle self, KyubuStructureBuilder* b, uint32_t piece, int32_t x, int32_t y,
  int32_t z, int32_t rotation, int32_t* placed)`.
- **Lua:** `b:place(piece, x, y, z[, rotation])` returns the placed piece's index.
- **Side:** either.
- **Errors:** `KY_E_NOT_FOUND` for an unknown piece; `KY_E_PHASE`. An overlap is not refused here: validation finds it.
- **Since:** 1.4 (`add-structure-generation` 5.5).

### `structure_builder_attach`

Puts a piece so that its connector `conn` meets connector `at_conn` of placed piece `at` face to face, as the grower does
(`rotation` turns a vertical pair only; a horizontal pair has one turn).

- **C:** `KyubuResult structure_builder_attach(KyubuModHandle self, KyubuStructureBuilder* b, uint32_t at, uint32_t at_conn,
  uint32_t piece, uint32_t conn, int32_t rotation, int32_t* placed)`.
- **Lua:** `b:attach(at, at_conn, piece, conn[, rotation])` returns the placed piece's index, or `nil` and `"the connectors
  cannot meet"`.
- **Side:** either.
- **Errors:** `KY_E_REFUSED` when the connectors cannot meet (other kinds, facings that cannot be turned to meet, cells of other
  sizes); `KY_E_NOT_FOUND` for a wrong index; `KY_E_PHASE`.
- **Since:** 1.4 (`add-structure-generation` 5.5).

### `structure_builder_cap`

Closes connector `at_conn` of placed piece `at` with its kind's cap piece (`growth.cap`).

- **C:** `KyubuResult structure_builder_cap(KyubuModHandle self, KyubuStructureBuilder* b, uint32_t at, uint32_t at_conn,
  int32_t* placed)`.
- **Lua:** `b:cap(at, at_conn)` returns the cap's index.
- **Side:** either.
- **Errors:** as `structure_builder_attach`'s.
- **Since:** 1.4 (`add-structure-generation` 5.5).

### `structure_builder_fits`

Whether a piece placed so would fit, without placing it: `KY_FITS_FREE` when it overlaps no placed piece, `KY_FITS_LIMITS` when
it lies within `growth.reach` and `growth.height` around the anchor.

- **C:** `KyubuResult structure_builder_fits(KyubuModHandle self, KyubuStructureBuilder* b, uint32_t piece, int32_t x, int32_t y,
  int32_t z, int32_t rotation, uint32_t* flags)`.
- **Lua:** `b:fits(piece, x, y, z[, rotation])` returns two booleans, free and within.
- **Side:** either.
- **Errors:** `KY_E_NOT_FOUND` for an unknown piece; `KY_E_PHASE`; `KY_E_INVALID_ARG` for a NULL `flags`.
- **Since:** 1.4 (`add-structure-generation` 5.5).

### `structure_builder_open`

The connectors of placed pieces that meet no other: `pairs[2 i]` the placed piece, `pairs[2 i + 1]` the connector, at most `max`
pairs; `*count` gets how many there are. A valid layout has none left.

- **C:** `KyubuResult structure_builder_open(KyubuModHandle self, KyubuStructureBuilder* b, uint32_t* pairs, uint32_t max,
  uint32_t* count)`.
- **Lua:** `b:open()` returns `{ {placed =, connector =}, ... }`.
- **Side:** either.
- **Errors:** `KY_E_PHASE`; `KY_E_INVALID_ARG` for a NULL `count`, or NULL `pairs` with `max` above 0.
- **Since:** 1.4 (`add-structure-generation` 5.5).

### `structure_builder_fill`

A box of one block, min <= c < max; an air block carves. Fills are stamped before the pieces, after the terrain's carves and
foundations.

- **C:** `KyubuResult structure_builder_fill(KyubuModHandle self, KyubuStructureBuilder* b, int32_t x0, int32_t y0, int32_t z0,
  int32_t x1, int32_t y1, int32_t z1, const KyubuBlock* block)`.
- **Lua:** `b:fill(x0, y0, z0, x1, y1, z1, type, r, g, b)` returns `true`.
- **Side:** either.
- **Errors:** `KY_E_PHASE`; `KY_E_INVALID_ARG` for a NULL `block` or max < min on an axis.
- **Since:** 1.4 (`add-structure-generation` 5.5).

### `structure_builder_prop`

A prop of the layout, after the placed pieces' own. Its kind's `[props.<kind>]` table in the structure file says what it becomes;
its params come first, then the table's.

- **C:** `KyubuResult structure_builder_prop(KyubuModHandle self, KyubuStructureBuilder* b, const KyubuStructureProp* prop)`.
- **Units:** `pos` the lowest corner of its cells, `box` its cells, `facing` 0 +x, 1 +y, 2 -x, 3 -y, 4 +z, 5 -z; `params` holds
  `param_count` key, value pairs.
- **Lua:** `b:prop{kind =, pos = {x, y, z}, box = {x, y, z}, facing =, params = {key = value}}` returns `true`; `box` defaults
  to 1 each, `facing` to 0; number values in `params` are turned to text, in key order.
- **Side:** either.
- **Errors:** `KY_E_PHASE`; `KY_E_INVALID_ARG` for a NULL or short `prop`, a NULL or empty kind, a box side below 1, a facing
  outside 0 to 5, NULL params with a count above 0, a NULL key or value.
- **Since:** 1.4 (`add-structure-generation` 5.5).

### `structure_builder_fail`

Marks the attempt failed; `reason` (may be NULL) goes to the log. The next attempt is laid, up to `growth.layout_tries`.

- **C:** `KyubuResult structure_builder_fail(KyubuModHandle self, KyubuStructureBuilder* b, const char* reason)`.
- **Lua:** `b:fail([reason])` returns `true`.
- **Side:** either.
- **Errors:** `KY_E_PHASE`.
- **Since:** 1.4 (`add-structure-generation` 5.5).

### `structure_builder_ground`

For a custom generator: the ground at a block column from the game's terrain function, as `worldgen_ground_height` with
`KY_GROUND_TERRAIN` gives it. For a layout that depends on the land round its anchor (a building that stands higher among hills).

- **C:** `KyubuResult structure_builder_ground(KyubuModHandle self, KyubuStructureBuilder* b, int32_t x, int32_t y, int32_t* z)`.
- **Lua:** none (native mods only).
- **Units:** x, y, z in blocks.
- **What the loader does:** calls the ground the layout is laid on. Keep to columns of the anchor's region (64 zones, 16,384
  blocks a side), which is held whenever the instance is laid: a column of a region that is not held gives 0, and the layout is
  dropped for that zone. The terrain function gives the land before vegetation hills, cliffs and rivers: the zone's blocks can
  stand well above it (read them from `structure.built`).
- **Side:** either.
- **Errors:** `KY_E_PHASE`; `KY_E_INVALID_ARG` for a NULL `z`; `KY_E_UNAVAILABLE`.
- **Since:** 1.7.

### `structure_find`

The instances near a column: of one structure, or of all with a NULL `id`, whose anchor lies within `radius` blocks of x, y on
each axis, nearest first. Grid instances, and claimed dungeons (placement `vanilla_dungeon`) at their zone's centre column
(2026-11-18: claims were not listed before).

- **C:** `KyubuResult structure_find(KyubuModHandle self, const char* id, int32_t x, int32_t y, int32_t radius,
  KyubuStructureInstance* out, uint32_t max, uint32_t* count)`.
- **Units:** blocks; `out[i]` has the name, the anchor block and `flags`. `*count` gets how many there are, even past `max`.
- **What the loader does:** draws each square's anchor from the world seed (placement mode `grid`), then rejects it as the zones
  do: a zone holding a game site (dungeon, palace, settlement, ruins), the terrain conditions. An anchor whose region is not
  loaded cannot be checked: it is listed with `KY_INSTANCE_UNCHECKED` and z 0, and may be rejected once the region is.
- **When:** on the game thread (it takes the World's lock), or inside a `worldgen.zone` handler. **Side:** either.
- **Primitive:** `structures`.
- **Errors:** `KY_E_NOT_FOUND` for an unknown `id`; `KY_E_INVALID_ARG` for a NULL `count`, NULL `out` with `max` above 0, a short
  `out[i]`, a radius outside 0 to 65,536; `KY_E_PHASE` when no world is loaded; `KY_E_UNSAFE` off the game thread;
  `KY_E_UNAVAILABLE`.
- **Since:** 1.4 (`add-structure-generation` 5.5).

### `structure_layout`

The layout of one instance, as the zones build it: its box, its counts, and its placed pieces (name, position, turn, box).

- **C:** `KyubuResult structure_layout(KyubuModHandle self, const char* id, int32_t x, int32_t y, KyubuStructureLayout* out,
  KyubuStructurePiece* pieces, uint32_t max, uint32_t* count)`.
- **Units:** x, y is the anchor column `structure_find` lists. `out->flags` has `KY_LAYOUT_FAILED` for an instance with no valid
  layout (nothing is built there).
- **What the loader does:** checks that the column is the anchor of its square, then takes the layout from the cache or lays it
  (with the structure's custom generator, when it has one).
- **When:** on the game thread, or inside a `worldgen.zone` handler. **Side:** either.
- **Primitive:** `structures`.
- **Errors:** `KY_E_NOT_FOUND` for an unknown `id` or a column that is no instance's anchor; `KY_E_UNAVAILABLE` when the anchor's
  region (or one its layout needs) is not loaded; `KY_E_INVALID_ARG` for a NULL `id`, a NULL or short `out`, NULL `pieces` with
  `max` above 0, a short `pieces[i]`; `KY_E_PHASE`; `KY_E_UNSAFE`.
- **Since:** 1.4 (`add-structure-generation` 5.5).

### `area_plus_levels_set`

The four levels at which the missions and dungeons of a region roll their "+N" (the game's own: 5, 10, 15, 19).

- **C:** `KyubuResult area_plus_levels_set(KyubuModHandle self, const int32_t* levels)`. Four levels, each 0 to 127 and rising; NULL
  puts the game's back. **Lua:** `kyubu.game.area_plus_levels_set({40, 60, 80, 95})`.
- **When:** before a world is generated (regions already generated keep their "+N").
- **Side:** either; the process has one set of levels, owned by one mod.
- **Primitive:** `worldgen_levels`. **Errors:** `KY_E_INVALID_ARG`, `KY_E_CONFLICT` when another mod set them, `KY_E_UNAVAILABLE`.
  **Since:** 1.6.

### `item_use_rule`

Whether the player may use a consumable, in place of the game's comparison of its level with the player's.

- **C:** `KyubuResult item_use_rule(KyubuModHandle self, KyubuItemRuleFn rule, void* user)`. The rule gets the creature and the item and
  returns `KY_RULE_DEFAULT`, `KY_RULE_NO` or `KY_RULE_YES`. NULL removes it. **Lua:** `kyubu.game.item_use_rule(function(q) ... end)`.
- It is asked where the game lists the usable consumables (quick item, ring menu), before each of those uses one, and when one is
  clicked in the bags (where only `KY_RULE_NO` changes anything). It runs inside the game's own code: make no API calls from it.
- **Side:** client only. **Primitive:** `item_rules`. **Errors:** `KY_E_CONFLICT` when another mod holds it, `KY_E_UNAVAILABLE`.
  **Since:** 1.6.

### `item_equip_rule`

Whether a creature may equip an item, in place of the game's level and class test.

- **C:** `KyubuResult item_equip_rule(KyubuModHandle self, KyubuItemRuleFn rule, void* user)`. As `item_use_rule`, and the rule may also
  return `KY_RULE_YES_IF_CLASS`: yes if the creature's class may use the item. **Lua:** `"class"`.
- It changes the test only; the item box still shows the game's own colours.
- **Side:** client only. **Primitive:** `item_rules`. **Errors:** as `item_use_rule`. **Since:** 1.6.

### `creature_recipe_count`

How many formulas a character knows.

- **C:** `KyubuResult creature_recipe_count(KyubuModHandle self, KyubuCreature creature, uint32_t* out)`. **Lua:**
  `kyubu.game.creature_recipe_count(c)`.
- **Side:** client only. **Primitive:** `recipes`. **Errors:** `KY_E_NOT_FOUND` for a creature without character data or one that is
  gone, `KY_E_UNAVAILABLE`. **Since:** 1.6.

### `creature_recipe_get`

One known formula: the item its crafting makes.

- **C:** `KyubuResult creature_recipe_get(KyubuModHandle self, KyubuCreature creature, uint32_t index, KyubuItem* out)`; set
  `out->size`. `index` is 0 to count-1. **Lua:** `kyubu.game.creature_recipe_get(c, index)` returns the item table.
- **Side:** client only. **Errors:** `KY_E_NOT_FOUND` for an index past the end, and as `creature_recipe_count`. **Since:** 1.6.

### `creature_recipe_set`

Writes a known formula: type, sub_type, rarity, material, modifier and level. Crafting then makes that item.

- **C:** `KyubuResult creature_recipe_set(KyubuModHandle self, KyubuCreature creature, uint32_t index, const KyubuItem* item)`. **Lua:**
  `kyubu.game.creature_recipe_set(c, index, item)`.
- The change is saved with the character.
- **Side:** client only. **Errors:** `KY_E_INVALID_ARG` for a type, rarity or level (1 to 32767) out of range, and as
  `creature_recipe_get`. **Since:** 1.6.

### `net_disconnect`

Ends a joined player's connection. A read of it that is waiting is cancelled, so it ends even when the other end does not
answer. To shut a player out for good, the host has `ban` ([kick and ban](sides-and-networking.md#kick-and-ban)).

- **C:** `KyubuResult net_disconnect(KyubuModHandle self, uintptr_t connection)`; the socket of `net.connect` or `net.player_update`.
  **Lua:** `kyubu.game.net_disconnect(connection)`.
- **Side:** server only (`Server.exe`). Any thread. **Primitive:** `player_update`. **Errors:** `KY_E_NOT_FOUND` for anything that
  is not a client's connection, `KY_E_UNAVAILABLE`.
  **Since:** 1.6.

### `server_guard_active`

Whether this program's server guard is active: `Server.exe` checks what clients send before the game acts on it
(`docs/sides-and-networking.md`).

- **C:** `KyubuResult server_guard_active(KyubuModHandle self, uint32_t* out)`; `*out` is 1 or 0. **C++:** `bool
  server_guard_active()`. **Lua:** `kyubu.game.server_guard_active()` returns a boolean.
- 0 when the guard is turned off (`[server] guard = false`), when a part of it could not be installed (the server's console
  and log say which), and on `Cube.exe`. What the guard refuses and what it does not do:
  [the server guard](sides-and-networking.md#the-server-guard).
- **Side:** both. Any thread. **Errors:** `KY_E_INVALID_ARG` for a NULL `out`. **Since:** 1.8.

### `join_password_set`

The password of the server the game connects to next, for a server with `[server] password`
(`docs/sides-and-networking.md`). Call it before the game connects.

- **C:** `KyubuResult join_password_set(KyubuModHandle self, const char* password)`, UTF-8, `NULL` or `""` for none. **C++:**
  `join_password_set(password)`. **Lua:** `kyubu.game.join_password_set(password)` returns `true`, or `nil` and why.
- It is held until a connection made with it ends, or it is set again: set it before each join. It is mixed into the version
  the client sends, so a server without a password, or with another one, refuses the join, as it refuses a client with other
  gate mods. The client cannot tell which it was. It is 32 bits over an unencrypted connection, so it keeps strangers out
  and no more ([server password](sides-and-networking.md#server-password)): do not fill it from a password used elsewhere.
- **Side:** client. **Errors:** `KY_E_SIDE` on `Server.exe`; `KY_E_UNAVAILABLE` when the version the game sends could not be
  patched, and nothing is held. **Since:** 1.8.

### `join_gate_value`

This program's join gate value: the 32-bit value of the gate mods that loaded, which is what a client and a server
compare instead of the game's version number (`docs/sides-and-networking.md`). A server browser shows which servers the
player can join by comparing it with the value a server announces.

- **C:** `join_gate_value(self, &value)`, `join_gate_mod_count(self)`, `join_gate_mod_get(self, index, &mod)`
  (`KyubuGateMod { size, id, version }`, `size` set by the caller). **C++:** the same names. **Lua:**
  `kyubu.game.join_gate()` returns the value and a list of `{ id, version }`.
- The same ids and versions give the same value on `Cube.exe` and `Server.exe`. 0: no gate mods, or the gate could not be
  put in place. A password does not change it. Mods load at start, so it changes only with a restart.
- **Side:** both. Any trust. **Errors:** `KY_E_INVALID_ARG` for a NULL or short `out`; `KY_E_NOT_FOUND` past the last gate
  mod. **Since:** 1.9.

### `server_password_get`

The password this `Server.exe` asks of a client (`[server] password`), "" for none.

- **C:** `server_password_get(self, buf, cap)`. **C++:** the same.
- **Side:** server only (`Server.exe`). Full trust and `manage_mods = true`. **Errors:** `KY_E_DENIED`; `KY_E_SIDE` on
  `Cube.exe`; `KY_E_UNSAFE` when the file names a password that cannot be read (the server then lets nobody in);
  `KY_E_BUFFER`. **Since:** 1.9.

### `server_info_set`

What the server answers a game that asks on its own port what it is. ServerX hands over its name, description, player
count and mods, and its Find menu asks every saved server (the `serverx` repository).

- **C:** `server_info_set(self, info)`. **C++:** the same.
- `info`: any text (ServerX's is JSON), at most 4096 bytes, copied; NULL or "" answers nothing. The last call wins, whichever
  mod made it.
- How a game asks, on TCP port 12345: it sends two little-endian `uint32`, `0x4E49594B` (the bytes `KYIN`) and the format,
  `1`. The loader answers `0x4E49594B`, the text's length `n` and the `n` bytes, then closes the connection. The game never
  sees the connection, and nor do the bans' and the guard's counts. A join is told apart by its first number, the game's
  hello; the loader peeks at it and reads nothing the game needs. An address other than this PC's gets one answer a second
  at most. A connection closed before it sent a byte is closed at once.
- A `Server.exe` without Kyubu, or with an older loader, closes the connection at the first number: it is not a join.
  The guard of a loader from 1.8 on counts that as a strike against the asking address (5 in 10 minutes shut it out for a
  while), so ask a server when the player looks at it, not on a timer.
- **Side:** server only (`Server.exe`), any thread. Full trust and `manage_mods = true`. **Errors:** `KY_E_DENIED`;
  `KY_E_SIDE` on `Cube.exe`; `KY_E_TOO_LARGE`. **Since:** 1.10.

The world options of any package and the calls that write server folders are with the other calls of a mod that manages
mods: [mods.md](mods.md#server-folders).

## Adding a function

Functions come from mods. A mod that needs something the API does not have yet (the driving mod) goes through these
steps, and its own run in the game becomes the function's in-game check. The example is "give a creature an item",
as `creature_give_item` in a primitive `items`.

0. **The need.** Name what the mod needs from the game, at game level ("add an item to a creature's inventory"), not
   the mod's own logic, which stays in the mod. Where the mapping has only `candidate` entries or none, try the idea
   first with raw access to find out what is really needed.
1. **Mapping.** Every entry the function needs is `verified` for the builds that need it, and every function it calls
   or detours has a `prototype` (the mapping workspace: [mapping/setup.md](mapping/setup.md)).
2. **`primitives.md`.** List the entries in a table row each under the primitive's section of
   [`mapping/atlas/primitives.md`](../mapping/atlas/primitives.md), or add a section for a new primitive.
3. **`entries.inc`.** A `GAME_PRIMITIVE(items, "Items")` line for a new primitive, a
   `GAME_ENTRY(items, "<entry>", <kind>, <builds>)` line per entry (kinds `field`, `type`, `global`, `call`, `detour`,
   `site`; builds `CLIENT`, `SERVER`, `BOTH`), and `GAME_API(creature_give_item, items)`. A primitive whose
   `call`s are mapped for one build only gets `GAME_BUILDS(items, CLIENT)`: on the other build it is unavailable
   ("not mapped for Server.exe yet"), and the entries test fails when a `call`, `detour`, `global` or `site` entry of
   it names another build.
4. **Loader.** The function in `loader/src/game/<primitive>.cpp`, set in `fill_table`. It starts with `GameCall`
   (`loader/src/game/call.h`), which checks the mod, the primitive, the side's World and the game thread, and holds
   the World's lock until it goes out of scope. Then:
   - `g.creature(h)` turns a handle into the creature (`KY_E_GONE`, `KY_E_SIDE`, `KY_E_INVALID_ARG`);
   - `g.owns(cr)` for a change, or anything done for the creature (`KY_E_SIDE` for the other side);
   - `g.handle(cr)` makes the handle of a creature the function hands to the mod;
   - `after_step` (`loader/src/game/world.h`) for any change to the creature map; `before_step` for work that needs
     the step's own state;
   - layouts from `cubeworld/types.h` (`cr->data.hp`), whose compile-time checks pin every offset.

   ```cpp
   KyubuResult KYUBU_CALL k_creature_give_item(KyubuModHandle self, KyubuCreature c, const KyubuItem* item) {
       GameCall g(self, Prim::items, "creature_give_item");
       if (!g) return g.result();
       cube_Creature* cr = g.creature(c);
       if (!cr || !g.owns(cr)) return g.result();
       // ... the function's own logic (KyubuItem is part of the example, not of the API)
       return KY_OK;
   }
   ```

5. **ABI.** Append the member to the game section of `KyubuApi` in `sdk/include/kyubu_api.h`, after the last game
   function and before `/* ---- mod options ---- */`, with a comment giving its version, units and errors. Add its row
   to `kSideRules` in `loader/src/api/api.cpp`: `KY_SIDE_BOTH` unless the function belongs to one side (the owner
   check already decides who may change a creature; `GameCall` reads the row and refuses the other side of a
   one-side function with `KY_E_SIDE`). Name it `<object>_<verb>`, take creatures as `KyubuCreature`, return
   `KyubuResult`, write results through out-parameters, and keep the game's own units. Bump
   `KYUBU_API_VERSION_MINOR` for the first function of a new release (1.1 is not released yet: its functions need no
   bump). Add a wrapper to `kyubu::Mod` in `sdk/include/kyubu.hpp` that checks `api_->size`.
6. **Lua.** A C function in `loader/src/lua/luart.cpp` (registered in the `K` table) and a key in the `api.game`
   table of `loader/src/lua/prelude.lua`. Its Lua name is the member's name without a leading `game_`
   (`creature_give_item` stays `kyubu.game.creature_give_item`; `game_available` is `kyubu.game.available`). Add its
   stub to `sdk/lua/kyubu.lua` as `function game.<name>(...)` with `---@param` and `---@return` lines, and copy the
   file to `sdk/templates/lua-mod/types/kyubu.lua`.
   A member for native mods only (a C callback, native drawing) goes in `NATIVE_ONLY` of
   `tests/tools/test_lua_stubs.py` instead.
7. **Docs.** An entry in this page's [Functions](#functions): a `### ` heading with the member's name in backticks,
   and at least a `**Side:**` line and an `**Errors:**` line; give the units of every value. Add the function to its
   primitive's row in [Primitives and availability](#primitives-and-availability).
8. **Checks.** These pass, and each fails when its step is skipped:

   | Check | Command | Fails when |
   |---|---|---|
   | Entries test | `pytest tests/tools/test_game_api_entries.py` | an entry is not listed in `primitives.md` (step 2), not `verified`, or has no `prototype` (step 1); a game member has no `GAME_API` line (step 3) |
   | Side-rules test | `kyubu_tests` (`tests/unit/test_api.cpp`) and `pytest tests/tools/test_game_api_checklist.py` | a member has no `kSideRules` row (step 5) |
   | LuaLS test | `pytest tests/tools/test_lua_stubs.py` (runs LuaLS when `lua-language-server` is on `PATH` or `KYUBU_LUALS` names it) | a game member has no key in `api.game` or no stub, or the template's copy differs (step 6) |
   | Docs check | `python tools/check_docs.py` | a game member has no entry here, or a primitive no row (step 7) |

   `tests/tools/test_game_api_checklist.py` walks these steps for a test-only function and skips each in turn. Then
   the driving mod, switched from raw access to the new function, runs in the game: a gamepilot replay under Wine or
   a documented manual check.
