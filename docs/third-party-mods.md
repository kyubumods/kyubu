# Third-party mods in the catalog

A mod from somebody else's GitHub repository enters the catalog through `kcat third-party`. The catalog's owner
chooses the repository; authors cannot publish or update anything themselves. How they ask is in
[mod-author-guidelines.md](mod-author-guidelines.md).

## The rules

- **One version is one commit.** It is recorded by its full SHA. The author pushing more commits, moving a tag or
  deleting the repository changes nothing for players: the package is on the catalog, built from the commit that was
  approved.
- **Every update is checked like a first release**, with the diff since the approved commit, and only when the owner
  asks for it.
- **It lives only in the catalog.** No repository, tag or GitHub release of ours is made for it (our own mods have
  those); its source stays in the author's repository.
- **We build it ourselves.** Nothing from the repository is run: no CMake or build script, hook or submodule, and no
  prebuilt DLL is ever shipped.
- **A person approves it**, by typing the mod id and commit.

## Using it

Once, in `tools/kcat/kcat.toml`: `toolchain_bin`, `intake_dir` (a work folder outside every git repository) and
`third_party_sdk` (the released Kyubu tree whose `sdk/include` players run).

Run from the catalog clone (or pass `--catalog`):

```bash
kcat third-party fetch https://github.com/<owner>/<repo> --ref v1.0.0   # check and build; publishes nothing
kcat third-party approve <id> <12 characters of the commit> --publish   # in your own terminal
kcat third-party updates                                                # which approved repositories moved
```

`fetch` options: `--ref` (tag, branch or commit; default the default branch), `--path` (the mod's folder inside the
repository), `--masm-intel` (inline assembly in Intel syntax), `--lib <name>` (an extra library to link). The last
two are remembered for the next version.

`fetch` leaves a folder `<intake_dir>/<owner>__<repo>/<commit>/` with `report.md`, `source/`, `package/` and, for an
update, `changes.diff`. Read the source or the diff, then `approve`. A blocking finding needs
`--accept "<RULE:file>=<reason>"`, once per version; the reasons are recorded publicly.

An update is the same two commands. The author must raise `version` in `mod.toml`. To withdraw a version:
`kcat remove <id> [<version>] --publish`.

## What a repository must hold

- `mod.toml` at the root (or in `--path`), and either `scripts/` or one DLL built from `src/*.c(pp)` alone.
- A licence file (`LICENSE`, `COPYING`). Without one it is a blocking finding: publishing someone's code needs their
  permission.
- Only `mod.toml`, `config.toml`, licence files, `scripts/`, `assets/` and `symbols/` are shipped, plus the built DLL
  and a `SOURCE.txt` naming the repository and commit.

Refused outright, with no way to accept: symlinks and submodules, unsafe file names, programs or bytecode among the
shipped files, invisible direction-changing characters, an `#include` of a file outside the repository and the SDK,
assembler directives that read files, and an id that belongs to our own mods or to another repository.

## What is scanned

| Level | Meaning | Examples |
|---|---|---|
| BLOCK | approval refuses unless accepted with a reason | starting programs, network, loading libraries, other processes, registry, clipboard and credentials, reading process internals, mod management, unusual DLL imports, rewritten history, a changed owner, no licence |
| REVIEW | read that place | file access, patching game memory, inline assembly, threads, web addresses, long byte runs, token pasting, `symbols/` overrides |
| INFO | for the record | imports an empty mod does not have |

C and C++ are scanned as written and again after the preprocessor (macros do not hide a call), the assembly for
file-reading directives, and the built DLL's imports against an empty mod's. Lua is scanned as written.

## What this does not prove

The scan catches careless or obvious misuse. It cannot prove a mod harmless:

- A native mod runs with the full rights of the game and can reach functions by address (the game's own imports
  included) without naming them.
- The import check cannot see a function the compiler's runtime already imports (`LoadLibraryA`, `GetProcAddress`);
  only the source scan does.
- Trying a candidate in the game runs its code on your PC. Do that after reading it.

So read the source. In ModManager the entry's description ends with its GitHub repository, and the index carries the
repository and commit of every version (`source`); `third_party.json` in the catalog records approvals.
