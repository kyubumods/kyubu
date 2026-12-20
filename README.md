# Kyubu

A mod loader for **Cube World Alpha**. It replaces the game's `zlib1.dll` with a proxy that forwards zlib to the original and loads mods: asset packs, Lua scripts (LuaJIT) and native C/C++ DLLs.

## What it does

- **Mods in game:** the installer adds ModManager, which puts a Mods row on the title menu to switch, configure and install mods from the signed [catalog](https://kyubumods.github.io/catalog/).
- **Assets:** replaces and adds models, sounds, icons and text.
- **Game calls and events:** creatures, combat, abilities, items, progression, world generation, structures, interface and drawing.
- **Hooks:** game functions, imports, virtual methods and single instructions through verified symbol maps, with conflict detection.
- **Content:** mod content keeps its ids in each save, and mods can add their own world settings.
- **Multiplayer:** mods run on `Server.exe` too, in a server folder of its own with a console, and a server can require the same mods of every player.
- **Safety:** a faulting mod is disabled while the game keeps running, a crash names the mod responsible, and safe mode starts without mods.
- **For development:** console commands, Dear ImGui windows, hot reload and a diagnostics panel.

## Install

Download the release zip and follow [docs/install.md](docs/install.md). The installer offers to let the game use 4 GB of memory instead of 2, and uninstalling restores the game byte-for-byte.

## For mod authors

Start at [docs/README.md](docs/README.md), then copy a project from `sdk/templates/`. To build Kyubu itself, see [docs/building.md](docs/building.md) and [tests/README.md](tests/README.md). Every game function and field Kyubu uses is listed in `mapping/`, with the check that confirmed it ([docs/game/](docs/game/README.md)).

## Requirements

Cube World Alpha v0.1.1, the 2013-07-20 build (`Cube.exe`, `Server.exe`). The game is not included.

## Licences

Kyubu is released under the MIT licence ([LICENSE](LICENSE)); it covers the loader, the SDK, the tools and the mods in this repository. Third-party components keep their licences, included in `third_party/*/`: MinHook (BSD-2), LuaJIT (MIT), Dear ImGui (MIT), toml++ (MIT), nlohmann/json (MIT), miniz (MIT), Monocypher (BSD-2 or CC0), miniupnpc (BSD-3), doctest (MIT). Cube World is © Picroma; Kyubu ships none of its files.
