# The mod catalog

ModManager (the `mod_manager` repository) installs mods and modpacks from a signed catalog. This page is for mod
authors and for whoever publishes a catalog: the format, signing, `tools/kcat`, and how ModManager uses them. The
loader side of installing and changing mods is [mods.md](mods.md#managing-mods).

## Mod authors

### Options forms

ModManager builds a form from your `config.toml`, in declaration order. Optional fields shape it:

- `label`: the name shown (at most 40 characters). Without it the key is shown in words (`ring_alpha` is "Ring alpha").
- `group`: the heading the option is listed under.
- `restart = true`: you read the option only at start. The value is saved at once and the form says "Takes effect at
  the next start".

Handle `config.changed`, or mark the option `restart = true`. Controls: `bool` is an ON/OFF picker, bounded `int` and
`float` are sliders (Ctrl+click types a value), a `string` with `choices` is a picker, other `string`s are text
fields. See [config.md](config.md). A mod that uses `label`, `group` or `restart` needs `kyubu = "^1.2"`.

### Getting into the catalog

The catalog holds only mods the owner has reviewed. You cannot publish to it yourself: send your package to the
owner. Anyone can still put a mod in `mods\` by hand; it loads and shows as Unverified.

## The catalog

The catalog is static files on any HTTPS host (the default one is served by GitHub Pages):

```
<catalog_url>/
  index.json            every mod, every version, every pack
  index.json.sig        Ed25519 signature of the exact bytes of index.json
  mods/<id>/<id>-<version>.zip
```

The private key stays in `%USERPROFILE%\.kyubu\catalog.key`, never in a repository or on the server. The public key is
compiled into ModManager (`src/keys.h` in its source). ModManager offers nothing from an index whose signature does
not hold. When the catalog is out of reach it uses its last good copy, and checks that copy's signature again.

ModManager's option `catalog_url` is the address of the catalog folder (the one holding `index.json` and
`index.json.sig`). It defaults to `https://kyubumods.github.io/catalog/` (the catalog named Penchev, repository
`kyubumods/catalog`). A `file:///` address reads from disk. Whatever the address, only the compiled-in keys are
trusted.

## Publishing: `tools/kcat`

`kcat` works on a local clone of the catalog (`--catalog <folder>`, default the current folder):

| Command | Does |
|---|---|
| `kcat keygen` | Makes the key pair and prints the public key for `keys.h`. |
| `kcat build <mod folder> [--out DIR]` | Packs one mod from its source folder into the folder `kcat add` takes (default `dist/<id>-<version>/`): builds a native mod with ninja and strips the DLL, checks a Lua bundle is current, and copies only `mod.toml`, `config.toml`, `scripts`, `assets`, `data`, `symbols`. Needs `tools/kcat/kcat.toml` (`build_dir`, `toolchain_bin`; not in git) for native mods. |
| `kcat add <folder or zip> [--changes TEXT]` | The review step: checks `mod.toml` and `config.toml` and that no game files are inside, shows the manifest, trust, every DLL and script and the options, and asks before it adds the version. |
| `kcat remove <id> [<version>] [--publish]` | Withdraws a version or a mod. Refuses a version a pack pins, and names the pack. |
| `kcat pack <pack.toml> [--publish]` | Adds or updates a pack. Every mod needs one exact version; kcat adds the dependencies and checks the versions exist and fit. |
| `kcat release <mod folder> [--bump patch\|minor\|major] [--changes TEXT] [--no-push]` | The one publish command for your own mods. Needs the mod's git repository clean and (to push) `gh` signed in. It bumps `mod.toml`, builds, refuses a DLL that holds the test public key, adds the version with no prompt, signs, verifies, then commits and pushes the catalog, tags `v<version>` in the mod's repository and creates its GitHub release. The version being replaced is first kept in a branch named after it (`1.0.0`) in the mod's repository. A commit message is the version number alone; the GitHub release is titled with it and has no description, so the `--changes` text shows only in ModManager. Any failure before the commit puts the catalog and `mod.toml` back. A published version is never changed: an existing version stops it. `mod_manager` also runs the command list `mod_manager_tests` from `kcat.toml` first. |
| `kcat tag <mod folder>` | The mod-repository half of `release`, to retry when `gh` or the push failed after the catalog was published. |
| `kcat name <text>` | Sets the catalog's display name (shown in ModManager). Run `kcat sign` after. |
| `kcat verify [--keys-h FILE]` | `kcat check` against the real public keys read from `mod_manager/src/keys.h` (the test-key block is ignored): what players' ModManager trusts. Fails while `keys.h` has no real key. |
| `kcat hook [--keys-h FILE]` | Installs a git `pre-commit` hook in the catalog clone that runs `kcat verify`, so a forgotten `kcat sign` cannot be committed. Bypass with `git commit --no-verify`. |
| `kcat sign` | Writes `index.json.sig`. Run it after every change to the index. |
| `kcat check [--pubkey HEX]` | Re-hashes every zip, checks the signature, URLs and every pack. Run it before every upload. |

A pack file:

```toml
id = "unleashed_starter"
name = "Unleashed Starter"
version = "1.0.0"
kyubu = "^1.2"
mods = { skills_unleashed = "0.4.0", emtweaks = "1.3.0" }
reset_unlisted = true
```

Upload is `git push` of the catalog folder. Tests: `tests/tools/test_kcat.py`.

**Publishing the source too.** When a mod is developed in one tree and published from its own public repository, a
`[source]` table in `tools/kcat/kcat.toml` (kept out of git) tells `kcat release` where that repository is. The mod
is then built from the development tree, and after the catalog is signed and verified `kcat` runs `sync` (it copies
the mod's source into the repository), refuses any file `tools/check_public_files.py` rejects, commits the change,
pushes the old version's branch and the catalog, and tags and releases in the source repository. The source repository
must be clean before the release and still hold the old version: the branch is made at its `HEAD`. Any failure before
the catalog push puts it back, with the catalog and `mod.toml`.

```toml
[source]
repo = "D:/work/mods/{id}"                         # a git clone with an `origin` on GitHub
sync = ["python", "D:/work/sync_mod.py", "{id}"]   # {id}, {version} and {repo} are filled in
[source.repos]                                     # a mod whose source is in another repository
mod_manager = "D:/work/kyubu"
[source.tags]                                      # its tag there, when v<version> would clash
mod_manager = "mod_manager-v{version}"
```

The package hash (what ModManager's Verified mark compares) is the SHA-256 of a zip, or of a sorted listing of a
folder (path with `/`, size and SHA-256 of each file). `kcat` and the loader use the same rule.

## ModManager's files

| Path | Holds |
|---|---|
| `kyubu\pending.toml` | The queued changes (plain TOML; delete it to drop them). |
| `kyubu\staging\` | Downloads waiting for Apply. Emptied at boot of anything the pending file does not name. |
| `kyubu\backup\` | Replaced and deleted packages, and the loader's `last-apply.toml`. Emptied at the next start that has no pending changes. |
| `kyubu\data\mod_manager\` | The last good `index.json`, its signature and ETag; `profiles\`; `last-apply.txt` (what Undo last apply queues); `by-hand.txt` (the mods put into `mods\` by hand). |
| `kyubu\config\mod_manager.toml` | ModManager's options. |

If ModManager cannot find a game symbol, it logs which and does not draw the MODS row; the title screen stays as the
game made it. If it cannot make the page from the game's widgets, the row opens nothing and the log says so. In safe
mode the pending file is not applied.

## Building ModManager

A release build of ModManager is configured with `-DKYUBU_RELEASE=ON -DKYUBU_MM_TEST_KEY=OFF`; a release configure with
the test key on stops. `kcat release` and `scripts/package.py` also refuse any DLL that contains the test public key.
ModManager's source has its own repository (`mod_manager`). The planner (`plan.cpp`) and the other parts that make no
game calls have unit tests beside it.
