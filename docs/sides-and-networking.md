# Sides, channels and multiplayer

Cube World splits into a **client** (rendering, input, UI, sound) and a **server** (the authoritative world simulation). `Cube.exe` contains both and runs the server part in-process for single-player; `Server.exe` is the dedicated server. Kyubu makes that split explicit so a mod written today keeps working when a modded dedicated server exists.

## Logical sides

Every piece of mod code runs on a logical side: `client` or `server`. Which sides exist depends on how the game runs:

| Host mode | Process | Client side | Server side |
|---|---|---|---|
| Start menu and single-player | `Cube.exe` | yes | yes (in-process) |
| Multiplayer client | `Cube.exe` connected to a server | yes | **no** |
| Dedicated server | `Server.exe` | no | yes |

- Scripts: `mod.toml` lists `client`, `server` and `common` scripts; `common` runs once per active side. Lua keeps **one VM per side**, so a common script really runs twice in single-player, with separate state.
- Native mods: `kyubu_mod_init(api, handle, side)` is called once per side the mod declares (`sides = [...]`, and `KyubuModQuery::sides`). Each call gets its own handle; everything registered with a handle belongs to that side.
- Events are side-tagged (see [events.md](events.md)); a server-side handler never runs in a multiplayer client.
- When single-player `Cube.exe` connects to a server, the server side stops: server-side handlers get `lifecycle.world_exit` and no more `sim.tick`. The log says `connected to <addr> (multiplayer: client side only)`.

`api->current_side()` / `kyubu.current_side()` return the side of the running callback. `api->host_info()` / `kyubu.host()` return the process and host mode.

## Side-checked API

Every API function has a side rule, kept in one table (`api.cpp`, exported as `kyubu.api_functions()`). Calling a function from the wrong side fails, even in single-player where both sides share a process:

| Rule | Functions |
|---|---|
| Client only | `register_command`, `imgui_context`, `ui_begin`, `ui_end`, `ui_text`, `ui_button`, `ui_checkbox`, `ui_slider_float`, `ui_input_text`, `ui_same_line`, `ui_separator`, `ui_want_input` |
| Server only | none in API 1.0. Authoritative world and entity functions will be server-only when they are added. |
| Either side | everything else |

A refused call returns `KY_E_SIDE` (UI calls return 0 / false and draw nothing) and logs one warning per mod and function. The test suite checks that every member of `KyubuApi` has a rule and that each client-only function refuses a server-side caller; the `fx_parity` fixture checks the same from Lua in game.

## The server console

`Server.exe` is a console program, and its window takes commands typed into it. A line that names a console command runs on the server's thread, without dev mode, and the answer is printed in the window and logged (`server console: ...`). `help` lists the commands. A word the console does not know is answered with `unknown command`. The game itself reads that window for one thing, a lower-case `q` that ends the server; Kyubu reads the window first and gives the game the lines that are for it, so `q` (and `Q`, which Kyubu turns into `q`) still works.

| Command | Does |
|---|---|
| `config [<mod> [<key> <value>]]` | Mod options and world options, as in the game ([config.md](config.md)). `config ascent difficulty hard` stores the value for the server's world. A world option applies when the world next loads, so the answer ends with "type restart". |
| `kyubu [<key> [<value>]]` | The loader's own `kyubu\config.toml`: `loader.log_level` (in use at once), `loader.dev_mode`, `crash.on_mod_crash`, `server.guard`, `server.allow_shared` (at the next start). Only the line of the key changes; comments stay. Game-only keys are refused on a server. |
| `players` / `kick <number>` / `ban <number>` / `bans` / `unban <number>` | See [kick and ban](#kick-and-ban). |
| `mods` / `mods enable <id>` / `mods disable <id>` | Lists mods, or turns one on or off in `config.toml` (at the next start). |
| `stop` (also `quit`, `exit`, `q`) | Ends the server through the game's own quit, which saves the world. |
| `restart` | Ends the server the same way and starts it again from the same folder with the same command line, in the same window. A mod change or a world option applies from the new start. `KY_E_UNAVAILABLE` ("the server console is off") when the server has no standard input to take over. |

A server started with its input closed or redirected (a service, a script) keeps running; the commands read whatever the input gives, and `kyubu\inbox` still works in dev mode.

## The sandboxed server

`Start Server.cmd` runs `KyubuServer.exe`, which starts `Server.exe` in a Windows sandbox (an AppContainer). A server
that was broken into, or a harmful mod on it, is then held to the server folder. No administrator, account or password is
needed, and no permission changes outside that folder.

| | The sandboxed server |
|---|---|
| Can change | `Save\`, `kyubu\config\`, `kyubu\logs\`, `kyubu\data\`, `kyubu\cache-box\`, `kyubu\tmp\`, and the one file `kyubu\bans.toml` |
| Can only read | everything else in the server folder (program, mods, symbols, `config.toml`, the start file), and Windows' own folders |
| Cannot | read your other files, see your screen or clipboard, type into your windows, connect anywhere, start programs |

It can still damage what it may change (the world, mod settings) and send what it can read to players who are connected.
No sandbox holds against every flaw of Windows itself.

**A file it leaves behind is not sandboxed when you open it.** So each time the server ends, and at the next start, the
launcher goes through the folders above:

- A program, script, shortcut, installer, settings file or disk image gets `.blocked` added to its name, so that opening
  it runs nothing. The launcher names what it renamed: the server is not expected to make such files.
- Every file there is marked as one from the internet (Mark-of-the-Web), so that Windows may warn of what the names miss.

Open nothing in those folders while the server runs: nothing is renamed until it ends. A file inside an archive is not
looked at.

How it fits together:

- The launcher holds the server's port and passes each accepted connection in; the server has no network of its own. It
  opens the port once the server is listening. `--port <number>` changes it, `--local` listens on this PC only, and
  `--router` asks the router to open the port (UPnP) while the server runs, and leaves a forwarding it did not make
  alone (the `serverx` repository). `--state <file>` keeps there what it asked of the router, to take it
  back after a crash. Windows may ask once to let `KyubuServer.exe` through its firewall.
- The launcher shows the server's output and passes on what you type. `kyubu <key> <value>` and `mods enable|disable` it
  applies itself, as the server cannot change `config.toml`; `restart` makes it start the server again.
- A mod on the server can write only in the folders above and has no network. A mod that needs more does not work here.
- `ModManager` changes queued for a server folder are applied only by a start without the launcher.
- After a crash with a mod implicated, `on_mod_crash = "ask"` cannot ask; turn the mod off with `mods disable <id>`.
- The launcher refuses to start when the folder holds a link to somewhere else (junction, symbolic or hard link).
- `KyubuServer.exe --remove` takes back the sandbox's profile and permissions.

`Server.exe` started by itself still works, and says at start that it runs with your own rights.

## The server guard

A Kyubu `Server.exe` checks what clients send before the game acts on it, with or without the sandbox and with no mod
installed. It is on by default. Its limits are set to pass everything a normal game sends, vanilla or Kyubu.

| It refuses | Limit |
|---|---|
| A packet with an unknown id, or a size or value out of range | the connection is dropped and the reason logged |
| A connection that has not finished saying hello | 5 seconds |
| One connection sending too much | more than 5000 packets, 10 MiB or 10 chat lines in 5 seconds |
| One address connecting too much | more than 3 connections at once, or 30 new ones a minute |
| One address that keeps being dropped | 5 drops in 10 minutes: it is refused until they are 10 minutes old |

Kyubu's channel messages count towards the same limits. A connection from the server's own PC (127.x) is not limited per
address. **Players who share a public address** (one home or one network) count as one address, so a fourth of them
cannot join while the guard is on.

At start the server's window and log say one of:

- `server guard: active`
- `server guard: OFF` (turned off in the settings)
- `server guard: NOT ACTIVE: <why>` (a part could not be installed; the server starts, unprotected)

Mods can ask with [`server_guard_active`](game-api.md#server_guard_active). To turn it off, type `kyubu guard false` in
the server's window and then `restart`, or set `guard = false` under `[server]` in `kyubu\config.toml`.

**What it does not do:**

- It does not stop cheating. A client that sends values the game accepts is believed, as in vanilla.
- It checks the packets, not everything the game later does with their values.
- It does not encrypt the connection, and it cannot hold off a flood from many addresses.
- It protects only the server. Nothing here checks what a server sends to your game, so join servers you trust.

## Server password

In the server folder's `kyubu\config.toml`, then `restart`:

```toml
[server]
password = "your words here"
```

Only a client that gives the same password joins, with or without gate mods. The player needs Kyubu and a mod that hands
the password to the game ([`join_password_set`](game-api.md#join_password_set)), such as a server browser. The vanilla
game cannot join. A wrong password and wrong gate mods are refused alike, and the player is not told which it was.

- An address refused 5 times in 10 minutes is shut out until those refusals are 10 minutes old, even with the right
  password and with the guard off. The server's own PC is not exempt: behind a tunnel every player looks like 127.x, and
  then one guesser shuts everyone out for that time.
- A server told to have a password that it cannot enforce or read (not in quotes, or `config.toml` does not parse) lets
  **nobody** in and says so.
- The logs never hold the password.

**It keeps strangers out and no more.** The connection is not encrypted and what a client sends is 32 bits, so anyone who
can watch the traffic can send it again until you change the password. Do not use a password you use anywhere else.

## Kick and ban

Type these in the server's window. Game chat takes none of them, so players cannot use them.

| Command | Does |
|---|---|
| `players` | The joined players, each with a number. |
| `kick <number>` | Disconnects that player. They may join again. |
| `ban <number>` | Bans the player's IP address and ends every connection from it. |
| `bans` | The banned addresses, each with a number. |
| `unban <number>` | Allows a banned address again. The number is the one `bans` shows. |

Bans are kept in `kyubu\bans.toml` and last across restarts. A kicked or banned game is told no reason: it says
"Disconnected." in its chat and keeps running in its world. A ban is by address, so it also shuts out others who share it, and a
player with a new address or a VPN gets around it; a password is the answer to that. If `bans.toml` is there and cannot be
read, nobody can join until you put it right or remove it. Kick and ban work with the guard off.

## Channels

Channels carry mod messages between the sides. A channel is named `<mod id>:<name>` and has at most one handler per side.

```lua
-- server side (scripts/server.lua)
kyubu.channel.register("hello_lua:ping", function(conn, msg)
  kyubu.channel.send("hello_lua:pong", conn, { n = msg.n, from = "server" })
end)

-- client side (scripts/client.lua)
kyubu.channel.register("hello_lua:pong", function(conn, msg) kyubu.info("pong " .. msg.n) end)
kyubu.channel.send("hello_lua:ping", kyubu.channel.SERVER, { n = 1 })
```

```c
/* native */
api->channel_register(self, "demo:echo", KY_SIDE_SERVER, on_echo, NULL);
api->channel_send(self, "demo:echo", KY_CONN_SERVER, bytes, len);
```

| Rule | Detail |
|---|---|
| Directions | Client → server (`KY_CONN_SERVER`); server → one client (its connection id) or all clients (`KY_CONN_ALL_CLIENTS`). Other directions fail with `KY_E_SIDE`. |
| Connection ids | Handlers receive the sender's connection: `KY_CONN_SERVER` (0) on the client, the client's id on the server. In single-player the local client is `KY_CONN_LOCAL_CLIENT` (1). |
| Payload | Bytes, at most 64 KiB (`KY_E_TOO_LARGE` above). The payload is copied at send time. Lua tables are serialised with `kyubu.pack` (nil, booleans, numbers, strings, nested tables). |
| Ordering | Messages on one channel arrive in the order they were sent. |
| Delivery | Never inside `send`. A message is delivered on the receiving side's next update (start of the next frame), exactly as it would be over a network. |
| Threads | `channel_send` is safe from any thread; handlers run on the main thread. |

### Loopback transport

In single-player both sides live in one process. Kyubu's loopback transport queues messages per side and delivers them at the start of the receiver's next update, so code that works in single-player does not depend on synchronous delivery that a real network would not give it.

### Joined games

When `Cube.exe` joins a Kyubu `Server.exe` and a join gate is in force (both have the same gate mods: `gate = true` in `mod.toml`),
a channel message travels as one Kyubu packet on the game's own connection, with the same rules: ordered per channel, at most
64 KiB, delivered at the receiver's next frame or tick. The server sees each joined player as connection id `creature id + 1`
(players are creatures 1 to 10, so 2 to 11); a reply to that id goes to that player only, `KY_CONN_ALL_CLIENTS` to every joined
player. A connection is known from its first send pass after the join (a few ms); before that a send to it returns `KY_E_NOT_FOUND`,
so retry at the next tick. Without a gate mod there is no transport and `channel_send` to the other end returns `KY_E_NO_REMOTE`:
the other end may be vanilla. The server side of a joined `Cube.exe` has no remote end either (`KY_E_NO_REMOTE`).

**A player's own companion.** The game's server sends a player the other creatures only within 200 blocks, and the client drops the rest, so in a vanilla multiplayer game a pet left farther off, or fallen far from where its owner respawns, leaves the owner's HUD. A `Server.exe` with Kyubu always sends a player their own companion, as single-player has it. Any client gets this, a vanilla one too.

## Session manifest

When a world is entered, Kyubu logs a **session manifest**, a JSON summary of what this session's content depends on. `api->session_manifest()` and `kyubu.manifest()` return it:

```json
{
  "build": "cube-0x51D2CE9C",
  "host": "client",
  "loader_api": "1.0",
  "protocol": 1,
  "mods": [
    { "id": "hello_native", "version": "1.0.0", "sides": ["client", "server"], "requires_server": false }
  ],
  "registries": {
    "kyubu:models": "d1ee19c797ad7ffa9c828dc56d3502ddac8f995cd1f0c9c868ded69d70e798e6",
    "kyubu:text": "42f45a06c6bcf85485daf368946345e639c178ac0c65a3f3b2de0a5aa2b70409",
    "kyubu:icons": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
    "kyubu:sounds": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"
  },
  "animations": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"
}
```

Registry hashes are SHA-256 over the frozen entries as sorted `id=number` lines, so two processes with the same hash number every entry the same way. Register the same entries on both sides (registering an identical entry twice is allowed), so that a dedicated server, which only runs server-side code, ends up with the same registries as a client. A future Kyubu server compares manifests during its handshake ([networking-future.md](networking-future.md)).

`animations` is the hash of the animation clips that the enabled mods ship (`assets/animations/*.anim.toml`): SHA-256 over one `id`, `SHA-256 of the file's text` pair of lines per clip, in id order. Clips have string ids only: they have no numbers and are not in `registries` or in a save. The value above is the hash of no clips.

## Playing on vanilla servers

Kyubu never sends anything but the game's own bytes to a server, so a Kyubu client can join any vanilla server. What mods can do there depends on the mod:

| Mod declares | On a vanilla server |
|---|---|
| nothing (cosmetic: textures, models remapped on the client, UI, client scripts) | Works. Channels to the server fail with `KY_E_NO_REMOTE`, because the server has no Kyubu. |
| `requires_server = true` in `mod.toml` (content the server must know about) | Connecting is **blocked**: a message names the mods that need a Kyubu server, and the connection attempt fails. Disable those mods to join. |

A `Server.exe` with Kyubu and no gate mod runs as a vanilla server on the wire: vanilla clients and Kyubu clients with cosmetic mods can join it. With a gate mod it takes only clients with the same gate mods, and channels work both ways ("Joined games" above). The meta port of [networking-future.md](networking-future.md), for mixed servers, is not built.
