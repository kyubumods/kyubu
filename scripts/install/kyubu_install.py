#!/usr/bin/env python3
"""Kyubu installer for Cube World Alpha (v0.1.1).

    python kyubu_install.py install   <game_dir> [--force] [--no-mod-manager] [--4gb | --no-4gb]
    python kyubu_install.py uninstall <game_dir> [--purge] [--force]
    python kyubu_install.py status    <game_dir>
    python kyubu_install.py server    <game_dir> [<server_dir>]

install   renames zlib1.dll to zlib1_vanilla.dll, copies the Kyubu proxy in as zlib1.dll, adds kyubu/
          (symbol maps, default config) and mods/, then downloads ModManager from the mod catalog into
          mods/mod_manager/: the newest version that fits this loader, its catalog signed with the catalog
          key and its zip checked against the catalog's SHA-256. Without a connection Kyubu is still
          installed and ModManager is skipped with a warning (run the installer again later).
          Running it again upgrades the proxy, the symbol maps and ModManager in place, keeping a player's
          config files. It refuses if Cube.exe/Server.exe or zlib1.dll are not the known v0.1.1 files
          (--force skips the executable check; the loader then runs in passthrough mode on an unknown build).
          Then it offers the 4 GB option (recommended): the 32-bit game may use 2 GB of memory unless its executable
          is marked large-address-aware, which raises that to 4 GB on 64-bit Windows. It sets that one header flag
          in Cube.exe/Server.exe and keeps the originals in kyubu/backup/. --4gb / --no-4gb answer without asking;
          with neither and no console to ask on, the executables are left alone.
uninstall deletes the proxy and renames zlib1_vanilla.dll back to zlib1.dll. kyubu/ and mods/ are
          left in place (they do nothing without the proxy); --purge also deletes kyubu/. Executables the 4 GB
          option changed are put back.

server    makes a separate folder for the dedicated server (Server_setup.cmd runs this): Server.exe, the data files it
          needs and the Kyubu proxy, with its own mods/, kyubu/ and Save/. Nothing is copied from the game folder's
          mods/, kyubu/ or Save/, so the server and the game keep different mods, options and worlds. Without
          <server_dir> it asks, and Enter takes the default (beside the game folder). Running it again on a server
          folder updates the proxy and symbols only.

No other game file is written, renamed or deleted (the executables only by the 4 GB option). The script needs only the Python standard library.
"""
import argparse
import datetime
import hashlib
import io
import json
import os
import re
import shutil
import struct
import sys
import urllib.request
import zipfile

KNOWN_HOSTS = {
    'Cube.exe': '84a7a132a84d4282338e7ea45a1940d32066d64e39cbafed8f2418d5a6dc30bf',     # the 2013-07-20 build
    'Server.exe': '1ffbcbce251e1506a63c9ce18ab0009d5553fcbb9e6202be2bc3a7d870d34fb1',
}
VANILLA_ZLIB = 'e96b397b499d9eaa3f52eaf496ca8941e80c0ad1544879ccadf02bf2c6a1ecfc'
PROXY_MARKER = b'Kyubu crash report'   # string present in every Kyubu proxy build

HERE = os.path.dirname(os.path.abspath(__file__))

# ModManager comes from the mod catalog, not from the release. The catalog's index.json is signed with this key (the
# release key of mods-gameplay/mod_manager/src/keys.h); LOADER_API is KYUBU_API_VERSION of the proxy this release ships.
# KYUBU_INSTALL_CATALOG (a URL or a folder) and KYUBU_INSTALL_CATALOG_KEY (hex) replace the two for tests.
CATALOG_URL = 'https://kyubumods.github.io/catalog/'
CATALOG_KEY = 'e58fd9207ab9e11b754c87850bdb5f239138a485c7b9805444a7fb821572047e'
LOADER_API = (1, 10)
MOD_MANAGER = 'mod_manager'


# What a server folder takes from the game folder. The runtime DLLs and the game's data files are copied as they are;
# zlib1.dll comes from the vanilla file (the installer then puts the proxy in front of it).
SERVER_FILES = ('Server.exe', 'msvcp110.dll', 'msvcr110.dll')
SERVER_DATA = ('data1.db', 'data3.db', 'data4.db', 'db.dat', 'resource1.dat', 'resource2.dat')   # not data2.db (39 MB, the client's)
SERVER_PAYLOAD = ('symbols', 'lua', 'config.default.toml')   # of the release's kyubu/: nothing of a player's own
SERVER_MARKER = os.path.join('kyubu', 'server-folder.json')
SERVER_DEFAULT_NAME = 'Cube World Server'


class InstallError(Exception):
    pass


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


# ---- The 4 GB option ---------------------------------------------------------------------------------------------------
LARGE_ADDRESS_AWARE = 0x0020   # IMAGE_FILE_HEADER.Characteristics


def _pe_header(data):
    """Offset of the PE signature, or None when `data` is not a PE image."""
    if len(data) < 0x40 or data[:2] != b'MZ':
        return None
    pe = struct.unpack_from('<I', data, 0x3c)[0]
    if pe + 24 + 68 > len(data) or data[pe:pe + 4] != b'PE\0\0':
        return None
    return pe


def is_large_address_aware(path):
    with open(path, 'rb') as f:
        data = f.read()
    pe = _pe_header(data)
    return pe is not None and bool(struct.unpack_from('<H', data, pe + 22)[0] & LARGE_ADDRESS_AWARE)


def stock_sha256(path):
    """The file's SHA-256 with the large-address flag and the header checksum (0 in the game's files) cleared, so an
    executable unlocked by this installer or by another 4 GB tool is still recognised."""
    with open(path, 'rb') as f:
        data = bytearray(f.read())
    pe = _pe_header(data)
    if pe is not None:
        flags = struct.unpack_from('<H', data, pe + 22)[0]
        if flags & LARGE_ADDRESS_AWARE:
            struct.pack_into('<H', data, pe + 22, flags & ~LARGE_ADDRESS_AWARE)
            struct.pack_into('<I', data, pe + 24 + 64, 0)
    return hashlib.sha256(data).hexdigest()


def set_large_address_aware(game, name):
    """Sets the flag in game/name, keeping the original in kyubu/backup/."""
    path = os.path.join(game, name)
    backup = os.path.join(game, 'kyubu', 'backup', name)
    os.makedirs(os.path.dirname(backup), exist_ok=True)
    shutil.copy2(path, backup)
    with open(path, 'rb') as f:
        data = bytearray(f.read())
    pe = _pe_header(data)
    struct.pack_into('<H', data, pe + 22, struct.unpack_from('<H', data, pe + 22)[0] | LARGE_ADDRESS_AWARE)
    with open(path + '.new', 'wb') as f:
        f.write(data)
    os.replace(path + '.new', path)


def ask_large_address():
    """The player's answer, or None when there is nobody to ask. Enter means yes."""
    if not (sys.stdin and sys.stdin.isatty()):
        return None
    print()
    print('Recommended: unlock 4 GB of memory for the game.')
    print('The 32-bit game can only use 2 GB; with this it can use 4 GB (on 64-bit Windows), which helps against')
    print('out-of-memory crashes with mods. It changes one flag in the executable; uninstalling puts it back.')
    try:
        answer = input('Unlock 4 GB? [Y/n] ')
    except (EOFError, KeyboardInterrupt):
        return None
    return answer.strip().lower() in ('', 'y', 'yes')


def unlock_4gb(game, choice, log=print):
    """Offers or applies the 4 GB option to the known executables in `game`. choice: True, False, or None to ask."""
    locked = []
    for name in KNOWN_HOSTS:
        path = os.path.join(game, name)
        if not os.path.isfile(path) or stock_sha256(path) != KNOWN_HOSTS[name]:
            continue   # absent, or a build this installer does not know: never written
        if is_large_address_aware(path):
            log(f'4 GB: {name} is already unlocked')
        else:
            locked.append(name)
    if not locked:
        return
    if choice is None:
        choice = ask_large_address()
    if choice is None:
        log('4 GB option not applied; run the installer with --4gb to unlock it (recommended)')
        return
    if not choice:
        log('4 GB option skipped')
        return
    for name in locked:
        try:
            set_large_address_aware(game, name)
        except OSError as e:
            log(f'warning: could not unlock 4 GB for {name} ({e}); close the game and run the installer again')
            continue
        log(f'4 GB: unlocked {name} (the original is kept in kyubu/backup/)')


def restore_executables(game, log=print):
    """Puts back the executables the 4 GB option changed."""
    for name in KNOWN_HOSTS:
        path = os.path.join(game, name)
        backup = os.path.join(game, 'kyubu', 'backup', name)
        if not os.path.isfile(backup):
            continue
        if os.path.isfile(path) and sha256(path) != sha256(backup):
            if not is_large_address_aware(path) or stock_sha256(path) != stock_sha256(backup):
                log(f'warning: {name} was changed by something else and is left as it is; '
                    f'the original is in kyubu/backup/{name}')
                continue
            shutil.copy2(backup, path + '.new')
            os.replace(path + '.new', path)
            log(f'restored the original {name}')
        os.remove(backup)


def is_kyubu_proxy(path):
    with open(path, 'rb') as f:
        return PROXY_MARKER in f.read()


def payload_dir():
    """The folder holding zlib1.dll and kyubu/ to install: the release root (this script's folder)."""
    for d in (HERE, os.path.dirname(HERE), os.path.dirname(os.path.dirname(HERE))):
        if os.path.isfile(os.path.join(d, 'zlib1.dll')) and os.path.isdir(os.path.join(d, 'kyubu')):
            return d
    raise InstallError('cannot find the Kyubu files (zlib1.dll and kyubu/) next to this script')


def state(game):
    """Describes the current install state of a game folder."""
    hosts = {n: sha256(os.path.join(game, n)) for n in KNOWN_HOSTS if os.path.isfile(os.path.join(game, n))}
    zlib = os.path.join(game, 'zlib1.dll')
    van = os.path.join(game, 'zlib1_vanilla.dll')
    s = {
        'hosts': hosts,
        'large_address': {n: is_large_address_aware(os.path.join(game, n)) for n in hosts},
        'zlib1': sha256(zlib) if os.path.isfile(zlib) else None,
        'zlib1_is_proxy': os.path.isfile(zlib) and is_kyubu_proxy(zlib),
        'zlib1_vanilla': sha256(van) if os.path.isfile(van) else None,
    }
    if s['zlib1'] == VANILLA_ZLIB and s['zlib1_vanilla'] is None:
        s['state'] = 'vanilla'
    elif s['zlib1_is_proxy'] and s['zlib1_vanilla'] == VANILLA_ZLIB:
        s['state'] = 'installed'
    else:
        s['state'] = 'unknown'
    return s


def data_hashes(game):
    return {n: sha256(os.path.join(game, n)) for n in sorted(os.listdir(game))
            if n.startswith('data') and n.endswith('.db')}


def copy_tree(src, dst, overwrite, only=None):
    """Copies src into dst. Existing files are replaced only if overwrite(rel_path) is true. With `only`, just the
    entries of src whose first path part is in it are copied."""
    copied = 0
    for root, _, files in os.walk(src):
        rel_root = os.path.relpath(root, src)
        if only is not None and rel_root != '.' and rel_root.split(os.sep)[0] not in only:
            continue
        os.makedirs(os.path.join(dst, rel_root), exist_ok=True)
        for f in files:
            rel = os.path.normpath(os.path.join(rel_root, f))
            if only is not None and rel.split(os.sep)[0] not in only:
                continue
            target = os.path.join(dst, rel)
            if os.path.exists(target) and not overwrite(rel):
                continue
            shutil.copy2(os.path.join(root, f), target)
            copied += 1
    return copied


# ---- Ed25519 signature check (RFC 8032), only what verifying the catalog's index.json needs ----------------------------
_P = 2 ** 255 - 19
_Q = 2 ** 252 + 27742317777372353535851937790883648493
_D = -121665 * pow(121666, _P - 2, _P) % _P
_I = pow(2, (_P - 1) // 4, _P)


def _x_of(y, sign):
    xx = (y * y - 1) * pow(_D * y * y + 1, _P - 2, _P) % _P
    x = pow(xx, (_P + 3) // 8, _P)
    if (x * x - xx) % _P:
        x = x * _I % _P
    if (x * x - xx) % _P:
        return None
    if (x & 1) != sign:
        x = _P - x
    return x


def _add(a, b):
    x1, y1, z1, t1 = a
    x2, y2, z2, t2 = b
    pa, pb = (y1 - x1) * (y2 - x2) % _P, (y1 + x1) * (y2 + x2) % _P
    pc, pd = t1 * 2 * _D * t2 % _P, z1 * 2 * z2 % _P
    e, f, g, h = pb - pa, pd - pc, pd + pc, pb + pa
    return (e * f % _P, g * h % _P, f * g % _P, e * h % _P)


def _mul(s, pt):
    out = (0, 1, 1, 0)
    while s:
        if s & 1:
            out = _add(out, pt)
        pt = _add(pt, pt)
        s >>= 1
    return out


def _decode(b):
    y = int.from_bytes(b, 'little')
    sign, y = y >> 255, y & ((1 << 255) - 1)
    if y >= _P:
        return None
    x = _x_of(y, sign)
    if x is None or (x == 0 and sign):
        return None
    return (x, y, 1, x * y % _P)


_BY = 4 * pow(5, _P - 2, _P) % _P
_B = (_x_of(_BY, 0), _BY, 1, _x_of(_BY, 0) * _BY % _P)


def ed25519_verify(public, message, signature):
    """True when `signature` (64 bytes) is `public`'s (32 bytes) signature of `message`."""
    if len(public) != 32 or len(signature) != 64:
        return False
    a, r = _decode(public), _decode(signature[:32])
    s = int.from_bytes(signature[32:], 'little')
    if a is None or r is None or s >= _Q:
        return False
    h = int.from_bytes(hashlib.sha512(signature[:32] + public + message).digest(), 'little') % _Q
    left, right = _mul(s, _B), _add(r, _mul(h, a))
    return (left[0] * right[2] - right[0] * left[2]) % _P == 0 and (left[1] * right[2] - right[1] * left[2]) % _P == 0


# ---- ModManager from the catalog -----------------------------------------------------------------------------------------
def _version(text):
    """(major, minor, patch) of a release version, None for a pre-release or anything else."""
    m = re.fullmatch(r'(\d+)\.(\d+)\.(\d+)', text or '')
    return tuple(int(g) for g in m.groups()) if m else None


def fits_loader(req, api=LOADER_API):
    """Whether a catalog `kyubu` requirement ("^1.2", "^1.2.3" or "*") admits the loader API `api` (major, minor)."""
    if req in ('*', ''):
        return True
    m = re.fullmatch(r'\^(\d+)(?:\.(\d+))?(?:\.(\d+))?', req or '')
    if not m:
        return False
    major, minor = int(m.group(1)), int(m.group(2) or 0)
    return api[0] == major and api[1] >= minor


def _fetch(base, rel):
    if re.match(r'https?://', base):
        req = urllib.request.Request(base.rstrip('/') + '/' + rel, headers={'User-Agent': 'kyubu-installer'})
        with urllib.request.urlopen(req, timeout=60) as r:
            return r.read()
    with open(os.path.join(base, *rel.split('/')), 'rb') as f:
        return f.read()


def installed_version(folder):
    """The version in folder/mod.toml, or None."""
    try:
        text = open(os.path.join(folder, 'mod.toml'), encoding='utf-8').read()
    except OSError:
        return None
    m = re.search(r'(?m)^version\s*=\s*"([^"]*)"', text)
    return m.group(1) if m else None


def install_mod_manager(game, log=print, catalog=None, key=None):
    """Puts the newest catalog ModManager that fits LOADER_API into game/mods/mod_manager. Raises InstallError."""
    catalog = catalog or os.environ.get('KYUBU_INSTALL_CATALOG') or CATALOG_URL
    key = bytes.fromhex(key or os.environ.get('KYUBU_INSTALL_CATALOG_KEY') or CATALOG_KEY)
    try:
        index, sig = _fetch(catalog, 'index.json'), _fetch(catalog, 'index.json.sig')
    except Exception as e:   # no connection, a proxy, a missing file: say why and go on without it
        raise InstallError(f'cannot read the mod catalog at {catalog} ({e})')
    if not ed25519_verify(key, index, sig):
        raise InstallError('the mod catalog is not signed with the Kyubu catalog key')
    mods = [m for m in json.loads(index.decode('utf-8')).get('mods', []) if m.get('id') == MOD_MANAGER]
    fit = [v for m in mods for v in m.get('versions', []) if _version(v.get('version')) and fits_loader(v.get('kyubu'))]
    if not fit:
        raise InstallError(f'the mod catalog has no ModManager for loader API {LOADER_API[0]}.{LOADER_API[1]}')
    best = max(fit, key=lambda v: _version(v['version']))
    dst = os.path.join(game, 'mods', MOD_MANAGER)
    have = installed_version(dst)
    if have == best['version'] and os.path.isdir(os.path.join(dst, 'bin')):
        log(f'ModManager {have} is up to date')
        return have
    try:
        data = _fetch(catalog, best['url'])
    except Exception as e:
        raise InstallError(f'cannot download ModManager {best["version"]} ({e})')
    if hashlib.sha256(data).hexdigest() != best.get('sha256'):
        raise InstallError(f'the ModManager {best["version"]} download does not match the catalog (sha256)')
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        names = [n for n in z.namelist() if not n.endswith('/')]
        for n in names:
            parts = n.replace('\\', '/').split('/')
            if n.startswith('/') or '..' in parts or ':' in n:
                raise InstallError(f'the ModManager zip holds an unsafe path: {n}')
        tmp = dst + '.new'
        if os.path.isdir(tmp):
            shutil.rmtree(tmp)
        for n in names:
            out = os.path.join(tmp, *n.split('/'))
            os.makedirs(os.path.dirname(out), exist_ok=True)
            with open(out, 'wb') as f:
                f.write(z.read(n))
    if os.path.isdir(dst):
        shutil.rmtree(dst)
    os.replace(tmp, dst)
    log(f'installed ModManager {best["version"]} into mods/{MOD_MANAGER}/' + (f' (was {have})' if have else ''))
    return best['version']


def install_helpers(game, log=print):
    """Puts the installer scripts in <game>/kyubu/install/ and Server_setup.cmd beside Server.exe, so a player who
    finds Server.exe also finds the way to make a separate server folder. Skipped for what a release folder lacks."""
    if not os.path.isfile(os.path.join(game, 'Server.exe')):
        return
    keep = os.path.join(game, 'kyubu', 'install')
    os.makedirs(keep, exist_ok=True)
    for name in ('kyubu_install.py', 'kyubu_install.ps1', SERVER_LAUNCHER):
        if os.path.isfile(os.path.join(HERE, name)) and os.path.abspath(HERE) != os.path.abspath(keep):
            shutil.copy2(os.path.join(HERE, name), os.path.join(keep, name))
    setup = os.path.join(HERE, 'Server_setup.cmd')
    if os.path.isfile(setup):
        shutil.copy2(setup, os.path.join(game, 'Server_setup.cmd'))
        log('added Server_setup.cmd: run it to make a separate folder for a dedicated server')


def install(game, force=False, log=print, mod_manager=True, large_address=None, server_folder=False):
    src = payload_dir()
    s = state(game)
    if not s['hosts']:
        raise InstallError(f'{game} contains neither Cube.exe nor Server.exe')
    for name, h in s['hosts'].items():
        if h != KNOWN_HOSTS[name] and stock_sha256(os.path.join(game, name)) != KNOWN_HOSTS[name]:
            msg = f'{name} is not the Cube World Alpha v0.1.1 file Kyubu supports (sha256 {h[:16]}...)'
            if not force:
                raise InstallError(msg + '; use --force to install anyway (Kyubu will stay inactive on that build)')
            log('warning: ' + msg)

    zlib = os.path.join(game, 'zlib1.dll')
    van = os.path.join(game, 'zlib1_vanilla.dll')
    if s['state'] == 'vanilla':
        backup = os.path.join(game, 'kyubu', 'backup')
        os.makedirs(backup, exist_ok=True)
        shutil.copy2(zlib, os.path.join(backup, 'zlib1.dll'))
        os.replace(zlib, van)
        log('renamed zlib1.dll -> zlib1_vanilla.dll (a copy is kept in kyubu/backup/)')
    elif s['state'] == 'installed':
        log('Kyubu is already installed; upgrading')
    else:
        raise InstallError('zlib1.dll is neither the original Cube World file nor a Kyubu proxy '
                           '(another tool may have replaced it); restore the original zlib1.dll first')

    shutil.copy2(os.path.join(src, 'zlib1.dll'), zlib)
    log('installed the Kyubu proxy as zlib1.dll')
    # Symbol maps and Lua modules shipped by the release always win; user files (config, logs, mod data) are kept.
    n = copy_tree(os.path.join(src, 'kyubu'), os.path.join(game, 'kyubu'),
                  overwrite=lambda rel: rel.split(os.sep)[0] in ('symbols', 'lua'),
                  only=SERVER_PAYLOAD if server_folder else None)
    cfg = os.path.join(game, 'kyubu', 'config.toml')
    if not os.path.exists(cfg) and os.path.exists(os.path.join(game, 'kyubu', 'config.default.toml')):
        shutil.copy2(os.path.join(game, 'kyubu', 'config.default.toml'), cfg)
    os.makedirs(os.path.join(game, 'mods'), exist_ok=True)
    log(f'copied {n} file(s) into kyubu/, created mods/')
    missing = None
    if mod_manager:
        try:
            install_mod_manager(game, log)
        except InstallError as e:
            missing = str(e)

    if not server_folder:
        unlock_4gb(game, large_address, log)

    after = state(game)
    if after['state'] != 'installed':
        raise InstallError('verification failed after install: ' + json.dumps(after))
    with open(os.path.join(game, 'kyubu', 'install.json'), 'w', encoding='utf-8') as f:
        json.dump({'installed_at': datetime.datetime.now().isoformat(timespec='seconds'),
                   'proxy_sha256': after['zlib1'], 'zlib1_vanilla_sha256': after['zlib1_vanilla'],
                   'hosts': after['hosts']}, f, indent=2)
    if server_folder:
        log('Kyubu installed in the server folder.')
    else:
        install_helpers(game, log)
        log('Kyubu installed. Start Cube.exe as usual; hold Shift while it starts for safe mode.')
        if os.path.isfile(os.path.join(game, 'Server.exe')):
            log('To host a server, do not start Server.exe from this folder: run Server_setup.cmd, which makes a '
                'separate server folder with its own mods and settings.')
    if missing:
        log(f'warning: ModManager was not installed: {missing}. Kyubu works without it; run the installer again '
            'when online to add it.')


SERVER_LAUNCHER = 'KyubuServer.exe'   # runs Server.exe in a sandbox; beside these scripts in a release
START_SERVER_CMD = '@echo off\r\ncd /d "%~dp0"\r\n.\\KyubuServer.exe\r\npause\r\n'
START_SERVER_PLAIN_CMD = '@echo off\r\ncd /d "%~dp0"\r\nServer.exe\r\npause\r\n'   # without the launcher

SERVER_README = """Your Kyubu server folder
========================

This folder is a separate copy of the Cube World server. Its mods, settings and worlds are its own: nothing here is
shared with the game you play.

Start the server:  double-click "Start Server.cmd".
Stop the server:   type stop (or q) and press Enter in its window. Closing the window stops it too.
Commands:          type them in the server window and press Enter. help lists them. The useful ones:
                     config <mod> <key> <value>   a mod's option or a world option, e.g. config ascent difficulty hard
                                                  (a world option applies when the world next loads: type restart)
                     kyubu <key> <value>          Kyubu's own settings, e.g. kyubu log_level debug
                     mods enable <id>             turn a mod on or off (disable <id>); applies after restart
                     restart                      stop the server and start it again

Players:   players lists who is joined; kick <number> disconnects one; ban <number> bans their address;
           bans lists the bans and unban <number> lifts one.
Password:  to let in only players who know it, write password = "..." under [server] in kyubu\\config.toml and type
           restart. They need Kyubu and a mod that enters it. It keeps strangers out and no more.
Guard:     the server checks what clients send and drops harmful connections (kyubu guard false turns it off).
           No more than 3 players behind one public address can be connected while it is on.

Mods:      put the mods the server should run in the "mods" folder (zip files or folders), then start the server.
           A mod that changes the rules (such as Ascent) must be installed in your game as well, in the same version.
Settings:  kyubu\\config.toml is the loader's file; kyubu\\config\\<mod>.toml holds each mod's options.
World:     the world's seed is the number in server.cfg. The world is kept in Save\\.
Log:       kyubu\\logs\\latest.log

Sandbox:   "Start Server.cmd" runs the server in a Windows sandbox (KyubuServer.exe). The server, and every mod in it,
           can change only this folder's world, settings and logs. It cannot read your other files, see your screen or
           connect out. Starting Server.exe yourself runs it with your own rights: the server says so.
           When it stops, files it left that opening could run are renamed to end in .blocked, and files are marked as
           from the internet. Open nothing in Save or kyubu while it runs.
           KyubuServer.exe holds the port: the first time, Windows may ask to let it through the firewall.
           To have it ask your router to open the port (UPnP), add --router after KyubuServer.exe in
           "Start Server.cmd"; otherwise forward TCP port 12345 yourself.
           KyubuServer.exe --remove takes back the permissions it gave the sandbox on this folder.
Update Kyubu here: run Server_setup.cmd in your game folder again and give it this folder. Your mods, settings and
worlds are not touched.
"""


def is_server_folder(folder):
    return os.path.isfile(os.path.join(folder, SERVER_MARKER))


def default_server_dir(game):
    return os.path.join(os.path.dirname(os.path.abspath(game)), SERVER_DEFAULT_NAME)


def ask_server_dir(game):
    """The player's folder for the server, or None when there is nobody to ask. Enter takes the default."""
    default = default_server_dir(game)
    if not (sys.stdin and sys.stdin.isatty()):
        return None
    print()
    print('Where should the server live? Enter a folder, or press Enter for:')
    print('  ' + default)
    try:
        answer = input('> ').strip().strip('"')
    except (EOFError, KeyboardInterrupt):
        return None
    return os.path.abspath(answer) if answer else default


def source_zlib(game):
    """The vanilla zlib1.dll of a game folder, whether or not Kyubu is installed there."""
    s = state(game)
    if s['state'] == 'vanilla':
        return os.path.join(game, 'zlib1.dll')
    if s['state'] == 'installed':
        return os.path.join(game, 'zlib1_vanilla.dll')
    raise InstallError('zlib1.dll in the game folder is neither the original file nor a Kyubu proxy; restore it first')


def write_start_files(dest, updating, log):
    """The launcher, "Start Server.cmd" and the folder's README. On an update a Start Server.cmd the operator changed
    stays as it is."""
    launcher = os.path.join(HERE, SERVER_LAUNCHER)
    if os.path.isfile(launcher):
        shutil.copy2(launcher, os.path.join(dest, SERVER_LAUNCHER))
    sandboxed = os.path.isfile(os.path.join(dest, SERVER_LAUNCHER))
    start = os.path.join(dest, 'Start Server.cmd')
    old = None
    if os.path.isfile(start):
        with open(start, 'rb') as f:
            old = f.read().decode('latin-1')
    if old is None or (old == START_SERVER_PLAIN_CMD and sandboxed):
        with open(start, 'w', encoding='ascii', newline='') as f:
            f.write(START_SERVER_CMD if sandboxed else START_SERVER_PLAIN_CMD)
        if updating:
            log('"Start Server.cmd" now starts the server in the sandbox')
    elif sandboxed and SERVER_LAUNCHER not in old:
        log('"Start Server.cmd" was changed here and is kept: run KyubuServer.exe instead of Server.exe to sandbox the server')
    with open(os.path.join(dest, 'README-SERVER.txt'), 'w', encoding='ascii', newline='') as f:
        f.write(SERVER_README.replace('\n', '\r\n'))


def install_server(game, dest=None, force=False, log=print):
    """Makes (or updates) a server folder `dest` from the game folder `game`. Returns dest."""
    game = os.path.abspath(game)
    dest = os.path.abspath(dest) if dest else (ask_server_dir(game) or default_server_dir(game))
    if os.path.normcase(dest) == os.path.normcase(game):
        raise InstallError('the server folder must be another folder than the game folder')
    exe = os.path.join(game, 'Server.exe')
    zipped = os.path.join(game, 'Server.zip')
    if not os.path.isfile(exe) and not os.path.isfile(zipped):
        raise InstallError(f'{game} has no Server.exe; this is not a Cube World Alpha folder with the dedicated server')
    updating = is_server_folder(dest)
    if os.path.exists(dest) and not updating and os.listdir(dest):
        raise InstallError(f'{dest} already holds files and is not a Kyubu server folder; choose an empty or new folder')
    os.makedirs(dest, exist_ok=True)
    if updating:
        log(f'{dest} is a server folder: updating the Kyubu proxy and symbols; mods, settings and worlds stay')
    else:
        log(f'making the server folder {dest}')
        if os.path.isfile(exe):
            shutil.copy2(exe, os.path.join(dest, 'Server.exe'))
        else:
            with zipfile.ZipFile(zipped) as z:
                name = next((n for n in z.namelist() if n.replace('\\', '/').split('/')[-1] == 'Server.exe'), None)
                if name is None:
                    raise InstallError('Server.zip has no Server.exe')
                with open(os.path.join(dest, 'Server.exe'), 'wb') as f:
                    f.write(z.read(name))
        for name in SERVER_FILES[1:] + SERVER_DATA:
            if os.path.isfile(os.path.join(game, name)):
                shutil.copy2(os.path.join(game, name), os.path.join(dest, name))
            elif name in SERVER_FILES:
                raise InstallError(f'{name} is missing from {game}')
        shutil.copy2(source_zlib(game), os.path.join(dest, 'zlib1.dll'))
        os.makedirs(os.path.join(dest, 'Save'), exist_ok=True)
    install(dest, force=force, log=log, mod_manager=False, large_address=False, server_folder=True)
    with open(os.path.join(dest, 'kyubu', 'server-folder.json'), 'w', encoding='utf-8') as f:
        json.dump({'role': 'server', 'made_by': 'Server_setup', 'from': game}, f, indent=2)
    write_start_files(dest, updating, log)
    log('')
    log(f'Your server folder is ready: {dest}')
    log('Put the server\'s mods in its "mods" folder, then run "Start Server.cmd". README-SERVER.txt there explains the rest.')
    return dest


def uninstall(game, purge=False, force=False, log=print):
    s = state(game)
    zlib = os.path.join(game, 'zlib1.dll')
    van = os.path.join(game, 'zlib1_vanilla.dll')
    if s['state'] == 'vanilla':
        log('Kyubu is not installed (zlib1.dll is the original file)')
    elif s['state'] == 'installed' or (force and s['zlib1_vanilla'] is not None):
        if s['state'] != 'installed':
            log('warning: forcing uninstall of a folder in an unknown state')
        os.remove(zlib)
        os.replace(van, zlib)
        log('removed the proxy and renamed zlib1_vanilla.dll -> zlib1.dll')
    else:
        backup = os.path.join(game, 'kyubu', 'backup', 'zlib1.dll')
        hint = f' A copy of the original is in {backup}.' if os.path.exists(backup) else ''
        raise InstallError('cannot uninstall: zlib1.dll / zlib1_vanilla.dll are not in the state Kyubu left them.' + hint)
    restore_executables(game, log)
    if purge and os.path.isdir(os.path.join(game, 'kyubu')):
        shutil.rmtree(os.path.join(game, 'kyubu'))
        log('deleted kyubu/ (mods/ was kept)')
    after = state(game)
    if after['state'] != 'vanilla':
        raise InstallError('verification failed after uninstall: ' + json.dumps(after))
    log('Cube World is back to vanilla.')


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest='cmd', required=True)
    for name in ('install', 'uninstall', 'status', 'server'):
        sp = sub.add_parser(name)
        sp.add_argument('game_dir')
        if name == 'server':
            sp.add_argument('server_dir', nargs='?', help='the new server folder (asked for when left out)')
        if name != 'status':
            sp.add_argument('--force', action='store_true')
        if name == 'install':
            sp.add_argument('--no-mod-manager', action='store_true', help='do not download ModManager from the catalog')
            g = sp.add_mutually_exclusive_group()
            g.add_argument('--4gb', dest='large_address', action='store_const', const=True,
                           help='unlock 4 GB of memory for the game without asking (recommended)')
            g.add_argument('--no-4gb', dest='large_address', action='store_const', const=False,
                           help='leave the executables as they are, without asking')
        if name == 'uninstall':
            sp.add_argument('--purge', action='store_true', help='also delete kyubu/ (logs, config, mod data)')
    a = p.parse_args(argv)
    game = os.path.abspath(a.game_dir)
    try:
        if a.cmd == 'install':
            install(game, a.force, mod_manager=not a.no_mod_manager, large_address=a.large_address)
        elif a.cmd == 'server':
            install_server(game, a.server_dir, a.force)
        elif a.cmd == 'uninstall':
            uninstall(game, a.purge, a.force)
        else:
            s = state(game)
            print(json.dumps(s, indent=2))
    except InstallError as e:
        print('error: ' + str(e), file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
