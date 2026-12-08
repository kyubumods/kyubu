# Structures

A mod can add buildings, ruins and dungeons to the world: structures made of voxel pieces, laid out from the world seed and
built into each zone as the game generates it. Nothing is saved. Every zone that holds part of an instance works out the same
layout again from the seed, on both exes and on every build (openspec `add-structure-generation`).

This page covers the files, how the loader places and builds them, custom generators (C and Lua), and the calls and events that
go with them. The full key reference is in the headers: the structure file in
[structure.h](../loader/src/structgen/structure.h), a piece in [piece.h](../loader/src/structgen/piece.h), the grower in
[grow.h](../loader/src/structgen/grow.h), the terrain rules in [terrain.h](../loader/src/structgen/terrain.h), grid placement
in [placement.h](../loader/src/structgen/placement.h), and what props become in
[structure_props.h](../loader/src/game/structure_props.h). Use the preview tool, `kyubu-structures`
([dev-tools.md](dev-tools.md#kyubu-structures-the-structure-preview)), to look at a structure without the game.

The example mod [structure_demo](../mods-examples/structure_demo) is a small stone cellar: a hut with steps down, passages, a crypt
with three skeletons and a storeroom with a chest, every piece drawn as a `.cub` with its sidecar.

## Files

```
my_mod/
  mod.toml
  assets/
    structures/
      cellar.structure.toml      # one structure, named "my_mod:cellar"
      cellar/                    # a piece folder the file names
        entrance.cub             # a piece: the voxel model ...
        entrance.piece.toml      # ... and its sidecar
        corridor.cub
        corridor.piece.toml
        door_cap.cub
        door_cap.piece.toml
```

The structures are the `<id>.structure.toml` files sitting directly in the `structures/` folder of the mod's assets (the
`assets` key of `mod.toml`, `assets` by default). Each is named `<mod id>:<id>`. They are loaded at boot, as each mod's package
is opened and before its native init and its scripts run. A file with an error is refused with a log line that names the file,
the key and the reason, and the rest still load. Zip mods work too: their structure files are unpacked into the mod's cache
folder first.

### Pieces

A piece is a `.cub` model and a `.piece.toml` sidecar. The sidecar gives the piece's tags, its weight in random picks, a
per-structure limit (`max`), whether it stands on a foundation, its connectors and its marker table.

- A **connector** is an opening on the piece's surface: a `kind` (one of the structure's `kinds`), a `facing` (`+x +y -x -y +z
  -z`), the lowest cell of the opening (`at`) and its `size`. Two pieces join where two connectors of the same kind and size meet
  face to face.
- A **marker** is a voxel colour that does not become a block. Colours whose channels are each 0, 127 or 255 are markers (the
  style of the game's own building markers) and each needs an entry: `prop = "<kind>"` turns each connected box of those voxels
  into a prop, `block = [r, g, b]` into a plain block. The structure file may give a marker table for the whole set. A piece's
  own entry wins.

### The structure file

The file lists the connector `kinds`, the piece folders, the `start` piece, and optional tables:

- `[growth]`: the built-in grower's rules: the piece `budget`, `depth`, `branch` chance, `tries` per connector, `layout_tries`,
  how far the structure may `reach` and its `height` range, the `cap` piece for each kind (it closes an open connector), `follow`
  rules by tag, `weights`, and `[[growth.require]]` entries that a layout must meet (for example one `boss` room at depth 4 or
  more).
- `[terrain]`: where the anchor's z goes. `surface` (the default) puts the start piece's floor in place of the ground's top
  block. `buried` puts it `depth` blocks under the ground, and `fixed` at a given `z`. Every piece's box is carved to air first,
  then holds the piece's own voxels. Under `surface`, a piece with `foundation = true` is filled down to the ground, and
  `clear = n` (0 to 16) also carves to air `n` columns round the start piece, from just above its floor to `n` above its top:
  trees, rocks and a bank of earth in front of its doors go, and the ground there is left level with its floor. Half the start
  piece's longer side plus `n` must be at most `growth.reach`.
- `[placement]`: where instances go (below).
- `[props.<kind>]`: what each prop kind becomes (below).

## Placement

Mode `grid` (the default): the world is cut into squares of `spacing` zones (a zone is 256 by 256 columns). Each square holds
at most one instance, with the chance `chance`. Its anchor column comes from the world seed, the structure's name and the
square, so every zone finds the same anchor. An anchor is rejected in these cases:

- its zone holds a game site (a dungeon, a palace, a settlement, ruins);
- it is under water and `under_water` is not set;
- the ground lies outside `height`;
- the ground under the start piece varies by more than `slope`;
- the ground round the start piece rises more than `rise` above the ground at the anchor (rule `surface` only). "Round" is
  `terrain.clear` columns out from the start piece, at least 2. With `clear`, this keeps the clearing from becoming a deep cut
  into a hillside.

The anchor is checked against the game's own terrain height and region cells. An anchor in a region the game has not made yet
is checked once that region is loaded.

Mode `vanilla_dungeon` adds the structure to the game's dungeon pools: it takes over some of the game's own ordinary dungeon
sites. `biomes` (needed) lists the pools it joins, and `weight` (1 to 100, default 1) its size in them; `level` (`[lo, hi]`)
limits it to sites of those levels. The large palaces are never taken.

| Biome | A site is in it when (at the zone's centre, first match) | The game's types in its pool |
|---|---|---|
| `ocean` | the game names the land there "Ocean of ..." | as the climate gives: four, or temple |
| `lava` | the ground is fire lands | pyramid, or four where cooler |
| `jungle` | the game chose a temple | temple |
| `desert` | the game chose a pyramid | pyramid |
| `snow` | the temperature is below the snow line | castle, ruins, catacombs, palace |
| `normal` | otherwise | castle, ruins, catacombs, palace |

Each of the game's types weighs 1, so `weight = 1` makes the structure as common as one of them: a fifth of the normal sites
with one such structure, a sixth with two. In desert and jungle, where the game has one type, it is half. The draw comes from the
world seed, the zone and each structure's name, so every exe gives the same answer, and adding a structure only moves sites to
it: no other site changes hands.

- The game's dungeon is not built in a claimed zone. The structure is built there instead, anchored at the zone's centre
  column, then its terrain rule. A site whose layout fails keeps the game's dungeon (the log says why).
- Its spawns take the site's level and +N (`level = "zone"` and the default `power`), with the dungeon flag (`dungeon`
  defaults to `true`), as the game's dungeon monsters do.
- It may reach one zone past the dungeon zone on each side (`growth.reach` at most 383). Those zones build their part too.
- The region's cells and the world map stay as they are, and a world entered without the mod has the game's dungeon back. The
  map shows the site's level, and its label is the game's ("Andar Castle") unless the structure has a `title`.
- `title` (optional, at most 64 bytes, at most one `@`) names a claimed site on the world map, in the place banner shown on
  arrival, and in the sentences that name it (the quest tag's objective, a villager's talk), in place of the game's label. `@` becomes the name the game gives the site, so `title = "@ Cellar"` turns
  "Andar Castle" into "Andar Cellar". Only `Cube.exe` draws names, so the server needs no title. The title follows from the site's
  map record alone, so far sites on the map have theirs too; a site whose layout fails when its zone is made (rare) keeps the game's
  dungeon but still shows the title. The map asks the World for the climate there; where the World has none yet, the game's label
  shows.
- The site keeps the game's area and its quest. The area is a circle round the dungeon zone's centre, 150 blocks in radius:
  the game's dungeon quest for it starts when a player comes inside, and its tag shows out to about 124 blocks. The loader
  widens a claimed site's area so the whole structure is inside where the tag shows: `area` (optional, 1 to 542) is the
  horizontal radius from the anchor column that holds every block of the structure, and the area's radius becomes `area` / 0.827
  (at most 640; never below the game's 150). Without `area`, the corner of the reach square is taken (`growth.reach` x 1.414),
  which is safe but wide. The dragon's den sets 330 (radius 400). To let a player complete the quest, give the structure's boss
  `KyubuSpawn.quest = KY_SPAWN_QUEST_DUNGEON` with the site's zone (see [creature_spawn](game-api.md#creature_spawn)): its death
  then completes the quest with the game's rewards. The quest's text is the game's and still names the vanilla site.
- Inside `worldgen.zone`, `worldgen_site` reports a claimed zone with `KY_SITE_STRUCTURE` and the structure's name, not
  `KY_SITE_DUNGEON`.
- Skipping the game's dungeon changes the game's random sequence for the rest of that zone (its plants and creatures). Other
  zones are not affected.
- `structure_find` and `structure_layout` list grid instances and claimed dungeons (at the zone's centre column).

## What the loader does with a zone

When the game generates a zone (on its zone thread, at `cube::World::zoneGeneratedSite`), the loader runs these steps in order:

1. It lists the instances of every structure whose area reaches into the zone.
2. It lays out each instance with the built-in grower or with the structure's custom generator. Layouts are kept in a cache of 32,
   keyed by structure, seed and anchor, so the neighbouring zones of one instance reuse it.
3. It stamps the zone's part of each instance: the fills (carves, foundations, a generator's own fills), then the pieces' blocks,
   then the props whose lowest corner lies in the zone.
4. It raises `structure.built` for each instance, then `worldgen.zone` ([events.md](events.md)).

Each zone logs one line, `built in ... ms (laying, stamping)`, with a warning past 5 ms.

### Props

A prop's `[props.<kind>]` table says what it `becomes`: `object`, `light`, `spawn` or `none` (a place a mod can read with
`structure_layout`). The params, all text values, say which object, light or spawn it is:

| becomes | params |
|---|---|
| `object` | `object` (`door`, `big_door`, `window`, `spike_trap`, `chest`, `table`, `stool`, `bed`, `barrel`, or a number 0 to 127), `state` (1, the default: a closed door or an unopened chest), `box` (`"x y z"`, by default the prop's cells) |
| `light` | `light` (`torch`, the default, `red_torch`, `green_torch`, `blue_torch`, `yellow_torch`, `plant_torch`, `lantern`, `chandelier`, or a number), `color` (`"r g b"`, 0 to 1), `scale`, `lit`, `support` |
| `spawn` | `entity` (a `cube::EntityType` number, needed), `hostile` (default 1), `level` (a number, or `zone`, the default: the zone's map level), `power` (the +N, 0 to 4; default 0, or a claimed dungeon's +N), `elite`, `dungeon` (`true` or `false`; default `false`, `true` in a claimed dungeon), `radius` (blocks) |

The prop's own params come first: its marker's, those of a `[[props.<kind>.choice]]` drawn by weight, then the table's.
Unknown keys are kept, so a mod can read its own keys back. A prop stands at the middle of its cells, on their bottom, and its
facing turns it by quarter turns. Spawns are added only on the side that owns creatures: a client joined to a server skips
them. The `loot` of a chest is not used yet: an object has an empty inventory.

## Custom generators

When rules are not enough (a tower of exactly five floors, a maze, a layout that depends on the anchor's height), a mod lays
a structure itself. The structure file stays: its pieces, kinds, caps, terrain and placement apply as before, and only the
growth is replaced. The generator runs once per attempt with a builder. The loader validates what it laid, with the grower's
rules: no overlap, every connector closed, every piece reached, the requirements. An invalid attempt is tried again with the
next attempt's seed, `growth.layout_tries` times in all. After the last one the instance is marked failed and nothing is built.
A layout that goes beyond `growth.reach` is refused.

A generator runs on the zone thread while a zone is generated, or on the caller's thread for `structure_layout`. It must not
call the game. For random numbers it uses the builder's `random`, which gives the same numbers on every build. Never use
`rand()` or `math.random`: they would change the game's zones and differ between runs.

Register a generator from `kyubu_mod_init` or from the script's top level, which both run after the mod's structures are
loaded. Registering again replaces the generator and drops the layouts already made. Pass nil or NULL to give the grower back.

### C

`structure_register(self, "tower", gen, user)` and the `structure_builder_` calls; each is an entry in
[game-api.md](game-api.md#structure_register).

```c
static void KYUBU_CALL tower(KyubuModHandle self, KyubuStructureBuilder* b, void* user) {
    KyubuStructureAttempt at = { sizeof at };
    api->structure_builder_attempt(self, b, &at);
    int32_t base, floor, up, down, top;
    api->structure_builder_piece(self, b, "tower_base", &base);
    api->structure_builder_piece(self, b, "tower_floor", &floor);
    api->structure_builder_place(self, b, base, at.anchor[0] - 2, at.anchor[1] - 2, at.anchor[2], 0, &top);
    api->structure_builder_connector(self, b, base, "up", &up);
    api->structure_builder_connector(self, b, floor, "down", &down);
    for (int i = 0; i < 5; ++i) {
        uint32_t turn;
        api->structure_builder_random(self, b, 4, &turn);
        api->structure_builder_attach(self, b, top, up, floor, down, (int32_t)turn, &top);
        api->structure_builder_connector(self, b, floor, "up", &up);
    }
    api->structure_builder_cap(self, b, top, up, NULL);   /* the roof: growth.cap of the kind */
}
```

### Lua

`kyubu.structure_register(id, fn)` works at every trust level. `fn(b)` gets a builder object whose methods match the C calls.
Indices are the C ones, counted from 0: pass back what the methods return.

| Method | Returns |
|---|---|
| `b:attempt()` | `{x =, y =, z =, attempt =}`: the anchor block and the attempt's number (0 first) |
| `b:random([bound])` | a whole number in [0, bound), or the whole 32 bits without a bound |
| `b:piece(name)`, `b:connector(piece, name)` | an index, or `nil, "not found"` |
| `b:place(piece, x, y, z[, rotation])` | the placed piece's index (rotation in quarter turns, default 0) |
| `b:attach(at, at_conn, piece, conn[, rotation])` | the placed piece's index, or `nil, "the connectors cannot meet"` |
| `b:cap(at, at_conn)` | the cap's index |
| `b:fits(piece, x, y, z[, rotation])` | two booleans: free (no overlap), within (`growth.reach` and `growth.height`) |
| `b:open()` | `{ {placed =, connector =}, ... }`: the connectors that meet no other |
| `b:fill(x0, y0, z0, x1, y1, z1, type, r, g, b)` | `true`: a box with min <= c < max, stamped before the pieces; type 0 carves |
| `b:prop{kind =, pos = {x, y, z}, box =, facing =, params = {key = value}}` | `true`; `box` defaults to 1 each, `facing` to 0 (0 to 5: +x +y -x -y +z -z) |
| `b:fail([reason])` | `true`: marks the attempt failed |

A wrong argument raises, and so does a builder used after its call has returned. A Lua error in the generator is logged and
fails the attempt. If the mod has scripts on both sides, the generator of the side laying the layout runs (the side of
`worldgen.zone`), else the other side's. A hot reload drops the old script's generator, and the new script registers its own.

```lua
kyubu.structure_register("tower", function(b)
  local at = b:attempt()
  local base, floor = b:piece("tower_base"), b:piece("tower_floor")
  local top = b:place(base, at.x - 2, at.y - 2, at.z)
  local up = b:connector(base, "up")
  for _ = 1, 5 do
    top = b:attach(top, up, floor, b:connector(floor, "down"), b:random(4))
    up = b:connector(floor, "up")
  end
  b:cap(top, up)
  b:prop{kind = "torch", pos = {at.x, at.y, at.z + 1}, params = {light = "lantern"}}
end)
```

## Finding instances

- [`structure_find`](game-api.md#structure_find) (`kyubu.game.structure_find(id or nil, x, y, radius)`): the grid instances and
  the claimed dungeons whose anchor lies near a column, nearest first. An anchor whose region is not loaded yet is listed as unchecked.
- [`structure_layout`](game-api.md#structure_layout) (`kyubu.game.structure_layout(id, x, y)`): an instance's layout: its box,
  its pieces with their places and turns, and its prop and fill counts. A failed layout is marked `failed`.
- The event [`structure.built`](events.md) (in Lua `ev.id`, `ev.anchor`, `ev.zone_x`, `ev.zone_y`, `ev.pieces`, `ev.props`,
  `ev.blocks`, `ev.level`): an instance's part was stamped into a zone. It is raised on the zone thread, before `worldgen.zone`. The
  worldgen calls ([game-api.md](game-api.md#worldgen_block_get)) work in it, so a mod can add to its own structure there.

These are game API calls, so in Lua they need `full` trust. `structure_register` and the builder do not.

In the game, the developer mod `mods-dev/teleport` lists and reaches instances: `teleport:tp structures [<mod id>:<id>]` lists
those within 4,096 blocks of the player, and `teleport:tp structure [<mod id>:<id>]` jumps to a random checked one of those, 4
blocks in front of its start piece (the piece's unturned `-y` side), and skips any whose layout failed (it hovers and lands as its
other jumps do). `mods-dev/structure_check_proto` compares an instance's blocks with its layout:
`structure_check_proto:compare [<mod id>:<id>]` logs `structure_check: MATCH` or `MISMATCH` once the instance's zones are
loaded (probe record `structure-demo-0720`).
