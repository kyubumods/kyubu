---@meta kyubu
-- LuaLS type stubs for the Kyubu mod loader Lua API (API version 1.1).
-- Add this folder to "workspace.library" in your .luarc.json (see sdk/lua/.luarc.json).
-- Nothing here runs in the game: the real `kyubu` table is created by the loader for each mod.

---@alias KyubuSideName "client"|"server"
---@alias KyubuPhaseName "boot"|"preinit"|"register"|"post_register"|"game_ready"|"shutdown"
---@alias KyubuTrust "full"|"restricted"
---@alias KyubuPackable nil|boolean|number|string|table

---Event object passed to every handler. Fields beyond the common ones depend on the event
---(see docs/events.md); custom events carry the emitted Lua value in `value`.
---@class KyubuEvent
---@field name string event name, e.g. "frame.begin"
---@field side KyubuSideName side the handler runs on
---@field cancellable boolean
---@field network_thread boolean true when delivered on the game's socket thread
---@field raw lightuserdata pointer to the native payload struct (use with kyubu.ffi)
---@field value any value passed to kyubu.emit (custom events)
---@field frame? number frame.begin / frame.end / sim.tick: frame or tick counter
---@field dt? number frame.begin / sim.tick / sim.world_step: milliseconds since the previous one (the step's length)
---@field world? number sim.world_step: the cube::World's address
---@field step_out? number sim.world_step: the address of the step's output
---@field effects? number sim.world_step: the address of the step's set of changed zones
---@field attacker? KyubuCreature combat.*: the attacker, absent when there is none
---@field target? KyubuCreature combat.*: the target
---@field attacker_id? number combat.*: the attacker's game id, 0 for none
---@field target_id? number combat.*: the target's game id
---@field magic? boolean combat.hit_defense / combat.hit: a spell, resisted instead of armored
---@field damage? number combat.*: combat.hit_defense, before the defense; else what the target loses (writable in combat.hit)
---@field defense? number combat.hit_defense: the armor or resistance about to be taken off (writable)
---@field stun_ms? number combat.hit / combat.hit_applied: the hit's stun (writable in combat.hit)
---@field device? lightuserdata render.*: IDirect3DDevice9*
---@field width? number render.*: back buffer width
---@field height? number render.*: back buffer height
---@field vk? number input.key: Windows virtual-key code
---@field down? boolean input.key / input.mouse_button: pressed (true) or released
---@field is_repeat? boolean input.key: auto-repeat
---@field codepoint? number input.char: UTF-16 code unit
---@field char? string input.char: the character as UTF-8
---@field button? number input.mouse_button: 0 left, 1 right, 2 middle
---@field x? number input.mouse_*: client-area x
---@field y? number input.mouse_*: client-area y
---@field dx? number input.mouse_move
---@field dy? number input.mouse_move
---@field delta? number input.mouse_wheel: wheel delta (120 per notch)
---@field db? string asset.request: database file name, e.g. "data1.db"
---@field key? string asset.request: asset key, e.g. "iron-sword1.cub"; config.changed: the option that changed
---@field mod? string config.changed: id of the mod whose option changed
---@field path? string asset.db_open: path of the database being opened
---@field socket? number net.*: socket handle
---@field data? string net.recv_raw / net.send_raw: the bytes
---@field address? string net.connect / net.disconnect: peer address
---@field port? number net.connect / net.disconnect: peer port
---@field world? string lifecycle.world_enter / world_exit: world name
---@field zone? number worldgen.zone / structure.built: the cube::Zone's address
---@field zone_x? number worldgen.zone / structure.built: the zone's x (256 block columns each)
---@field zone_y? number worldgen.zone / structure.built: the zone's y
---@field seed? number worldgen.zone: the world seed
---@field id? string structure.built: the structure, "<mod id>:<id>"
---@field anchor? integer[] structure.built: the instance's anchor block {x, y, z}
---@field level? number structure.built: the level its creature props spawn at (a claimed dungeon's)
---@field pieces? number structure.built: the pieces with blocks in this zone
---@field props? number structure.built: the props of this zone
---@field blocks? number structure.built: the blocks written
---@field owner? KyubuCreature creature.pet_built: the pet's owner (absent when it is not in the World)
---@field creature? KyubuCreature creature.pet_built: the companion
---@field owner_id? number creature.pet_built: the owner's game id
---@field creature_id? number creature.pet_built: the companion's game id
---@field item? KyubuItemSpec creature.pet_built: the owner's pet item as built
local KyubuEvent = {}

---Cancels the event (only has an effect when `cancellable` is true).
function KyubuEvent:cancel() end

---net.send_raw only: replaces the outgoing bytes (may shrink, not grow; "" drops the send).
---@param bytes string
function KyubuEvent:set_data(bytes) end

---CPU registers at a mid-function hook site (an FFI `KyubuCpuContext*`). Writes are applied on return.
---@class KyubuCpuContext
---@field eax integer
---@field ebx integer
---@field ecx integer
---@field edx integer
---@field esi integer
---@field edi integer
---@field ebp integer
---@field eflags integer
---@field esp integer read-only: ESP at the hook site
---@field eip integer read-only: address of the hook site
---@field xmm { f32: number[], u32: integer[] }[] XMM0-7 at the site, `xmm[0]` to `xmm[7]` (1.1): `ctx.xmm[2].f32[0]` is the low float of XMM2. Writes are applied on return

---@class KyubuHostInfo
---@field host "client"|"server" Cube.exe or Server.exe
---@field mode "local"|"remote_client"|"dedicated"
---@field build string e.g. "cube-0x51D2CE9C"
---@field image_base number
---@field dev_mode boolean
---@field safe_mode boolean

---@class KyubuModInfo
---@field id string
---@field version string
---@field state "loaded"|"disabled"|"failed"|"faulted"|"skipped"
---@field reason string why the mod is not loaded (empty when loaded)

---@class KyubuRegistryApi
local registry = {}
---Creates registry `name` (in the mod's namespace). PreInit only.
---@param name string e.g. "mymod:spells"
---@param schema_version? integer default 1
---@param persistent? boolean keep numbers stable per save (default true)
---@return true|nil ok
---@return string? err
function registry.create(name, schema_version, persistent) end
---Adds entry `id` (in the mod's namespace) with an optional payload. Register phase only.
---@param reg string
---@param id string
---@param payload? string
---@return true|nil ok
---@return string? err
function registry.add(reg, id, payload) end
---Replaces the payload of an existing entry (e.g. a vanilla model). Register phase only; the last mod in load order wins.
---@param reg string
---@param id string
---@param payload? string
---@return true|nil ok
---@return string? err
function registry.remap(reg, id, payload) end
---Numeric id of an entry (after the registries are frozen, i.e. from PostRegister on).
---@param reg string
---@param id string
---@return integer|nil number
---@return string? err
function registry.lookup(reg, id) end
---String id of a numeric entry.
---@param reg string
---@param number integer
---@return string|nil id
---@return string? err
function registry.name(reg, number) end
---Payload of an entry (the remapped payload if a remap applies).
---@param reg string
---@param id string
---@return string|nil payload
---@return string? err
function registry.payload(reg, id) end
---@param reg string
---@return integer|nil count
---@return string? err
function registry.count(reg) end
---Entry at `index` (0-based, in numeric order).
---@param reg string
---@param index integer
---@return string|nil id
---@return integer|string number_or_err
function registry.entry(reg, index) end
---SHA-256 (hex) of the frozen registry contents; equal hashes mean identical numbering.
---@param reg string
---@return string|nil hash
---@return string? err
function registry.hash(reg) end

---@class KyubuModelApi
local model = {}
---Registers a new model slot that loads `key` from data1.db (mod assets or providers). Register phase.
---@param id string e.g. "mymod:crate"
---@param key string e.g. "mymod-crate.cub"
---@return true|nil ok
---@return string? err
function model.add(id, key) end
---Makes a vanilla model slot load a different key. Register phase.
---@param id string e.g. "cubeworld:iron-sword1"
---@param key string
---@return true|nil ok
---@return string? err
function model.remap(id, key) end
---Model slot number of a registered or vanilla model (from PostRegister on).
---@param id string
---@return integer|nil slot
---@return string? err
function model.slot(id) end

---@class KyubuTextApi
local text = {}
---Registers a text entry; it is merged into dict_en.xml / dict_de.xml as <speech key="id">. Register phase.
---@param id string
---@param en string English text
---@param de? string German text (defaults to the English text)
---@return true|nil ok
---@return string? err
function text.add(id, en, de) end
---Looks up a text entry in `lang` ("en"/"de"), or in the game's current language when omitted.
---@param id string
---@param lang? "en"|"de"
---@return string|nil
function text.get(id, lang) end

---@class KyubuAssetsApi
local assets = {}
---Serves keys matching `glob` (`*` and `?`) from a function. Return the asset bytes, or nil to decline.
---@param db string "data1.db" (models), "data2.db" (sounds), "data3.db" (icons) or "data4.db" (text)
---@param glob string e.g. "proc-*.cub"
---@param fn fun(db: string, key: string): string|nil
---@return integer|nil id
---@return string? err
function assets.provider(db, glob, fn) end
---Reads an asset through all layers (mods, providers, vanilla).
---@param db string
---@param key string
---@return string|nil data
---@return string? layer e.g. "vanilla", "mod:gold_sword", "provider:mymod", "merged"
function assets.read(db, key) end
---Which layer serves (or would serve) a key.
---@param db string
---@param key string
---@return string layer
function assets.served_by(db, key) end

---@class KyubuChannelApi
---@field SERVER integer target for client -> server sends (0)
---@field LOCAL_CLIENT integer the in-process client in single-player (1)
---@field ALL_CLIENTS integer every connected client (0xFFFFFFFF)
local channel = {}
---Registers a handler for channel `name` ("modid:name") on this script's side (or `side`).
---Tables sent with kyubu.channel.send arrive unpacked.
---@param name string
---@param fn fun(connection: integer, data: any)
---@param side? "client"|"server"|"both"
---@return true|nil ok
---@return string? err
function channel.register(name, fn, side) end
---Sends a string or a packable table (max 64 KiB). Delivered on the receiver's next update, never synchronously.
---@param name string
---@param connection integer kyubu.channel.SERVER from the client; a connection id or ALL_CLIENTS from the server
---@param data string|table
---@return true|nil ok
---@return string? err "not allowed from this side" (wrong direction), "remote does not support channels" (joined client)
function channel.send(name, connection, data) end

---Immediate-mode UI (Dear ImGui). Only valid inside `render.overlay` handlers on the client.
---@class KyubuUiApi
local ui = {}
---@param title string
---@param open? boolean pass a boolean to get a close button
---@return boolean visible
---@return boolean open
function ui.begin(title, open) end
---Closes the window opened by ui.begin (call it even when begin returned false). Same as ui.finish().
ui["end"] = function() end
function ui.finish() end
---@param s string
function ui.text(s) end
---@param label string
---@return boolean clicked
function ui.button(label) end
---@param label string
---@param value boolean
---@return boolean changed
---@return boolean value
function ui.checkbox(label, value) end
---@param label string
---@param value number
---@param min number
---@param max number
---@return boolean changed
---@return number value
function ui.slider_float(label, value, min, max) end
---@param label string
---@param value string
---@param capacity? integer default 256
---@return boolean changed
---@return string value
function ui.input_text(label, value, capacity) end
function ui.same_line() end
function ui.separator() end
---True while the overlay wants the mouse or keyboard (e.g. a window is hovered or a text field is active).
---@return boolean
function ui.want_input() end

---The game API (docs/game-api.md). Full trust only for now: `kyubu.game` is nil at trust level "restricted".
---@class KyubuGameApi
local game = {}
---Whether a game-API primitive ("world", "handles", ...) is available on this build.
---@param primitive string
---@return boolean available
---@return string? why the reason when it is not (also for an unknown primitive)
function game.available(primitive) end
---The values of a verified mapped enum ("cube::EntityType", ...) with their names, in value order.
---@param name string the mapping's name of the enum
---@return {value: integer, name: string}[]? values nil when the enum is candidate or unknown
---@return string? why the reason
function game.enum(name) end
---A creature's state, in the game's units.
---@param creature KyubuCreature
---@return KyubuCreatureInfo? info nil when the call fails (for a gone creature: "the creature is gone")
---@return string? why the reason
function game.creature_get(creature) end
---The client side's own creature (its player). Client side only; nil and "no world is loaded" at the start menu.
---@return KyubuCreature? creature
---@return string? why the reason
function game.creature_player() end
---A creature of this side's world by its game id (`info.id`), as an object of this side: how the server side reaches
---the player (the client side sends `player:get().id`), for `owner` in creature_spawn.
---@param id integer the game's creature id
---@return KyubuCreature? creature nil when there is none
---@return string? why the reason
function game.creature_find(id) end
---Moves a creature this side owns to x, y, z (whole units, 65,536 to a block; x east, y north, z up) and stops it. On
---the client side that is the local player. Nothing checks the ground: the creature falls until the target zone loads.
---@param creature KyubuCreature
---@param x integer
---@param y integer
---@param z integer
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.creature_teleport(creature, x, y, z) end
---Turns a creature this side owns: sets its body yaw, in degrees counter-clockwise from north. The position is
---creature_teleport's.
---@param creature KyubuCreature
---@param yaw number degrees
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.creature_set_yaw(creature, yaw) end
---Sets a creature's flags (all of them at once; a key left out is false, so `{}` clears). A creature this side owns; `rooted` on
---both exes, the other two on Cube.exe only. They end with the
---creature or the world. A mod that applies a status (snare, freeze, launch, pull) must do nothing to an unstoppable creature.
---@param creature KyubuCreature
---@param flags KyubuCreatureFlags
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.creature_set_flags(creature, flags) end
---Reads a creature's movement and combat state. Any creature of this side's World.
---@param creature KyubuCreature
---@return KyubuCreatureState? state
---@return string? why the reason
function game.creature_state_get(creature) end
---Writes the keys `t` has (those of KyubuCreatureState; a vector's part left out keeps its value) to a creature this side owns.
---A rooted creature is still held at its next move step.
---@param creature KyubuCreature
---@param t KyubuCreatureState
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.creature_state_set(creature, t) end
---Server.exe: the projectile packets (packet 9) the joined clients sent since the last call, oldest first. `data` is the
---game's 0x70-byte cube::Projectile. The game still relays each one to the other clients.
---@return {connection: integer, data: string}[]? shots an empty list when none; nil when the call fails
---@return string? why the reason
function game.shots() end
---The same as `game.shots`.
---@return {connection: integer, data: string}[]? shots
---@return string? why
function game.shot_take() end
---Server.exe, inside a World step: copies a cube::Projectile (a 0x70-byte string) into the World's projectile list; the World's
---projectile step flies it, stops it on blocks and makes its hits. It is not sent to the clients.
---@param data string
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.projectile_push(data) end
---Defines a body: model pieces on a rig, posed by the Animator's clips (docs/game-api.md, "Creature bodies"). `rig` is the text of a `.rig.toml`,
---`pieces` maps each rig node that has a model to a model slot of the mod or to a model id ("my_mod:head"), `clips` maps a clip
---name to the text of an `.anim.toml`. With ids for every piece the call needs no loaded model, so it works as the mod loads and on
---Server.exe: a creature kind's body is defined so, by `lifecycle.post_register`.
---@param t {name: string?, rig: string, pieces: table<string, integer|string>, clips: table<string, string>?}
---@return integer? body the body id; nil when it is refused
---@return string? why the reason
function game.body_define(t) end
---The names of a body's pieces and clips.
---@param body integer
---@return {pieces: string[], clips: string[]}? names
---@return string? why the reason
function game.body_name(body) end
---Attaches a body to a creature (scale: blocks a voxel); a nil body detaches. The creature's own parts are no longer drawn.
---@param creature KyubuCreature
---@param body integer?
---@param scale number?
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.creature_body_attach(creature, body, scale) end
---Plays a clip of the creature's body. `loop` loops it (else it holds its last pose); `fade` is the cross-fade in ms from the clip before.
---@param creature KyubuCreature
---@param clip string
---@param opts {start: number?, loop: boolean?, fade: number?}?
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.creature_body_play(creature, clip, opts) end
---Adds an offset to one pose value of the clip (part: root, body, head, hand_r, hand_l, tail; channel: pos or rot); with only the creature it clears them all.
---@param creature KyubuCreature
---@param part string?
---@param channel string?
---@param v number[]?
---@param group integer?
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.creature_body_offset(creature, part, channel, v, group) end
---Sets the weight of an offset group (0 to 7); every group starts at 1.
---@param creature KyubuCreature
---@param group integer
---@param weight number
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.creature_body_weight(creature, group, weight) end
---Sets the speed the body's clips run at (0 to 8; 1 as written). It stays until set again.
---@param creature KyubuCreature
---@param rate number
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.creature_body_rate(creature, rate) end
---Reads the playing clip (clip index from 0, time and fade_left in ms) and the markers passed since the last read.
---@param creature KyubuCreature
---@return {clip: integer, time: number, fade_left: number, loop: boolean, markers: string[]}? state
---@return string? why the reason
function game.creature_body_read(creature) end
---The world point in blocks of a point in the voxels of a piece's model, for the playing pose (clip nil) or a clip alone at t ms.
---@param creature KyubuCreature
---@param piece string
---@param p number[]
---@param clip string?
---@param t number?
---@return number? x
---@return number? y
---@return number? z
function game.creature_body_point(creature, piece, p, clip, t) end
---Puts an item into a creature's bags with the game's own insert. Client side only (the local player's bags);
---Cube.exe only for now (single-player, or joined to any server: the bags are the client's own, and the server never sees them). Coins (`type` 12; `material` 10 copper, 12 silver, 11 gold) go to the coin counter, the rest
---into the first empty slot of a bag. An inventory window that is already open shows the item when it is opened again.
---A field of the wrong type or range raises.
---@param creature KyubuCreature
---@param item KyubuItemSpec
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.creature_give_item(creature, item) end
---Reads a creature's pet item (equipment slot 12) as this side's copy of it holds it; both sides, any creature. An empty slot gives type 0.
---@param creature KyubuCreature
---@return KyubuItemSpec? item {type, sub_type, rarity, material, modifier, level}; nil when the call fails
---@return string? why the reason
function game.creature_pet_item_get(creature) end
---Equips a pet item on the local player (client side), as the game's click on the pet slot does: the item in the pet slot goes whole into the bags,
---then `item` (type 19) is written to the slot and the game rebuilds the companion. A full bag grows, so it never refuses for room.
---@param creature KyubuCreature
---@param item KyubuItemSpec
---@return boolean? ok
---@return string? why the reason
function game.creature_pet_item_equip(creature, item) end
---The id of the creature the game's combat AI targets for `creature` (a pet: what its owner has hit most; else the top of its threat map),
---0 for none. Server side; it answers while the creature is rooted.
---@param creature KyubuCreature
---@return number? id nil when the call fails
---@return string? why the reason
function game.creature_combat_target(creature) end
---Writes a creature's hit box in blocks (each side 0.05 to 64; the `box` of c:state()). Only the side that owns the creature may write it;
---the game may reset it at a rebuild, so write it again on creature.pet_built.
---@param creature KyubuCreature
---@param x number
---@param y number
---@param z number
---@return boolean? ok nil when the call fails
---@return string? why the reason
function game.creature_box_set(creature, x, y, z) end
---Gives an item kind of this mod a name and a model (client side; a consumable with sub_type 10 or more, or a pet item, type 19).
---`def` is {type, sub_type, material?, name?, model?}: no material means every material; `name` is printable ASCII (after "Pet: " for
---a pet item); `model` is a "<mod id>:<name>" id of kyubu.model.add. Absent name or model keep the game's.
---@param def table
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.item_define(def) end
---Sets the use callback of a consumable this mod defined with item_define (client side). Using the item runs `fn` instead of the game's
---eat or drink action, after the game's stun test; `fn({type, sub_type, material, level, count})` returns true to take one item from
---the stack. `key` is {type = 1, sub_type, material?} with the same material as the definition; `fn` nil removes the callback.
---@param key table
---@param fn (fun(use: table): boolean?)?
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.item_on_use(key, fn) end
---Sets this mod's ride rule for pets of an entity type (client side): `fn({race, pet_id, pet})` says whether the local player may ride
---the pet (`pet` is absent when it is not in the World), in place of the game's own is-this-race-ridable test at the "[R] Ride" prompt
---and in each riding step. The game's other conditions stay (the Pet Riding skill, the player's own pet). `fn` nil removes the rule.
---@param entity_type integer 19 to 255
---@param fn (fun(query: table): boolean?)?
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.pet_ride_rule(entity_type, fn) end
---The player's stamina, 0 to 1: the HUD's stamina bar, which climbing, gliding fast, swimming and the dodge spend (client side). Not the
---riding stamina, the drops under the pet.
---@param creature KyubuCreature
---@return number? value 0 to 1; nil when the call fails
---@return string? why the reason
function game.creature_stamina_get(creature) end
---The creatures of this side's World, by ascending game id.
---@param query? { hostile_mask?: integer, pos?: { x: number, y: number, z: number }, radius?: number } bit n of hostile_mask keeps hostile type n; radius in blocks from pos
---@return KyubuCreature[]? creatures nil when the call fails
---@return string? why the reason
function game.creature_list(query) end
---Whom a creature is angry at: its threat map as this side holds it.
---@param creature KyubuCreature
---@return { id: integer, value: number }[]? threats nil when the call fails
---@return string? why the reason
function game.creature_threat_list(creature) end
---The creatures that hold threat for this one: each entry's id is the holder's.
---@param creature KyubuCreature
---@param radius? number blocks from the creature; 0 or nil searches the whole World
---@return { id: integer, value: number }[]? threats nil when the call fails
---@return string? why the reason
function game.creature_threats_on(creature, radius) end
---Sets the threat a creature holds for a game id, adding the entry when there is none (the side that owns the creature).
---@param creature KyubuCreature
---@param id integer
---@param value number
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.creature_threat_set(creature, id, value) end
---Removes a creature's threat entry for a game id (the side that owns the creature).
---@param creature KyubuCreature
---@param id integer
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.creature_threat_erase(creature, id) end
---Sets the factor of a creature's maximum health; hp is not changed (the side that owns the creature).
---@param creature KyubuCreature
---@param multiplier number above 0, at most 1000000
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.creature_hp_multiplier_set(creature, multiplier) end
---The creature's name as this side holds it ("" for none).
---@param creature KyubuCreature
---@return string? name nil when the call fails
---@return string? why the reason
function game.creature_name_get(creature) end
---Writes a creature's name (the side that owns the creature).
---@param creature KyubuCreature
---@param name string at most 15 bytes
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.creature_name_set(creature, name) end
---The item in one equipment slot (0 to 12; 12 is the pet item). An empty slot reads as type 0.
---@param creature KyubuCreature
---@param slot integer
---@return { type: integer, sub_type: integer, rarity: integer, material: integer, modifier: integer, level: integer }? item nil when the call fails
---@return string? why the reason
function game.creature_equipment_get(creature, slot) end
---The numbers the game fights with. riding_speed is 0 on Server.exe.
---@param creature KyubuCreature
---@return { damage: number, armor: number, resistance: number, riding_speed: number }? stats nil when the call fails
---@return string? why the reason
function game.creature_stats_get(creature) end
---Whether the game counts two creatures as enemies.
---@param a KyubuCreature
---@param b KyubuCreature
---@return boolean? enemies nil when the call fails
---@return string? why the reason
function game.creature_is_enemy(a, b) end
---Gives experience and runs the game's level-up (the owning side).
---@param creature KyubuCreature
---@param amount integer at least 1
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.creature_xp_add(creature, amount) end
---Sets this mod's rule over the kind line of the looked-at creature's name tag (client side); nil removes it.
---@param fn (fun(text: string, tag: { id: integer, creature: KyubuCreature? }): string?)?
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.creature_name_tag_rule(fn) end
---Writes the player's stamina, 0 to 1 (client side). The game's step refills it at 0.1 a second unless the creature is gliding or on a
---wall, so a mod that holds a value writes it every step.
---@param creature KyubuCreature
---@param value number
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.creature_stamina_set(creature, value) end
---Drops an item on the ground with the game's own drop: it rests on the solid block below (x, y, z in units, 65,536 to the block),
---is saved with its zone and can be picked up. Server side only, and only inside a World step (`sim.world_step`, or later in the
---same step). Nil and the reason for a zone that is not loaded, or outside a step.
---@param item KyubuItemSpec
---@param x integer
---@param y integer
---@param z integer
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.world_drop_item(item, x, y, z) end
---Reads the ability a creature is in. `number` 0 means none (then `id` is ""); `id` is "" too for a number the registry has no name for.
---Either side.
---@param creature KyubuCreature
---@return KyubuAbilityInfo? info nil when the call fails
---@return string? why the reason
function game.ability_get(creature) end
---The milliseconds of cooldown a creature has left for an ability, 0 for none. `ability` is its number (0 to 255) or its id.
---A cooldown starts at the ability's first World step. Either side.
---@param creature KyubuCreature
---@param ability integer|string
---@return integer? ms nil when the call fails
---@return string? why the reason
function game.ability_cooldown(creature, ability) end
---Sets the milliseconds of cooldown a creature has left for an ability (1 to 255, or its id); 0 gives it back. The game's map is
---written when it has an entry (made at the ability's first World step). On Server.exe it also sets when the server admits a
---remote player's start again. Either side, for a creature the side owns.
---@param creature KyubuCreature
---@param ability integer|string
---@param ms integer 0 to 3600000
---@return boolean? ok
---@return string? why
function game.ability_cooldown_set(creature, ability, ms) end
---Starts a mod ability on a creature this side owns (on the client side, the local player), with the checks of a press of key 4
---except the key. A refusal (on cooldown, not enough mp, busy) fails with the reason. A vanilla ability is an invalid argument.
---@param creature KyubuCreature
---@param ability integer|string
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.ability_start(creature, ability) end
---Ends the creature's mod ability at the next safe point, with the reason "cancelled". Fails when it is in none.
---@param creature KyubuCreature
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.ability_end(creature) end
---The local player's rank in a mod ability: the one kept next to the character save, 1 when none was set. A client-side call.
---@param ability integer|string
---@return integer? rank the rank; nil when the call fails (no such mod ability, the ranks are not mapped for this build, no character yet)
---@return string? why the reason
function game.ability_rank_get(ability) end
---Sets the local player's rank in a mod ability, clamped to 0 up to the ability's maximum rank, and writes it to the ranks file.
---Slot 4 shows it within one frame (rank 0: the slot is empty).
---@param ability integer|string
---@param rank integer
---@return integer? stored the rank stored; nil when the call fails
---@return string? why the reason
function game.ability_rank_set(ability, rank) end
---Publishes a clip from its text as "<this mod's id>:<name>" with no file written (the Animator's call). It replaces a clip of that id
---that a file gives, until the game restarts. Needs full trust and dev mode, client side only.
---@param name string 1 to 64 characters of a-z, 0-9, '_', '-' and '.'
---@param text string the clip, as an `.anim.toml` file's text
---@return boolean? ok true; nil when the name or the text is bad (nothing changes)
---@return string? errors one per line, "<source>:<line>: <path>: <message>"
function game.animation_define_from_text(name, text) end
---The preview clock: draws the local player in the pose of a clip at a time, whatever its real mode, until
---kyubu.game.animation_preview_clear. No ability starts. Needs full trust and dev mode, client side only.
---@param clip string the clip's id ("demo:slam")
---@param t_ms number milliseconds, 0 or more
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.animation_preview(clip, t_ms) end
---Turns the preview clock off: the local player is drawn in the game's pose again.
---@return boolean? ok true; nil when the call fails
---@return string? why the reason
function game.animation_preview_clear() end
---The same call as `kyubu.animation.bind`, which every trust level has.
---@param ability_id string
---@param clip_id string
---@return boolean? ok
---@return string? why
function game.ability_animation_bind(ability_id, clip_id) end
---The same call as `kyubu.animation.bind_for`, which every trust level has.
---@param ability_id string
---@param creature_id integer
---@param clip_id string?
---@return boolean? ok
---@return string? why
function game.ability_animation_bind_for(ability_id, creature_id, clip_id) end
---The UI's scene tree and the render device: client side only, and on the main thread (docs/game-api.md).
---What kyubu.game.ui_node_find, ui_node_get and ui_node_child return.
---@class KyubuUiNode
---@field node integer the node's address (a plasma::Node*): its identity, valid only while the node exists
---@field parent integer the parent's address; 0 for the root
---@field name string the node's name, UTF-8, at most 63 bytes; "" when it has none (names repeat)
---@field children integer how many children it has
---@field depth integer 0 for the root of the tree
---@field colour number[] the node's display colour, {r, g, b, a}; {1, 1, 1, 1} when it has none
---@field visible boolean the node's own visible switch
---@field widget boolean it has a corner, a size, a cursor and can take a click
---@field text boolean its shape is a text
---@field mesh boolean its shape is a mesh

---The `nth` (0 first) node named `name`, walking the scene tree from its root in drawing order.
---@param name string
---@param nth? integer default 0
---@return KyubuUiNode? node nil when the call fails (KY_E_NOT_FOUND: "no node has that name")
---@return string? why the reason
function game.ui_node_find(name, nth) end
---The node at an address that a node table, a child call or a hooked draw call gave; nil or no argument is the root. A
---node the tree no longer holds is nil and "gone": the address is accepted only when the tree holds it.
---@param node? integer
---@return KyubuUiNode? node
---@return string? why the reason
function game.ui_node_get(node) end
---The `index`th (0 first) child of a node, in drawing order (the first 256 of a node are reachable).
---@param node? integer nil is the root
---@param index integer
---@return KyubuUiNode? node
---@return string? why the reason
function game.ui_node_child(node, index) end
---The interface's tree can be read and changed: client side only, on the main thread (docs/game-api.md).
---@class KyubuUiTransform
---@field x? number the node's anchor, in its parent's units
---@field y? number
---@field scale_x? number 1 is as the game made it
---@field scale_y? number
---@field left? number a widget node's top-left corner, in its parent widget's frame
---@field top? number
---@field width? number a widget node's size
---@field height? number

---@class KyubuUiTextStyle
---@field pixel_size? number
---@field outline? number
---@field centre? boolean whether the text is centred on its anchor's x

---@class KyubuUiTextLine
---@field text string one line, UTF-8, up to 255 bytes
---@field x number window pixels
---@field y number
---@field size? number pixels, default 18
---@field outline? number pixels of black outline, default 0 (the game's menus use 3 or 4)
---@field rgba? integer 0xRRGGBBAA, default white
---@field centre_x? boolean x is the line's middle
---@field centre_y? boolean y is the line's middle

---@class KyubuUiDraw
---@field node integer the widget's node
---@field device integer the game's IDirect3DDevice9*, as an address
---@field screen_width integer
---@field screen_height integer
---@field transform number[] the node's units to window pixels: X = x*t[1] + y*t[3] + t[5], Y = x*t[2] + y*t[4] + t[6]

---A node the game keeps, by name ("life_bar", "land_name", "logo", "blackwidget_template", ...; docs/game-api.md).
---@param key string
---@return KyubuUiNode? node
---@return string? why the reason
function game.ui_node_game(key) end
---Copies a node and everything under it under `parent`, drawn after the parent's other children.
---@param node integer
---@param parent? integer nil is the root
---@return integer? copy the copy's address
---@return string? why the reason
function game.ui_node_clone(node, parent) end
---Moves a node under `parent` and draws it last there.
---@param node integer
---@param parent? integer nil is the root
---@return true? ok
---@return string? why
function game.ui_node_set_parent(node, parent) end
---@param node integer
---@param visible boolean
---@return true? ok
---@return string? why
function game.ui_node_set_visible(node, visible) end
---With `child` nil every text at and under the node; else the texts of the nodes of that name.
---@param node integer
---@param child string?
---@param text string
---@return true? ok
---@return string? why
function game.ui_node_set_text(node, child, text) end
---@param node integer
---@return KyubuUiTransform? t only what the node has
---@return string? why
function game.ui_node_transform_get(node) end
---Writes the pairs given: x with y, scale_x with scale_y, left with top, width with height.
---@param node integer
---@param t KyubuUiTransform
---@return true? ok
---@return string? why
function game.ui_node_transform_set(node, t) end
---Lengthens the meshes at and under a node in their middle; the ends keep their shape. Adds to what was there.
---@param node integer
---@param add_width number
---@param add_height? number default 0
---@return true? ok
---@return string? why
function game.ui_node_stretch(node, add_width, add_height) end
---@param node integer a text node
---@return KyubuUiTextStyle? style
---@return string? why
function game.ui_text_style_get(node) end
---@param node integer a text node
---@param t KyubuUiTextStyle
---@return true? ok
---@return string? why
function game.ui_text_style_set(node, t) end
---The mouse in a widget node's frame: over it when 0 <= x < width and 0 <= y < height.
---@param node integer
---@return number? x
---@return number|string y_or_why
function game.ui_node_cursor(node) end
---Calls `fn(node)` when the player clicks the widget node. A node the game already connected (its own buttons) is refused:
---copy it.
---@param node integer
---@param fn fun(node: integer)
---@return integer? handle for ui_remove
---@return string? why
function game.ui_node_on_click(node, fn) end
---A node of the mod's own that calls `fn(draw)` each time the game draws it.
---@param parent integer? nil is the root
---@param fn fun(draw: KyubuUiDraw)
---@return integer? node
---@return integer|string handle_or_why the handle for ui_remove, or the reason
function game.ui_widget_create(parent, fn) end
---A line in the game's font. Only inside a widget's draw.
---@param t KyubuUiTextLine
---@return true? ok
---@return string? why
function game.ui_text_draw(t) end
---@param text string
---@param size number
---@return number? width pixels
---@return string? why
function game.ui_text_width(text, size) end
---A row of the title menu, above Exit.
---@param label string up to 63 bytes
---@param fn fun()
---@return integer? handle for ui_remove
---@return string? why
function game.title_item_add(label, fn) end
---Removes every title row and its clicks while true.
---@param hidden boolean
---@return true? ok
---@return string? why
function game.title_items_hide(hidden) end
---Ends a click handler, a widget (its node is hidden) or a title row of this mod.
---@param id integer
---@return true? ok
---@return string? why
function game.ui_remove(id) end
---The game's Direct3D 9 device (an IDirect3DDevice9*, as an address) and the size of the client area the engine draws into.
---@return {device: integer, width: integer, height: integer}? info
---@return string? why the reason
function game.render_get() end
---Starts one of the game's own particle effects (small cubes that fly out of `pos` and fall): the spray of a hit, a bomb, a splash. Put
---on the next World step's output, so it plays with the game's own. Local: other players do not see it. Client side only.
---@param p KyubuParticleSpec
---@return true? ok
---@return string? why the reason
function game.particle_spawn(p) end
---Plays a sound file by name: a mod's own assets/sounds/ file or one of the game's. Local. Client side only.
---@param name string
---@param opts? KyubuSoundSpec
---@return true? ok
---@return string? why the reason
function game.sound_play(name, opts) end
---Plays one of the game's own sounds by id (0 is hit.wav), heard from `opts.pos` or at the camera. Client side only.
---@param id integer 0 to 100
---@param opts? KyubuSoundSpec without `range`
---@return true? ok
---@return string? why the reason
function game.sound_play_game(id, opts) end
---The player's sound or music option. Client side only.
---@param name "sound_volume"|"music_volume"
---@return integer? value 0 to 100
---@return string? why the reason
function game.option_get(name) end
---Where the camera is and looks: eye and focus in world units, forward a unit vector, rotation in degrees. Client side only.
---@return {eye: number[], focus: number[], forward: number[], rotation: number[]}? camera
---@return string? why the reason
function game.camera_get() end
---Multiplies the creature's drawn colour; nil ends this mod's tint. Client side.
---@param creature KyubuCreature
---@param rgb? number[]
---@return true? ok
---@return string? why the reason
function game.creature_set_tint(creature, rgb) end
---Draws a model where the game draws the creature's stun mark; nil ends this mod's mark.
---@param creature KyubuCreature
---@param model_slot? integer
---@param max_scale? number
---@return true? ok
---@return string? why the reason
function game.creature_marker_set(creature, model_slot, max_scale) end
---Draws the creature in one pose until turned off. The creature still moves and acts.
---@param creature KyubuCreature
---@param on boolean
---@return true? ok
---@return string? why the reason
function game.creature_pose_freeze(creature, on) end
---Draws the creature once more somewhere else. With no id a copy is made; with an id it is moved.
---@param creature KyubuCreature
---@param copy {pos: number[], yaw: number?, color: number[]?, opacity: number?, mode: integer?, mode_ms: integer?}
---@param id? integer
---@return integer? id
---@return string? why the reason
function game.creature_copy_set(creature, copy, id) end
---@param id integer
---@return true? ok
---@return string? why the reason
function game.creature_copy_remove(id) end
---Where a part was in the creature's last draw. Parts: 0 root, 1 trunk, 2 body, 3 head, 4 hair, 7 weapon, 9 and 10 hands.
---@param creature KyubuCreature
---@param part integer
---@return {matrix: number[], pos: number[], model_size: number[], hand_scale: number, weapon_scale: number, look_pitch: number}? t
---@return string? why the reason
function game.creature_part_transform(creature, part) end

---The four levels at which a region's missions and dungeons roll their "+N" (nil: the game's 5, 10, 15, 19).
---@param levels integer[]|nil four rising levels, 0 to 127
---@return boolean|nil ok
---@return string|nil why
function game.area_plus_levels_set(levels) end

---Whether the player may use a consumable (nil removes the rule). Client side.
---@param rule (fn: fun(query: table): string|boolean|nil)|nil
---@return boolean|nil ok
---@return string|nil why
function game.item_use_rule(rule) end

---Whether a creature may equip an item: "no", "yes", "class" (the class test alone) or nothing. Client side.
---@param rule (fn: fun(query: table): string|boolean|nil)|nil
---@return boolean|nil ok
---@return string|nil why
function game.item_equip_rule(rule) end

---How many formulas a character knows. Client side.
---@param creature kyubu.Creature
---@return integer|nil count
---@return string|nil why
function game.creature_recipe_count(creature) end

---One known formula, index from 0. Client side.
---@param creature kyubu.Creature
---@param index integer
---@return table|nil item
---@return string|nil why
function game.creature_recipe_get(creature, index) end

---Writes one known formula. Client side.
---@param creature kyubu.Creature
---@param index integer
---@param item table {type, sub_type, rarity, material, modifier, level}
---@return boolean|nil ok
---@return string|nil why
function game.creature_recipe_set(creature, index, item) end

---Ends a joined player's connection. Server side.
---@param connection number the socket of net.connect or net.player_update
---@return boolean|nil ok
---@return string|nil why
function game.net_disconnect(connection) end

---Whether this program's server guard is active: true on a Server.exe that checks what clients send. False when it is
---turned off ([server] guard = false), when a part could not be installed, and on Cube.exe.
---@return boolean active
function game.server_guard_active() end

---The password of the server the game connects to next, nil or "" for none. Call it before the game connects; it is held
---until a connection made with it ends, or it is set again. Client side.
---@param password string|nil
---@return boolean|nil ok
---@return string|nil why
function game.join_password_set(password) end

---This program's join gate: its value (0 for none) and the mods it names, as a joiner's must match them.
---@return number|nil value
---@return {id: string, version: string}[]|string gate_mods the mods, or why there is no value
function game.join_gate() end
---The time of day of the side's World, milliseconds from midnight.
---@return integer? ms
---@return string? why the reason
function game.world_time_get() end
---Sets the time of day, 0 to 86400000. A joined client's call is refused.
---@param ms integer
---@return true? ok
---@return string? why the reason
function game.world_time_set(ms) end
---Starts a point light: it lights the models, the particles and the ground round `pos`, as the game's lamps and spell flashes do.
---Daylight hides it. At most 16 lights of mods are alive at once. Local: other players do not see it. Client side only.
---@param l KyubuLightSpec
---@return integer? id the light's id, for light_set and light_remove
---@return string? why the reason
function game.light_spawn(l) end
---Gives a light of this mod new fields (move it every frame to make it follow something); a life_ms above 0 counts again from now.
---@param id integer
---@param l KyubuLightSpec
---@return true? ok
---@return string? why the reason (no light of this mod has that id)
function game.light_set(id, l) end
---Ends a light of this mod now.
---@param id integer
---@return true? ok
---@return string? why the reason (no light of this mod has that id)
function game.light_remove(id) end
---Replaces this mod's group `key` of model props with `props` (an empty list ends it): the loader draws them from the next frame
---on, lit and culled as the terrain round them, until the group is replaced or removed, the mod is reloaded or the world is left.
---Keys are per mod. At most 4096 props in a group and 16384 in all. A refused call leaves the old group. Client side only.
---@param key integer any whole number from 0 to 2^53 the mod picks (a zone's or a hall's place)
---@param props KyubuModelPropSpec[]
---@param group? {cull?: number, bounds?: number} cull: blocks from the camera (200 by default, at most 400); bounds: the widest prop's reach from its pivot (3 by default)
---@return true? ok
---@return string? why the reason ("prop 4: scale is 0")
function game.prop_group_set(key, props, group) end
---Ends this mod's group `key` of model props now.
---@param key integer
---@return true? ok
---@return string? why the reason (this mod has no such group)
function game.prop_group_remove(key) end
---The block at x, y, z (blocks; each is rounded down) of this side's World: its type byte (the kind is type % 32: 0 air,
---1 solid, 2 water, 3 wet ground, 4 and up ground kinds) and its colour. nil and "unknown" for a place in no loaded zone
---(never read it as air). Either side, on the game thread.
---@param x number
---@param y number
---@param z number
---@return integer? type
---@return integer|string? r_or_why red, or the reason ("unknown")
---@return integer? g
---@return integer? b
function game.world_block(x, y, z) end
---The block at x, y, z (blocks, rounded down) of the zone being generated. Only inside a `worldgen.zone` handler.
---@param x number
---@param y number
---@param z number
---@return integer? type
---@return integer|string? r_or_why red, or the reason ("outside": not in the zone)
---@return integer? g
---@return integer? b
function game.worldgen_block_get(x, y, z) end
---Writes one block of the zone being generated (the game's setBlock). Only inside a `worldgen.zone` handler; a block outside the
---zone or outside z -256 to 1023 is not written (nil, "outside").
---@param x number
---@param y number
---@param z number
---@param type integer the type byte: the kind in bits 0 to 4, 0x40 inside a building
---@param r integer?
---@param g integer?
---@param b integer?
---@return boolean? ok
---@return string? why
function game.worldgen_block_set(x, y, z, type, r, g, b) end
---The blocks of many cells of the zone being generated, in one call. Only inside a `worldgen.zone` handler.
---@param cells integer[] a flat list: x, y, z of each cell
---@return integer[]? blocks a flat list: type, r, g, b of each cell
---@return string? why "not_found" when a cell's column is outside the zone
function game.worldgen_blocks_get(cells) end
---Writes many cells of the zone being generated, in order, in one call. Only inside a `worldgen.zone` handler.
---@param cells integer[] a flat list: x, y, z, type, r, g, b of each cell
---@return integer? written the cells written (those outside the zone or the z range are not)
---@return string? why
function game.worldgen_blocks_set(cells) end
---Fills the box min <= c < max with one block, clipped to the zone being generated. Only inside a `worldgen.zone` handler.
---@param x0 number
---@param y0 number
---@param z0 number
---@param x1 number
---@param y1 number
---@param z1 number
---@param type integer
---@param r integer?
---@param g integer?
---@param b integer?
---@return integer? written
---@return integer|string? clipped_or_why
function game.worldgen_fill(x0, y0, z0, x1, y1, z1, type, r, g, b) end
---Stamps a voxel model (4 bytes a voxel: red, green, blue, type; x fastest, then y, then z) turned by `rotation` quarter turns
---counter-clockwise, its lowest corner at x, y, z, clipped to the zone being generated. Voxels of kind 0 are skipped (written as
---air with `air`); `interior` marks every block as inside a building. Only inside a `worldgen.zone` handler.
---@param model {size_x: integer, size_y: integer, size_z: integer, voxels: string}
---@param x number
---@param y number
---@param z number
---@param rotation integer?
---@param options {air: boolean?, interior: boolean?}?
---@return integer? written
---@return integer|string? clipped_or_why
function game.worldgen_stamp(model, x, y, z, rotation, options) end
---Adds an object (door, chest, furniture, trap: a game object type) to the zone being generated, with an empty inventory. `pos` is
---world units (65,536 per block), the middle of the footprint at its bottom; `box` its size in blocks before the turn. The zone's
---saved state keeps an opened chest or door as for the game's own. Only inside a `worldgen.zone` handler.
---@param object {type: integer, pos: number[], rotation: integer?, box: number[], state: integer?}
---@return integer? index
---@return string? why
function game.worldgen_object_add(object) end
---Adds a light (a game plant model such as a torch, 51 to 54) to the zone being generated; `lit` (default true) makes it give light
---of `color`. Only inside a `worldgen.zone` handler.
---@param light {type: integer, pos: number[], scale: number?, rotation: number?, color: number[]?, lit: boolean?, support: boolean?, sway: boolean?}
---@return boolean? ok
---@return string? why
function game.worldgen_light_add(light) end
---Adds a creature spawn to the zone being generated, dressed and equipped the game's way; it is kept when the game refreshes the
---zone's population. Server side only (Server.exe, single player). Returns the id the creature will have. Only inside a
---`worldgen.zone` handler.
---@param spawn {type: integer, hostile: integer?, level: integer, pos: number[], rotation: number?, radius: number?, flags: integer?, power_base: integer?}
---@return number? creature_id
---@return string? why
function game.worldgen_spawn_add(spawn) end
---The ground at block column x, y: the z of the highest solid block (neither air nor water), so the block above it is not solid.
---Without `terrain`, read from the zone being generated (its trees, houses and dungeons included; "outside" for a column of
---another zone). With `terrain` true, the game's terrain height from the seed (before trees, cliffs, rivers and buildings), for
---any column whose region is loaded. Only inside a `worldgen.zone` handler.
---@param x integer
---@param y integer
---@param terrain boolean?
---@return integer? z
---@return string? why
function game.worldgen_ground_height(x, y, terrain) end
---What the game put in the zone being generated: its map cell (`cell_kind` 3 dungeon, 5 palace; `cell_style`, `cell_level`,
---`cell_power` the "+N") and the scenery record of its 8 by 8 square (`record_kind` 1 settlement, 5 ruins, ...), with the booleans
---`dungeon`, `palace`, `settlement`, `ruins`. A dungeon a mod structure claimed (placement `vanilla_dungeon`) has `dungeon` false,
---`claimed` true and `structure` its name ("<mod id>:<id>"): the game did not build its dungeon there. Only inside a `worldgen.zone`
---handler.
---@return {dungeon: boolean, palace: boolean, settlement: boolean, ruins: boolean, claimed: boolean, flags: integer, cell_kind: integer, cell_style: integer, cell_level: integer, cell_power: integer, record_kind: integer, structure: string?}? site
---@return string? why
function game.worldgen_site() end
---The grid-placed instances of mods' structures whose anchor column lies within `radius` blocks of column x, y on each axis, nearest
---first: of structure `id` ("<mod id>:<id>"), or of all with nil. An anchor whose region is not loaded yet is listed with
---`unchecked` true and z 0: it may be rejected once the region is. On the game thread, or inside a `worldgen.zone` handler.
---@param id string?
---@param x integer
---@param y integer
---@param radius integer 0 to 65,536
---@return {id: string, x: integer, y: integer, z: integer, unchecked: boolean}[]? instances
---@return string? why
function game.structure_find(id, x, y, radius) end
---The layout of the instance of structure `id` anchored at column x, y (as `structure_find` lists it), as the zones build it: its
---box (min <= c < max), its counts and its placed pieces. `failed` when it has no valid layout (nothing is built there).
---@param id string
---@param x integer
---@param y integer
---@return {failed: boolean, box_min: integer[], box_max: integer[], props: integer, fills: integer, pieces: {name: string, x: integer, y: integer, z: integer, rotation: integer, box_min: integer[], box_max: integer[]}[]}? layout
---@return string? why
function game.structure_layout(id, x, y) end
---A hit through the game's own cube::World::hitCreature, as a melee hit: armor (resistance when `magic`), dodge, block, the hit flash,
---the damage number, kills, XP and threat. The stun and the knock are exactly the ones given. Only inside a World step (a
---`sim.world_step` handler, or later in the same step). On a joined client the hit is sent to the server, as the game's own.
---@param attacker KyubuCreature? nil for none
---@param target KyubuCreature
---@param hit {damage: number, stun_ms?: integer, knock?: number[], magic?: boolean, ignore_defense?: boolean} knock {x, y, z}, blocks per second
---@return boolean? landed true when it went through, false when void, dodged or blocked
---@return string? why the reason it was refused
function game.hit(attacker, target, hit) end
---Same as kyubu.game.hit.
---@param attacker KyubuCreature?
---@param target KyubuCreature
---@param hit {damage: number, stun_ms?: integer, knock?: number[], magic?: boolean, ignore_defense?: boolean}
---@return boolean? landed
---@return string? why
function game.creature_hit(attacker, target, hit) end

---@class KyubuAnimationApi
local animation = {}

---Binds an animation clip to an ability of this mod (`kyubu.ability.define` does the same through its `anim` key). The ability is drawn
---with the clip while it runs; binding again replaces the clip. Any trust level, either side: a server side only records the binding.
---@param ability_id string the mod's own ability ("demo:slam"), defined first
---@param clip_id string the clip's id ("demo:slam_clip")
---@return boolean? ok true; nil when the call fails (another mod's ability, a vanilla one, an ability or a clip that does not exist, or a build whose pose provider is not verified)
---@return string? why the reason
function animation.bind(ability_id, clip_id) end

---Binds a clip to an ability of this mod for one creature only, named by its game id (`creature:get().id`): while that creature runs
---the ability it is drawn with this clip and its steps' markers come from it; every other creature keeps the ability's clip. A Fire
---Mage's release clip after the charge is one. The binding lasts until it is dropped (clip nil), the creature goes or the world is left.
---@param ability_id string the mod's own ability, defined first
---@param creature_id integer the creature's game id
---@param clip_id string? the clip's id; nil drops the creature's binding
---@return boolean? ok true; nil when the call fails (as for `animation.bind`, or creature id 0)
---@return string? why the reason
function animation.bind_for(ability_id, creature_id, clip_id) end

---What kyubu.game.ability_get reads.
---@class KyubuAbilityInfo
---@field number integer the ability's number in kyubu:abilities (vanilla 1 to 110, a mod's from 111); 0 for none
---@field id string its id ("cubeworld:smash", "demo:burst")
---@field elapsed_ms integer the milliseconds since it started

---What kyubu.game.creature_give_item adds.
---What kyubu.game.light_spawn starts and light_set changes. `pos` and `radius` are required.
---@class KyubuLightSpec
---@field pos {x: integer, y: integer, z: integer}|integer[] world units: 65,536 per block; x east, y north, z up
---@field radius number blocks, above 0 to 64 (a lamp of rarity 4 reaches 42)
---@field color? {r: number, g: number, b: number}|number[] 0 to 16 each, the strength in it (the game's lamps 0.45 to 1.05); 1, 0.8, 0.6 by default
---@field life_ms? integer it ends by itself after this many ms; 0 (the default) lives until light_remove
---@field fade_ms? integer the last fade_ms of its life dim it to nothing; at most life_ms

---One model prop for kyubu.game.prop_group_set. `model`, `pos` and `scale` (or `xf`) are required.
---@class KyubuModelPropSpec
---@field model string "<mod id>:<name>", one of this mod's models (add_model), or a game model "cubeworld:<name>"
---@field pos {x: integer, y: integer, z: integer}|integer[] where the pivot goes, world units: 65,536 per block
---@field yaw? number radians about z (a quarter turn is math.pi / 2); 0 by default
---@field scale? number blocks a voxel, above 0
---@field pivot? {x: number, y: number, z: number}|number[] voxels of the model; the middle of its footprint at its bottom by default
---@field xf? number[] 9 numbers, row-major: the model's x, y and z axes in blocks; replaces yaw and scale
---@field glow? boolean drawn in full light
---@field block_light? boolean lit as the terrain round it (the light of the open blocks over its footprint)
---@field opacity? number 0 to 1; 1 by default
---@field shininess? number 0 to 1, the game's metal shimmer above 0; 0 by default

---What kyubu.game.particle_spawn starts. Only `pos` is required.
---@class KyubuParticleSpec
---@field pos {x: integer, y: integer, z: integer}|integer[] world units: 65,536 per block; x east, y north, z up
---@field type? integer 0 solid, 1 bomb (the default), 2 no spread, 3 no acceleration, 4 no gravity
---@field count? integer how many particles, 1 to 1000 (the default is 8; the game's own sites make 3 to 20)
---@field scale? number the size of one particle, above 0 to 16 (the default is 0.25; the game's sites use 0.1 to 0.5)
---@field spreading? number how far they scatter, 0 to 64 (the default is 3; the sites use 3 and 8)
---@field accel? {x: number, y: number, z: number}|number[] the default is 0, 0, 10, the game's hit effect
---@field color? number[] {red, green, blue} or {red, green, blue, alpha}, each 0 to 1; the default is white
---@field collide? boolean they stop at solid blocks and rest where they land
---@field life_ms? integer each particle's whole life, at most 60000; 0 (the default) is the game's 4000
---@field life_jitter_ms? integer each life is cut by up to this much, at random
---@field scale_end? number the size goes from `scale` to this over the life; 0 (the default) keeps `scale`
---@field drag? number 0 to 64: the speed is multiplied by e^(-drag * seconds)
---@field rise? number an upward acceleration, blocks a second squared (gravity is 30 down)
---@field seek? {target: {x: integer, y: integer, z: integer}|integer[], speed: number, reach?: number, shrink?: number} fly to `target` (world units) at `speed` blocks a second and end within `reach` (0.25)
local _ParticleSpec = {}

---How kyubu.game.sound_play plays a sound; every key is optional.
---@class KyubuSoundSpec
---@field pos? {x: integer, y: integer, z: integer}|integer[] the sound's place, world units: quieter with the distance from the camera
---@field volume? number 0 to 16; 1 (the default) is the sound as it is at the player's sound option
---@field pitch? number above 0 to 2; 1 by default
---@field range? number sound_play only: silent from this many blocks on; 0 (the default) is 100
local _SoundSpec = {}

---@class KyubuItemSpec
---@field type integer cube::ItemData.type, 1 to 25 (3 is a weapon, 12 coins)
---@field sub_type? integer the kind within the type; default 0
---@field level? integer 1 to 32767: the stored level (the game shows its power); the quantity for coins and stackable types; default 1
---@field rarity? integer 0 to 4; default 0
---@field material? integer 0 to 255; default 0
---@field modifier? integer 0 to 4294967295, the seed of the stat roll; default 0
---Builds a creature the way the game builds its own, and returns it. Server side only; single-player Cube.exe only
---for now. Inside a World step it enters the world after the step. A field of the wrong type raises.
---@param spawn KyubuSpawn
---@return KyubuCreature? creature nil when the call fails (a value it refuses: the reason names the field)
---@return string? why the reason
function game.creature_spawn(spawn) end

---The creature kind of a creature (docs/game-api.md, "Creature kinds"). Either side.
---@param creature KyubuCreature
---@return string? id "<mod id>:<kind id>"; nil for a creature of the game's own types, or when the call fails
---@return string? why the reason, when the call fails
function game.creature_kind_of(creature) end

---A registered creature kind.
---@class KyubuCreatureKind
---@field id string "<mod id>:<kind id>"
---@field name string the name plate
---@field number integer its creature type in this world, 156 to 255; 0 when this world has none for it
---@field like? integer the cube::EntityType whose traits it takes
---@field box number[] the hit box, blocks

---The registered creature kinds, by id. Either side.
---@return KyubuCreatureKind[]? kinds
---@return string? why the reason, when the call fails
function game.creature_kind_list() end

---What kyubu.game.creature_spawn builds.
---@class KyubuSpawn
---@field type? integer cube::EntityType (kyubu.game.enum("cube::EntityType") lists them); required without `kind`, absent with it
---@field kind? string a creature kind, "<mod id>:<kind id>" ([[creature_kind]] in mod.toml): the creature gets its type number, box and name
---@field hostile integer cube::HostileType other than 0: 1 hostile, 2 friendly, 3 named friendly (a name and a talk prompt), 5 pet (nameless), 6 target
---@field level integer 1 or more
---@field pos {x: number, y: number, z: number}|number[] world units (a fraction is dropped): 65,536 per block
---@field yaw? number facing, degrees counter-clockwise from north (+y); default 0
---@field behavior? "still"|"monster"|"friendly"|"companion"|"guard"|"default" "still" (default): stands still; "monster": the zone default of a monster, it fights, looks at the player and wanders; "friendly": looks at the player, wanders and fights the creatures hostile to it when they come close; "companion": follows `owner` and fights what it fights (hostile 3 is a named summon, 2 a nameless creature); "guard": fights and walks `path`; "default": what the game gives a creature nobody chose a behaviour for (the monster's, nothing for a target)
---@field owner? KyubuCreature "companion" only, required: the creature it follows (a creature of this side)
---@field path? {x: number, y: number, z: number}[]|number[][] "guard" only, required: 1 to 64 waypoints in world units, walked in turn

---A creature from the game API: one object per creature per side, so `==` and table keys work.
---`tostring(c)` gives "creature 0x<handle> (id <game id>)", or "(gone)".
---@class KyubuCreature
local KyubuCreature = {}
---Whether the creature still exists. Never raises.
---@return boolean
function KyubuCreature:valid() end
---Same as kyubu.game.creature_get(c).
---@return KyubuCreatureInfo? info nil when the call fails (for a gone creature: "the creature is gone")
---@return string? why the reason
function KyubuCreature:get() end
---Same as kyubu.game.creature_teleport(c, x, y, z).
---@param x integer
---@param y integer
---@param z integer
---@return boolean? ok
---@return string? why the reason
function KyubuCreature:teleport(x, y, z) end
---Same as kyubu.game.creature_set_yaw(c, yaw).
---@param yaw number degrees
---@return boolean? ok
---@return string? why the reason
function KyubuCreature:set_yaw(yaw) end
---Same as kyubu.game.creature_set_flags(c, flags).
---@param flags KyubuCreatureFlags
---@return boolean? ok
---@return string? why the reason
function KyubuCreature:set_flags(flags) end
---Same as kyubu.game.creature_state_get(c).
---@return KyubuCreatureState? state
---@return string? why the reason
function KyubuCreature:state() end
---Same as kyubu.game.creature_state_set(c, t).
---@param t KyubuCreatureState
---@return boolean? ok
---@return string? why the reason
function KyubuCreature:set_state(t) end
---Same as kyubu.game.creature_give_item(c, item).
---@param item KyubuItemSpec
---@return boolean? ok
---@return string? why the reason
function KyubuCreature:give_item(item) end
---Same as kyubu.game.creature_pet_item_get(c).
---@return KyubuItemSpec? item
---@return string? why the reason
function KyubuCreature:pet_item() end
---Same as kyubu.game.creature_pet_item_equip(c, item).
---@param item KyubuItemSpec
---@return boolean? ok
---@return string? why the reason
function KyubuCreature:equip_pet(item) end
---Same as kyubu.game.creature_combat_target(c).
---@return number? id
---@return string? why the reason
function KyubuCreature:combat_target() end
---Same as kyubu.game.creature_box_set(c, x, y, z).
---@param x number
---@param y number
---@param z number
---@return boolean? ok
---@return string? why the reason
function KyubuCreature:set_box(x, y, z) end
---Same as kyubu.game.ability_get(c).
---@return KyubuAbilityInfo? info
---@return string? why the reason
function KyubuCreature:ability() end
---Same as kyubu.game.ability_cooldown(c, ability).
---@param ability integer|string
---@return integer? ms
---@return string? why the reason
function KyubuCreature:cooldown(ability) end
---Same as kyubu.game.ability_cooldown_set(c, ability, ms).
---@param ability integer|string
---@param ms integer
---@return boolean? ok
---@return string? why the reason
function KyubuCreature:set_cooldown(ability, ms) end

---The flags of a creature (kyubu.game.creature_set_flags; kyubu.game.creature_get reads them).
---@class KyubuCreatureFlags
---@field unstoppable boolean? a hit gives no push, no stun and no slow (a mod that snares, freezes, launches or pulls must skip it)
---@field invulnerable boolean? a hit does no damage (no hp loss, no number)
---@field rooted boolean? does not walk, is not knocked back and does not act; its AI stays in place (both exes)
---@field flying boolean? no gravity and no fall: its vertical velocity is the one the mod writes (the game's collision holds); the owner's side, Cube.exe
---@field disarmed boolean? the local player's attack, skill and teleport input starts nothing and ability_start refuses; the owner's side, Cube.exe
---@field unseen boolean? hostile creatures drop it from their threat maps and never pick it as a first target; set from the server side, Cube.exe

---A creature's movement and combat state (kyubu.game.creature_state_get, creature_state_set).
---@class KyubuCreatureState
---@field pos {x: integer, y: integer, z: integer}? world units, 65,536 per block
---@field velocity {x: number, y: number, z: number}? blocks per second
---@field knock {x: number, y: number, z: number}? the knockback, blocks per second
---@field aim {x: number, y: number, z: number}? where the aim ray meets the world, blocks from pos
---@field mode integer? the activity, 0 for none
---@field mode_ms integer? ms since the mode started
---@field stun_ms integer? the stun left; 0 or less is none
---@field slowed_ms integer? the slow left
---@field charge number? the charged mp
---@field hp number? written only when given
---@field accel {x: number, y: number, z: number}? the push the creature moves with
---@field mp number? the mana
---@field roll_ms integer? the dodge roll's time left
---@field riding_stamina number? the drops under a pet
---@field hit_flash number? 0 to 1, the white blink of a hit; the game fades it
---@field stealth number? 0 to 1; the game raises or drains it every step
---@field body_roll number? the body's lean, degrees
---@field on_ground boolean? read only
---@field in_water boolean? read only
---@field at_wall boolean? read only
---@field climbing boolean? read only
---@field gliding boolean? read only

---What kyubu.game.creature_get reads.
---@class KyubuCreatureInfo
---@field id integer the game's id (negative for creatures made at run time)
---@field type integer cube::EntityType (kyubu.game.enum("cube::EntityType") names it)
---@field hostile integer cube::HostileType: 0 player, 1 hostile, 2 friendly, 3 named friendly, 5 pet, 6 target
---@field level integer
---@field hp number
---@field pos {x: integer, y: integer, z: integer} world units: 65,536 per block; x east, y north, z up
---@field yaw number facing, degrees counter-clockwise from north (+y)
---@field flags KyubuCreatureFlags what creature_set_flags set
---@field max_hp number the game's maximum health
---@field hp_multiplier number the factor of max_hp that creature_hp_multiplier_set writes
---@field xp integer the experience held towards the next level
---@field owner_id integer the game id of the owner (a pet's player), 0 for none
---@field pet_id integer the game id of the creature's pet, 0 for none

---This mod's options (docs/config.md), declared in its config.toml; the player's values live in
---kyubu/config/<id>.toml. Available at every trust level, and only for the mod's own options.
---@class KyubuConfigApi
local config = {}
---Reads an option.
---@param key string
---@return boolean|number|string|nil value nil when the option is not declared
---@return string? why the reason when there is no value
function config.get(key) end
---Sets an option: validated like the player's file, then saved. Handlers of "config.changed" run on the next frame.
---@param key string
---@param value boolean|number|string
---@return boolean|nil ok
---@return string? why the reason when the value is not allowed or the option is not declared
function config.set(key, value) end

---The API table of the running mod. Each mod gets its own table per side.
---@class Kyubu
---@field id string this mod's id
---@field side KyubuSideName side this script runs on
---@field trust KyubuTrust
---@field registry KyubuRegistryApi
---@field model KyubuModelApi
---@field text KyubuTextApi
---@field assets KyubuAssetsApi
---@field channel KyubuChannelApi
---@field ui KyubuUiApi
---@field config KyubuConfigApi this mod's options
---@field animation KyubuAnimationApi the animation binding (any trust level)
---@field ffi? ffilib LuaJIT FFI (full trust only)
---@field game? KyubuGameApi the game API (full trust only)
kyubu = {}

-- ---------------------------------------------------------------- logging & info
---@param ... any
function kyubu.log(...) end
---@param ... any
function kyubu.debug(...) end
---@param ... any
function kyubu.info(...) end
---@param ... any
function kyubu.warn(...) end
---@param ... any
function kyubu.error(...) end
---@return KyubuPhaseName
function kyubu.phase() end
---@return KyubuHostInfo
function kyubu.host() end
---Side of the running callback.
---@return KyubuSideName|nil
function kyubu.current_side() end
---@return string
function kyubu.game_dir() end
---Per-mod writable folder (kyubu/data/<id>), created on first use.
---@return string
function kyubu.data_dir() end
---Reads a file from this mod's package (folder or zip).
---@param path string relative to the package root
---@return string|nil
function kyubu.read_file(path) end
---@param id string
---@return string|nil version the version of the loaded mod, nil if not loaded
function kyubu.is_mod_loaded(id) end
---The session manifest (JSON): build, mods, registry hashes.
---@return string
function kyubu.manifest() end
---@return KyubuModInfo[]
function kyubu.mods() end
---Callback time (ms, last frame) and number of hooks of a mod.
---@param id string
---@return number|nil ms_per_frame
---@return integer? hooks
function kyubu.stats(id) end
---@param id string
---@return string|nil state "loaded", "disabled", "failed", "faulted" or "skipped"
function kyubu.mod_state(id) end
---Names of all native API functions with the side they may be called from (for tooling and tests).
---@return table<string, "client"|"server"|"both">
function kyubu.api_functions() end

-- ---------------------------------------------------------------- scheduling
---Runs `fn` on the main thread at the start of the next frame (thread-safe).
---@param fn fun()
---@return true|nil ok
---@return string? err
function kyubu.run_on_main_thread(fn) end
---Registers a function to run when the script is unloaded (hot reload or shutdown).
---@param fn fun()
function kyubu.on_unload(fn) end

-- ---------------------------------------------------------------- events
---Subscribes to an event. Higher priority runs first; equal priorities run in load order.
---@param name string e.g. "frame.begin", "lifecycle.register", "mymod:custom"
---@param fn fun(ev: KyubuEvent)
---@param priority? integer default 0
---@param side? "client"|"server"|"both" default: this script's side
---@return integer|nil id
---@return string? err "unavailable" if this build has no hook for the event
function kyubu.on(name, fn, priority, side) end
---@param id integer
---@return true|nil ok
---@return string? err
function kyubu.off(id) end
---Emits a custom event in this mod's namespace ("<id>:name"). Handlers see `value` as ev.value.
---@param name string
---@param value? any
---@param cancellable? boolean
---@return boolean|nil cancelled
---@return string? err
function kyubu.emit(name, value, cancellable) end

-- ---------------------------------------------------------------- channels helpers
---Serialises nil/boolean/number/string/table values into a string (used by channel.send).
---@param v KyubuPackable
---@return string
function kyubu.pack(v) end
---Reverses kyubu.pack; returns non-packed strings unchanged.
---@param s string
---@return any
function kyubu.unpack(s) end

-- ---------------------------------------------------------------- interfaces
---Publishes a pointer (FFI cdata address as a number, or lightuserdata) under `name` for other mods.
---@param name string "<id>:name"
---@param version integer
---@param value number|lightuserdata
---@return true|nil ok
---@return string? err
function kyubu.publish(name, version, value) end
---@param name string
---@param min_version? integer
---@return lightuserdata|nil pointer
---@return integer|string version_or_err
function kyubu.interface(name, min_version) end

-- ---------------------------------------------------------------- console
---Registers a console command (client only). `print` writes a line to the console.
---@param name string "<id>:name"
---@param help string
---@param fn fun(args: string, print: fun(...))
---@return true|nil ok
---@return string? err
function kyubu.command(name, help, fn) end

---Lays one of this mod's structures with `fn` instead of the built-in grower (docs/structures.md); nil gives the grower back. `fn`
---runs once per attempt, on the zone thread (or the caller's, for structure_layout), and must not call the game. Every trust level.
---@param id string the structure's own id, without "<mod id>:"
---@param fn fun(b: KyubuStructureBuilder)|nil
---@return true|nil ok
---@return string? err "not found" when the mod has no such structure
function kyubu.structure_register(id, fn) end

---The builder of one attempt of a custom generator: good only inside its call (a later use raises). Indices count from 0.
---@class KyubuStructureBuilder
local KyubuStructureBuilder = {}
---The anchor block (its z by the structure's terrain rule) and the attempt's number, 0 first.
---@return {x: integer, y: integer, z: integer, attempt: integer}
function KyubuStructureBuilder:attempt() end
---A whole number in [0, bound) from the attempt's generator, the whole 32 bits without a bound. Use it, not math.random.
---@param bound? integer
---@return integer
function KyubuStructureBuilder:random(bound) end
---@param name string the piece's name (its .cub's stem)
---@return integer|nil index
---@return string? err "not found"
function KyubuStructureBuilder:piece(name) end
---@param piece integer
---@param name string
---@return integer|nil index
---@return string? err "not found"
function KyubuStructureBuilder:connector(piece, name) end
---Puts a piece turned by `rotation` quarter turns with the lowest corner of the turned piece at x, y, z.
---@return integer|nil placed
---@return string? err
function KyubuStructureBuilder:place(piece, x, y, z, rotation) end
---Puts a piece so that its connector `conn` meets connector `at_conn` of placed piece `at` face to face.
---@return integer|nil placed
---@return string? err "the connectors cannot meet"
function KyubuStructureBuilder:attach(at, at_conn, piece, conn, rotation) end
---Closes a connector with its kind's cap piece (growth.cap).
---@return integer|nil placed
---@return string? err
function KyubuStructureBuilder:cap(at, at_conn) end
---Whether a piece placed so would overlap nothing, and would lie within growth.reach and growth.height. Nothing is placed.
---@return boolean free
---@return boolean within
function KyubuStructureBuilder:fits(piece, x, y, z, rotation) end
---The connectors of placed pieces that meet no other.
---@return {placed: integer, connector: integer}[]
function KyubuStructureBuilder:open() end
---A box min <= c < max of one block, stamped before the pieces; type 0 carves.
---@return true|nil ok
---@return string? err
function KyubuStructureBuilder:fill(x0, y0, z0, x1, y1, z1, type, r, g, b) end
---A prop, after the pieces' own. `box` defaults to {1, 1, 1}, `facing` to 0 (0 +x, 1 +y, 2 -x, 3 -y, 4 +z, 5 -z).
---@param t {kind: string, pos: integer[], box?: integer[], facing?: integer, params?: table<string, string|number>}
---@return true|nil ok
---@return string? err
function KyubuStructureBuilder:prop(t) end
---Marks the attempt failed; `reason` goes to the log.
---@param reason? string
---@return true|nil ok
function KyubuStructureBuilder:fail(reason) end

-- ---------------------------------------------------------------- symbols & memory
---Resolves a symbol from the symbol maps (verified symbols only).
---@param name string e.g. "Database::get"
---@return number|nil address
---@return string? err
function kyubu.symbol(name) end
---@param rva integer
---@return number address
function kyubu.rva_to_addr(rva) end
---@param address number
---@return integer rva
function kyubu.addr_to_rva(address) end
---Guarded memory read; returns nil instead of crashing on a bad address.
---@param address number
---@param length integer
---@return string|nil bytes
---@return string? err
function kyubu.read(address, length) end

-- ---------------------------------------------------------------- full trust only
---Guarded memory write. Full trust only.
---@param address number
---@param bytes string
---@return true|nil ok
---@return string? err
function kyubu.write(address, bytes) end
---Patches bytes (restored on unhook/unload; overlapping patches of other mods are refused). Full trust only.
---@param address number
---@param bytes string
---@return integer|nil id
---@return string? err
function kyubu.patch(address, bytes) end
---Allocates with the game's operator new. Full trust only.
---@param size integer
---@return number|nil address
function kyubu.game_alloc(size) end
---Frees memory from kyubu.game_alloc / the game. Full trust only.
---@param address number
function kyubu.game_free(address) end
---Removes a hook or patch installed by this mod.
---@param id integer
---@return true|nil ok
---@return string? err
function kyubu.unhook(id) end
---Hooks a function. `ctype` is an FFI function pointer type including the calling convention,
---e.g. "bool(__thiscall*)(void*, void*, void**, uint32_t*)". The handler receives `next` first. Full trust only.
---@param target string|number symbol name or address
---@param ctype string
---@param fn fun(next: function, ...): any
---@param priority? integer
---@return integer|nil id
---@return string? err
function kyubu.hook(target, ctype, fn, priority) end
---Hooks an imported function in the host executable's import table. Full trust only.
---@param dll string e.g. "kernel32.dll"
---@param func string e.g. "GetTickCount"
---@param ctype string
---@param fn fun(next: function, ...): any
---@param priority? integer
---@return integer|nil id
---@return string? err
function kyubu.hook_import(dll, func, ctype, fn, priority) end
---Hooks a virtual method (slot `index` of the object's vtable). Full trust only.
---@param object number|lightuserdata
---@param index integer
---@param ctype string
---@param fn fun(next: function, ...): any
---@param priority? integer
---@return integer|nil id
---@return string? err
function kyubu.hook_vtable(object, index, ctype, fn, priority) end
---Runs `fn` with the CPU registers at an instruction address. Full trust only.
---@param target string|number symbol name or address
---@param fn fun(ctx: KyubuCpuContext)
---@return integer|nil id
---@return string? err
function kyubu.hook_mid(target, fn) end
