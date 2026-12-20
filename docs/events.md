# Game events

Mods react to the game through events. A handler subscribes to an event name and is called with a `KyubuEvent` (native) or an event table (Lua) every time the event fires.

```cpp
// native (kyubu.hpp)
mod.on("frame.begin", [](KyubuEvent& ev) { auto* f = kyubu::Mod::data<KyubuFrameData>(ev); /* f->frame, f->dt */ });
```
```lua
-- Lua
kyubu.on("input.key", function(ev) if ev.vk == 0x70 and ev.down then ev:cancel() end end)
```

## Rules

- **Order.** Handlers with a higher priority run first (`subscribe(..., priority, ...)`, default 0). Equal priorities run in mod load order, then in subscription order.
- **Cancelling.** Events marked *cancellable* can be cancelled (`api->event_cancel(ev)` / `ev:cancel()`). Cancelling stops the event: handlers after the one that cancelled are not called, and the game does not see it (for example a cancelled key press never reaches the game). Cancelling a non-cancellable event has no effect.
- **Sides.** Every event is delivered on a logical side, `client` or `server` (see [sides-and-networking.md](sides-and-networking.md)). A subscription is for one side: by default the side of the code that subscribes; native mods can pass `KY_SIDE_BOTH`. Single-player `Cube.exe` runs both sides, a multiplayer client only the client side, `Server.exe` only the server side. "Both" in the table below means the event is sent once to each side that is active in the process.
- **Threads.** Handlers run on the game's main thread unless the table says otherwise. Network events can run on the game's socket thread; `ev.network_thread` tells you. From another thread only logging, `channel_send` and `run_on_main_thread` are safe.
- **Faults.** A handler that crashes is caught; its mod is marked *faulted* and disabled, and the remaining handlers still run. A Lua handler that raises errors more than 20 times per second is disabled.
- **Unavailable events.** Some events depend on game functions that are not verified on every build. Subscribing to such an event fails with `KY_E_UNAVAILABLE` and a log line explaining why, instead of silently never firing.
- **Payload lifetime.** `ev.data` and its strings are valid only during the call. Copy what you need.

## Catalogue

### Lifecycle

| Event | Side | Payload | When |
|---|---|---|---|
| `lifecycle.preinit` | both | - | After native mods were initialised and scripts loaded. Create registries now. |
| `lifecycle.register` | both | - | Registration phase: add registry entries, remaps, models, text. |
| `lifecycle.post_register` | both | - | Registries are frozen; numeric ids can be looked up. |
| `lifecycle.game_ready` | both | - | `Cube.exe`: first frame (start menu). `Server.exe`: the server started listening. The asset overlay summary has been logged. |
| `lifecycle.shutdown` | both | - | The process is exiting normally. Save your data here. |
| `lifecycle.world_created` | client | `KyubuWorldData { world }` | 1.6, `Cube.exe`: the player created a world. It is in the world list and not yet loaded, so `world_option_store` from a handler is in force at its first load. |
| `lifecycle.world_enter` | both | `KyubuWorldData { world }` | A world was loaded. Single-player: the world name, sent to both sides after the per-world id map was applied. Multiplayer client: `remote:<address>`, client side only. |
| `lifecycle.world_exit` | both | `KyubuWorldData { world }` | The world was closed (back to the menu, disconnect, or another world). |
| `registry.remapped` | both | - | Loading a world's id map changed the numbers of some registry entries. Refresh cached numbers. |

### Frame and render (client)

| Event | Payload | Notes |
|---|---|---|
| `frame.begin` | `KyubuFrameData { frame, dt }` | Start of every main-loop iteration, before the game updates. `dt` is milliseconds since the previous frame. Queued `run_on_main_thread` tasks and channel messages are delivered just before it. |
| `frame.end` | `KyubuFrameData { frame }` | After the game's frame: update, render and `Present`. |
| `render.overlay` | `KyubuRenderData { device, width, height }` | Inside the overlay's Dear ImGui frame, just before `Present`. The only place where `ui_*` calls draw. `device` is the `IDirect3DDevice9*`. |
| `render.device_lost` | `KyubuRenderData` | Before the D3D9 device is reset (window resized, alt-tab from fullscreen). Release your `D3DPOOL_DEFAULT` resources. |
| `render.device_reset` | `KyubuRenderData` | After the reset succeeded. Re-create them. |

Two more, both 1.6 and `Cube.exe` only:

| Event | Payload | Notes |
|---|---|---|
| `render.lighting` | `KyubuLightingData { time_ms, pos, sky[3][4], fog[4], daylight, haze, sun_and_stars }` | Once a frame, with the colours the game is about to draw with, all writable (red, green, blue, alpha): `sky[0]` the low sky, `sky[1]` overhead, `sky[2]` the fog and horizon band. `fog`, despite its name, is the land's ambient light. A written `time_ms` (0 to 86399999) draws the rest of the frame, sun and stars included, as at that time; the World's time is put back after the draw. `daylight` (since 1.7), 0 to 1, is how bright the frame's land, creatures, plants and clouds are drawn; a written one holds for this frame, and one below 0, above 1 or not finite is ignored. `time_ms` does not change it. It is there only when `size` covers it: check that before reading it (it needs the `daylight` primitive). `haze` (since 1.7), 0 to 1, is how far distance takes land, creatures and plants toward the fog colour, at most: the game's is 0.75. A written one holds for this frame; the fade into the sky at the edge of what is loaded stays where it was. It reads 0 when this game's cannot be reached (it needs the `haze` primitive, and `daylight`). `sun_and_stars` (since 1.7), 0 to 1, is how much of the sun and the stars shows (the game's is 1): a written one holds for this frame. It reads 0 when it cannot be reached (it needs the `sun_and_stars` primitive, and `daylight`). `pos` is the camera. Lua: `sky`, `fog`, `time_ms`, `daylight`, `haze`, `sun_and_stars` (each nil when there is none). Needs `lighting`. |
| `render.cloud` | `KyubuCloudData { hidden_distance, pos }` | Since 1.7. One of the game's clouds is about to be drawn; raised for each, every frame, so keep the handler cheap. Cancellable: a cancelled one is not drawn. `pos` is the cloud's place. From `hidden_distance` blocks away from the camera (a straight line to `pos`) the fog has given all of it the sky's colour; such a cloud cannot be seen, but still hides what a mod draws behind it. Nothing is writable. Lua: `pos`, `hidden_distance`; `ev:cancel()`. Needs `cloud_events`. |
| `particle.push` | `KyubuParticlePushData { from_game, caller, particle }` | An effect is about to be spawned, by the game, the loader or a mod. Cancellable: a cancelled one is not spawned. Writable: `particle`'s type, pos, accel, color, scale, count and spreading; its other members are unused. `from_game` is 1 for the executable's own call, `caller` the address it returns to. Raised for pushes on the game thread or the main thread. Keep the handler cheap: fights push many. Lua: the members are fields of the event; `ev:cancel()`. Needs `particle_events`. |

### Input (client, cancellable)

Input events come from the game window's message loop. Cancelling one hides it from the game. While the Kyubu overlay wants the mouse or keyboard (a window is hovered, a text field or the console is active) the overlay consumes the input before these events are sent.

| Event | Payload | Lua fields |
|---|---|---|
| `input.key` | `KyubuKeyData { vk, down, repeat }` | `vk` (Windows virtual-key code), `down`, `is_repeat` |
| `input.char` | `KyubuCharData { codepoint }` | `codepoint`, `char` (UTF-8) |
| `input.mouse_button` | `KyubuMouseButtonData { button, down, x, y }` | `button` (0 left, 1 right, 2 middle), `down`, `x`, `y` |
| `input.mouse_move` | `KyubuMouseMoveData { x, y, dx, dy }` | `x`, `y`, `dx`, `dy` |
| `input.mouse_wheel` | `KyubuMouseWheelData { delta }` | `delta` (120 per notch) |

### Interface (client)

| Event | Payload | Lua fields | When |
|---|---|---|---|
| `ui.title_update` | `KyubuTitleUpdateData { visible }` | `visible` | 1.6: once a frame, after the game has set what the title screen shows, so a handler's changes to its nodes stand. `visible`: the title screen is shown. |
| `ui.world_list_built` | `KyubuWorldListData { count, cards[] { node, world } }` | `cards` = `{ {node, world}, ... }` | 1.6: the world list's cards were built (at startup, and again after a world is made or deleted). `world` is the card's world, NULL (nil) for the New world card. The cards and what a mod puts on them are freed at the next build. The first build happens before `lifecycle.game_ready`; the interface calls work inside the handler. |
| `window.focus` | `KyubuWindowFocusData { active }` | `active` | 1.6: the game's window came to the front or lost it. |

Handlers run on the main thread. `ui.title_update` and `ui.world_list_built` are unavailable where their site in the game
is not verified.

### Assets

| Event | Side | Payload | Notes |
|---|---|---|---|
| `asset.db_open` | host | `KyubuDbOpenData { path }` | The game opened an SQLite database: `data1-4.db`, and in single-player the world saves under `Save\`. |
| `asset.request` | host | `KyubuAssetRequestData { db, key }` | The game reads one key, e.g. `data1.db` / `iron-sword1.cub`. Subscribe during PreInit to see every read: the game starts with `data4.db/dict_en.xml`, then loads the model table (about 2,560 `data1.db` keys) and icons. Reads from the save databases (`characters.db`, `worlds.db`) are reported too. |
| `asset.models_loaded` | both (client process) | - | The model table, including mod slots, has been loaded. |

"host" means the client side in `Cube.exe` and the server side in `Server.exe`.

### Network (raw)

These events show the game's own TCP traffic (port 12345). They are for inspection and debugging; mod-to-mod messages use channels instead.

| Event | Side | Payload | Notes |
|---|---|---|---|
| `net.connect` | client (Cube.exe) / server (Server.exe) | `KyubuNetConnData { socket, address, port }` | The client connected to a server / the server accepted a client. |
| `net.disconnect` | same | `KyubuNetConnData` | The connection closed. |
| `server.quit` | server | none | 1.9, `Server.exe`: `q`, `stop`, `quit` or `exit` was typed, on the console's thread (`network_thread`). The server runs on until the last player leaves, so a mod that must act when it is told to end does it here. Not raised when the window is closed, or when typed commands are off. |
| `net.recv_raw` | host | `KyubuNetData { socket, data, len }` | Bytes received, before the game parses them. Often on the socket thread. |
| `net.send_raw` | host | `KyubuNetData { socket, data, len, mutable_data, mutable_len }` | Bytes about to be sent. Handlers may rewrite the buffer in place (not grow it) or drop the send (`*mutable_len = 0`; Lua: `ev:set_data(bytes)`). |

### Simulation

| Event | Side | Payload | Notes |
|---|---|---|---|
| `sim.tick` | server | `KyubuFrameData { frame, dt }` | One game-state update, after the game's update ran. Single-player `Cube.exe`: every `GameController::update` while a world is loaded (not in the start menu). Multiplayer client: never (the server simulates). `Server.exe`: once per server tick, after each `cube::World::update` (main's loop runs it exactly once per pass; about 50 ticks a second, `dt` 20-21 ms), from the first World step on. Unavailable on a build where the game API's `world` is unavailable. |
| `sim.world_step` | both | `KyubuWorldStepData { world, dt, step_out, effects }` | One World step, inside `cube::World::update`, after the hits and buffs the clients sent and before the zone items and the creatures (`cube::World::worldStepSite`). Every side whose World it is: single-player `Cube.exe` both, a joined client its client side, `Server.exe` its server side. `Cube.exe` steps the World in 20 ms pieces, so a frame can hold several. `creature_hit` is allowed from here to the end of the step. Unavailable where the game API's `world_step` is. |
| `creature.pet_built` | server | `KyubuPetBuiltData { owner, creature, owner_id, creature_id, item }` | The game built or rebuilt a companion from a pet item (new pet, changed item or Pet Taming), at the tail of `cube::World::initCompanion` (`initCompanionEndSite`) and after its writes, so a mod's writes stand until the next rebuild. Once per build; the taming feed does not raise it; a level above the owner's is capped by the game, which changes the item and rebuilds once more. `owner` is 0 when the owner is not in the World. Lua: `ev.owner`, `ev.creature`, `ev.owner_id`, `ev.creature_id`, `ev.item` (`{type, sub_type, rarity, material, modifier, level}`). Unavailable where the game API's `pet_combat` is (`Server.exe` until 8.1). |
| `worldgen.zone` | one (see notes) | `KyubuWorldgenZoneData { world, zone, zone_x, zone_y, seed }` | A zone was generated: once per zone, each time the game generates it (again after it was unloaded), after its terrain, dungeons, houses, plants and creatures and before its saved state and sunlight (`cube::World::zoneGeneratedSite`). **On the zone thread, not the game thread**: inside it every game call but the worldgen ones returns `KY_E_PHASE`; keep the handler short (the zone waits for it). Raised on one side only, so a handler runs once a zone: the server side where it is active (`Server.exe`, single-player `Cube.exe`), else the client side (a joined `Cube.exe`, which generates its zones itself). `zone` is good for the call only. Lua: `ev.zone_x`, `ev.zone_y`, `ev.seed`, `ev.zone`, `ev.world`. Unavailable where the game API's `worldgen` is. |
| `structure.built` | one (as `worldgen.zone`) | `KyubuStructureBuiltData { id, anchor[3], zone_x, zone_y, pieces, props, blocks, world, zone, level }` | A mod structure's instance was stamped into a zone being generated: once per instance and zone it reaches into, after its blocks and props and before `worldgen.zone`, on the zone thread and side `worldgen.zone` runs on (the worldgen calls work in it). `id` is `<mod id>:<structure id>`; `pieces` the pieces with blocks in this zone, `props` the props of this zone, `blocks` the blocks written, `level` (since 1.7) the level the instance's creature props spawn at: a claimed dungeon's (placement `vanilla_dungeon`), the same in every zone it reaches, else the level of this zone's map cell. Unavailable where the game API's `structures` is. |

### Combat

What happens to a hit, in order. All three are 1.6.

| Event | Payload | Writable | When |
|---|---|---|---|
| `combat.hit_defense` | `KyubuHitDefenseData { flags, target, attacker, target_id, attacker_id, damage, defense }` | `defense` (0 or more) | The game is about to take the target's armor (resistance with `KY_HIT_MAGIC`) off a hit's damage. `damage` is the amount before it (after a mana shield took its part); `defense` is what is taken off, after the attacker's armor piercing. The game clamps the result at 0. Only a hit with an attacker, not dodged or blocked. Needs `hit_defense`. |
| `combat.hit` | `KyubuCombatHitData { flags, attacker, target, attacker_id, target_id, damage, stun_ms }` | `damage`, `stun_ms` (0 to 60000) | The game has computed a hit and is about to put it in the step's list (the damage number) and apply it. `damage` is what the target loses (negative heals): the number shown and the hp follow a write. A target flagged invulnerable stays at 0. Raised by the game that computes the hit, which runs the attacker: on a joined game a player's attack is computed by that player's client, a monster's by the server. Blocked hits, immune targets and a mana shield's own part take no hp and raise none. Needs `hit_events`. |
| `combat.hit_applied` | `KyubuCombatHitData` (`flags` 0) | nothing | A hit is applied (`cube::World::applyHit`, in the game that owns the hp, so a player's attack on a joined game too, on the server) or, on a joined client, received for its own player. Observe only. Blocked and shielded hits pass too: `damage` is the hit's, not necessarily hp lost. Needs `hit_events`; a joined client's received hits need `hit_received`. |

- **Raised once**, on the server side where it is active (`Server.exe`, single-player `Cube.exe`), else on the client side (a joined `Cube.exe`). A mod that must see single-player hits subscribes on its server side or for both sides (native `KY_SIDE_BOTH`, Lua `kyubu.on(name, fn, 0, "both")`).
- **Handles** are of the event's side (`ev.side`) and good for the call; `attacker` is 0 (Lua: absent) when there is none or it is not in the World. The `_id` fields are the game ids.
- **Calls:** reading game calls work in a handler. `creature_hit` is refused with `KY_E_UNSAFE`: make a reaction hit from the next `sim.world_step`.
- **Lua:** the same fields, `magic` instead of `flags`. A handler changes a writable number by assigning it (`ev.defense = 0`, `ev.damage = ev.damage * 2`).

```cpp
// A drenched creature keeps only half its resistance against spells.
mod.on("combat.hit_defense", [](KyubuEvent& ev) {
    auto* h = kyubu::Mod::data<KyubuHitDefenseData>(ev);
    if (h && (h->flags & KY_HIT_MAGIC) && drenched(h->target_id)) h->defense *= 0.5f;
});
```

### Progression, items and players

All are 1.6. A simulation event (`sim.xp_reward`, `item.generate`, `worldgen.creature_level`, `worldgen.area_level`) is raised once,
as the combat events are: on the server side where it is active, else on the client side.

| Event | Side | Payload | Writable | When |
|---|---|---|---|---|
| `character.created` | client | `KyubuCharacterData { flags, slot, creature, level, xp }` | nothing | `Cube.exe`: a new character was built and is about to be saved for the first time. Data a handler puts on the creature is in that save. |
| `character.saving` | client, cancellable | `KyubuCharacterData` | nothing | A character is about to be written to `characters.db`. A cancelled save writes nothing. **The autosave runs on a worker thread:** make no game calls in the handler. |
| `character.select` | client, cancellable | `KyubuCharacterData` | nothing | SELECT was clicked on a saved character of the list. Cancelled, nothing is loaded and the list stays. Not raised for the Create Character slot. |
| `character.loaded` | client | `KyubuCharacterData` | `level` (1 or more), `xp` (0 or more) | A creature was filled from `characters.db`: with `KY_CHARACTER_PLAYER` the player, else a creature of the list. |
| `sim.xp_reward` | one | `KyubuXpRewardData { source, amount, quantity, level, power, appearance_flags, giant, victim, victim_id }` | `amount` | `KY_XP_KILL`: the experience of a kill, where the hit is computed (a joined player gets it from the server). `KY_XP_REWARD_ITEM`: the quantity of a completed mission's reward item, whose units pay out when it is taken. `KY_XP_REWARD_PAID` (client): that item is taken; the game adds 10 a unit. |
| `item.generate` | one | `KyubuItemGenerateData { source, level, rarity, category }` | `level` (1 to 32767), `rarity` (0 to 4) | The game is about to make a random item; `source` says what for (`KY_ITEM_FROM_*`). Raised on the thread that generates, zone threads too. |
| `worldgen.creature_level` | one | `KyubuCreatureLevelData { entity_type, min_level, max_level }` | `min_level`, `max_level` (1 or more, in order) | A generator asked for a creature kind's level range. Often, and on zone threads: answer from the values alone. |
| `worldgen.area_level` | one | `KyubuAreaLevelData { index, dungeon, level }` | `level` (1 or more) | The level of one mission or dungeon of a region being generated. The "+N" roll compares it with the four levels of `area_plus_levels_set`. |
| `item.use` | client, cancellable | `KyubuItemUseEventData { player, player_level, item }` | nothing | The player is about to use an item (bags, quick item, ring menu). Cancelled, nothing happens and the item stays. |
| `net.player_update` | server | `KyubuPlayerUpdateData { connection, level, data }` | `level` | `Server.exe`, on the connection's thread (`network_thread`): a client sent its character's data. `level` is what the server keeps; `net_disconnect` ends the connection. |

- **Addresses:** `creature` and `player` are the address of the game's `cube::Creature`, good for the call: the character list has no
  World and so no handles.
- **Lua:** the same fields; `flags` become `player` and `new`, `source` is a word (`"kill"`, `"reward_item"`, `"reward_paid"`; `"kill"`,
  `"spawn"`, `"reward"`, `"area"`, `"other"`), addresses are `creature_address`, `player_address` and `data_address`.
- **Needs:** `character_events`, `xp_rewards` (and `xp_payout`), `item_generate_events`, `worldgen_levels`, `item_rules`,
  `player_update`.

```cpp
// Kills pay half again as much.
mod.on("sim.xp_reward", [](KyubuEvent& ev) {
    auto* x = kyubu::Mod::data<KyubuXpRewardData>(ev);
    if (x && x->source == KY_XP_KILL) x->amount += x->amount / 2;
});
```

### Options

| Event | Side | Payload | Notes |
|---|---|---|---|
| `config.changed` | both | `KyubuConfigChangedData { mod, key }` | An option of mod `mod` changed after its init: set through the API or the console, or read again by `config reload`. Main thread, next frame; sent to every side the mod runs on. Not sent when the value stays the same. [config.md](config.md) |

### Custom events

Mods can define their own events named `<mod id>:<name>` and send them with `api->emit(...)` / `kyubu.emit(name, value, cancellable)`. Only the owning mod can emit them; any mod can subscribe. Native payloads are passed through as a pointer and size; in Lua the emitted value is `ev.value`, and `emit` returns whether a handler cancelled the event.

## Checking this list

`tools/check_docs.py` extracts every event name the loader emits or marks unavailable and fails if one is missing from this page.
