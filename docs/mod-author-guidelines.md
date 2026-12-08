# Guidelines for mod authors

What a mod needs to be listed in the Kyubu catalog. You do not need any of this to write a mod or to share it
yourself: anyone can put a folder or zip in `mods\`.

How to make a mod: [mods.md](mods.md), then [lua.md](lua.md), [native-api.md](native-api.md) or [assets.md](assets.md).
How the catalog checks it: [third-party-mods.md](third-party-mods.md).

## Getting listed

1. Put the mod in a public GitHub repository.
2. Open an issue on <https://github.com/kyubumods/catalog> with the repository, the tag or commit, and a sentence on
   what the mod does.
3. The catalog's owner checks the source, builds it and decides. Listing is not guaranteed.

For an update, raise `version` in `mod.toml` and open a new issue naming the new tag or commit. Nothing updates by
itself: players keep the approved version until the next one is approved.

To have your mod removed, open an issue from the account that owns the repository.

## Repository

- `mod.toml` at the root, or in one folder that you name in the request.
- A licence file (`LICENSE` or `COPYING`) that allows others to build and redistribute the mod.
- Either Lua in `scripts/`, or one DLL built from `src/*.c` / `src/*.cpp`. Asset folders may go with either.
- Only `mod.toml`, `config.toml`, licence files, `scripts/`, `assets/` and `symbols/` are shipped, plus the DLL we
  build. A file the mod needs at run time must be in one of these.
- No submodules, symlinks, prebuilt programs or Lua bytecode among the shipped files.
- Your CMake or build scripts are not run. The DLL must build from `src/` against the released Kyubu SDK. Say in the
  request if you need inline assembly in Intel syntax or an extra library.

## What you may ship

- Your own work, or work whose licence allows redistribution. Credit it in the repository.
- **No game files.** No `Cube.exe` or `Server.exe`, no extracted or lightly edited game models, sounds or text, no
  decompiler output. Load or replace the game's assets at run time instead.
- No code copied from another mod or project against its licence.
- Nothing hateful or sexually explicit, and no advertising.

## Behaviour

- No network connections of your own, no starting programs, no loading other libraries, no registry, clipboard or
  credential access, and no reading of other processes. Talk to the server through [channels](sides-and-networking.md).
- Write only to `kyubu\data\<id>\`.
- No managing of other mods (`manage_mods`).
- No hidden behaviour: no obfuscated code, and nothing the description does not lead a player to expect.
- Use the [game API](game-api.md) before raw hooks or patches. A mod that patches memory is read more closely.
- A Lua mod that needs no FFI, hooks or game API should set `trust = "restricted"`.
- Do not patch the game's version sites; use `gate = true`.

## `mod.toml`

| Key | Expectation |
|---|---|
| `id` | Yours and specific. It cannot be one of Kyubu's own mods or another repository's, and it should never change. |
| `version` | [Semantic versioning](https://semver.org). Every release raises it. |
| `kyubu` | The oldest loader API that has everything you call, for example `^1.4`. |
| `sides` | Only the sides the mod has code or content for. |
| `description` | What the player will see change, in plain words. |
| `dependencies`, `incompatible` | Declare every mod you need or cannot run beside. |

## Saves and multiplayer

- `gate = true` if server and clients must run the same version of the mod. `requires_server = true` if it cannot work
  on a vanilla server.
- Register the same registry entries on both sides.
- Say in the README what happens to a world or character when the mod is removed.
- Test what you declare: single-player, and a dedicated server if `sides` names the server.

## README

Say what the mod does, which loader version it needs, its options, and its known problems.
