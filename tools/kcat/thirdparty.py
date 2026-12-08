"""kcat third-party: publish a mod from somebody else's GitHub repository (docs/third-party-mods.md).

The rules this file keeps:
  * a version is one commit, named by its full SHA; nothing follows a branch;
  * nothing from the repository is ever run: no build script of theirs, no hook, no submodule, no prebuilt binary.
    The files are read out of the git objects and compiled with our own command line;
  * every version, first or later, is scanned again and needs the owner's typed approval.

The scan finds what is easy to find. It does not prove a mod harmless: the source still has to be read.
"""
import argparse
import datetime
import difflib
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tomllib

import kcat
from kcat import KcatError

RECORD = 'third_party.json'          # in the catalog clone, public: where each third-party version came from
URL_RE = re.compile(r'^https://github\.com/([A-Za-z0-9][A-Za-z0-9-]{0,38})/([A-Za-z0-9._-]{1,100}?)(?:\.git)?/?$')
MAX_FILES, MAX_BYTES = 2000, 64 * 1024 * 1024
SOURCE_EXT = ('.c', '.cc', '.cpp', '.cxx', '.h', '.hh', '.hpp', '.hxx', '.inc', '.inl', '.ipp', '.tpp')
UNIT_EXT = ('.c', '.cc', '.cpp', '.cxx')
ASSET_EXT = ('.png', '.jpg', '.jpeg', '.bmp', '.tga', '.dds', '.wav', '.ogg', '.cub', '.toml', '.json', '.txt', '.md',
             '.csv', '.ttf', '.otf', '.lua', '.kbin',
             # data of a mod's own formats (AdventureMod); a program is refused by its first bytes whatever its name
             '.mob', '.biom', '.item', '.haendler', '.rez', '.zmod', '.cfg', '.skill', '.pak', '.alt')
PLACEHOLDER_AUTHORS = {'', 'you', 'me', 'author', 'your name'}
LICENCE_RE = re.compile(r'^(licen[sc]e|copying|unlicense)([.-].*)?$', re.I)
NORMAL_DLLS = {'kernel32.dll', 'msvcrt.dll', 'user32.dll', 'gdi32.dll'}

# ------------------------------------------------------------------ rules
# BLOCK: approval refuses it unless the owner accepts it by name with a reason. REVIEW: read that place.
BLOCK, REVIEW, INFO = 'BLOCK', 'REVIEW', 'INFO'

CODE_RULES = [
    ('PROCESS', BLOCK, 'starts a program',
     r'\b(CreateProcess\w*|WinExec|ShellExecute\w*|_?w?system|_w?popen|popen|_w?exec[lv]p?e?|_w?spawn[lv]p?e?|'
     r'CreateRemoteThread\w*|Nt(Create|Open)(Process|Thread)\w*)\s*\('),
    ('NETWORK', BLOCK, 'talks to the network',
     r'\b(WinHttp\w+|Internet(Open|Connect|ReadFile)\w*|Http(Open|Send)\w+|URLDownload\w+|URLOpen\w+|WSA[A-Z]\w+|'
     r'getaddrinfo|gethostbyname|socket|DnsQuery\w*)\s*\(|<\s*(winsock2?|ws2tcpip|winhttp|wininet|urlmon)\.h\s*>'),
    ('DYNLOAD', BLOCK, 'loads code or looks functions up at run time',
     r'\b(LoadLibrary\w*|LoadPackagedLibrary|GetProcAddress|Ldr(LoadDll|GetProcedureAddress)\w*)\b'),
    ('INJECT', BLOCK, 'reaches into another process or installs a system hook',
     r'\b(WriteProcessMemory|ReadProcessMemory|OpenProcess|VirtualAllocEx|VirtualProtectEx|SetWindowsHookEx\w*|'
     r'QueueUserAPC|SetThreadContext|AdjustTokenPrivileges)\b'),
    ('SYSTEM', BLOCK, 'registry, services, user folders, clipboard or stored credentials',
     r'\b(Reg(Open|Create|Set|Delete|Query)\w*(Key|Value)\w*|CreateService\w*|OpenSCManager\w*|SHGet(Known)?FolderPath\w*|'
     r'SHGetSpecialFolderPath\w*|GetClipboardData|SetClipboardData|OpenClipboard|CryptUnprotectData|CredRead\w*|'
     r'CredEnumerate\w*)\b'),
    ('PEB', BLOCK, 'reads process internals (a way to call functions without importing them)',
     r'\b(__readfsdword|NtCurrentTeb|_PEB|PPEB|PEB_LDR_DATA|IMAGE_EXPORT_DIRECTORY|IMAGE_IMPORT_DESCRIPTOR)\b|\bfs\s*:'),
    ('MANAGE', BLOCK, "uses the loader's mod-management calls", r'\b(manage_[a-z_]+|KyubuManage\w*)\b'),
    ('LINKPRAGMA', BLOCK, 'asks the linker for a library', r'#\s*pragma\s+comment\s*\('),
    ('FILES', REVIEW, 'reads, writes or deletes files',
     r'\b(_?w?fopen(_s)?|fstream|ifstream|ofstream|CreateFile\w*|DeleteFile\w*|MoveFile\w*|CopyFile\w*|'
     r'FindFirstFile\w*|remove|rename|unlink|filesystem)\b'),
    ('MEMORY', REVIEW, 'changes game memory or page protection',
     r'\b(VirtualProtect|VirtualAlloc|patch_bytes|mem_write|write_jmp|rva_to_addr|FlushInstructionCache)\b'),
    ('ASM', REVIEW, 'inline assembly', r'\b(asm|__asm__|__asm)\b'),
    ('THREAD', REVIEW, 'starts a thread', r'\b(CreateThread|_beginthread(ex)?|std::j?thread|std::async)\b'),
    ('ENV', REVIEW, 'reads the environment or finds other modules',
     r'\b(getenv|_wgetenv|GetEnvironmentVariable\w*|GetModuleHandle\w*|GetModuleFileName\w*|GetUserName\w*|'
     r'GetComputerName\w*|IsDebuggerPresent)\b'),
    ('INPUT', REVIEW, 'reads keys or sends input',
     r'\b(GetAsyncKeyState|GetKeyState|GetKeyboardState|SendInput|keybd_event|mouse_event)\b'),
    ('STARTUP', REVIEW, 'code that runs before the mod is loaded properly',
     r'\bDllMain\b|__attribute__\s*\(\(\s*(constructor|section)|\.CRT\$'),
    ('PASTE', REVIEW, 'builds names with macros', r'\w\s*##\s*\w'),
    ('BLOB', REVIEW, 'a long run of raw bytes', r'(0x[0-9A-Fa-f]{1,2}\s*,\s*){64}|(\\x[0-9A-Fa-f]{2}){32}'),
]
STRING_RULES = [
    ('URL', REVIEW, 'a web address in a string', r'\b(https?|ftp|wss?)://|\b(\d{1,3}\.){3}\d{1,3}\b'),
    ('PATH', REVIEW, 'a system path or program name in a string',
     r'^[A-Za-z]:[\\/]|%[A-Za-z]+%|\\\\\\\\|\.(exe|bat|cmd|ps1|vbs|scr|lnk)\b|(AppData|System32|Startup)\b'),
]
LUA_RULES = [
    ('PROCESS', BLOCK, 'starts a program', r'\bos\s*\.\s*execute\b|\bio\s*\.\s*popen\b'),
    ('DYNLOAD', BLOCK, 'native code from Lua', r'\bffi\b|package\s*\.\s*loadlib|\bpackage\s*\.\s*cpath'),
    ('MANAGE', BLOCK, 'mod-management calls', r'\bkyubu\s*\.\s*manage'),
    ('EVAL', REVIEW, 'runs text or files as code', r'\b(loadstring|load|dofile|loadfile|setfenv|getfenv)\s*[\(\'"]|\bdebug\s*\.'),
    ('FILES', REVIEW, 'files or environment', r'\bio\s*\.\s*\w+|\bos\s*\.\s*(remove|rename|getenv|tmpname)\b'),
    ('URL', REVIEW, 'a web address', r'\b(https?|ftp|wss?)://'),
]
BAD_IMPORTS = re.compile(
    r'^(CreateProcess\w*|WinExec|ShellExecute\w*|_?w?system|_w?popen|_w?exec\w+|_w?spawn\w+|CreateRemoteThread\w*|'
    r'LoadLibrary\w*|GetProcAddress|WriteProcessMemory|ReadProcessMemory|OpenProcess|VirtualAllocEx|SetWindowsHookEx\w*|'
    r'Reg\w+(Key|Value)\w*|WinHttp\w+|Internet\w+|URLDownload\w+|WSA\w+|socket|connect|CryptUnprotectData|'
    r'GetClipboardData|SetClipboardData)$')
BIDI = re.compile('[\u202a-\u202e\u2066-\u2069]')
ASM_BAD = re.compile(r'(?:^|;)[ \t]*\.(incbin|include|macro|irpc?|altmacro)\b', re.M)


class Findings:
    def __init__(self):
        self.items = {}

    def add(self, rule, level, where, why, line=0, text=''):
        key = '%s:%s' % (rule, where)
        f = self.items.setdefault(key, {'key': key, 'rule': rule, 'level': level, 'file': where, 'why': why, 'hits': []})
        hit = [line, text.strip()[:160]]
        if hit[1] and hit not in f['hits'] and len(f['hits']) < 12:
            f['hits'].append(hit)

    def sorted(self):
        order = {BLOCK: 0, REVIEW: 1, INFO: 2}
        return sorted(self.items.values(), key=lambda f: (order[f['level']], f['key']))


# ------------------------------------------------------------------ source scan
def split_code(text):
    """(code, strings) of C/C++ source: comments gone, line splices joined, newlines kept. `code` has empty string
    literals; `strings` is [(line, literal)]. #include "x" lines stay whole."""
    text = re.sub(r'\\\r?\n', '', text.replace('??/', '\\'))
    token = re.compile(r'//[^\n]*|/\*.*?\*/|R"([^()\\ \n]{0,16})\((.*?)\)\1"|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'', re.S)
    code, strings, at = [], [], 0
    for m in token.finditer(text):
        code.append(text[at:m.start()])
        at = m.end()
        s = m.group(0)
        if s.startswith('/'):
            code.append('\n' * s.count('\n') or ' ')
        elif s.startswith("'"):
            code.append(s)
        else:
            lit = m.group(2) if s.startswith('R') else s[1:-1]
            strings.append((text.count('\n', 0, m.start()) + 1, lit))
            code.append('""' + '\n' * s.count('\n'))
    code.append(text[at:])
    return ''.join(code), strings


def _grep(found, rules, text, where, suffix=''):
    for rule, level, why, pattern in rules:
        for m in re.finditer(pattern, text):
            line = text.count('\n', 0, m.start()) + 1
            start = text.rfind('\n', 0, m.start()) + 1
            end = text.find('\n', m.start())
            found.add(rule, level, where, why + suffix, line, text[start:end if end >= 0 else len(text)])


def scan_c(found, where, text):
    code, strings = split_code(text)
    _grep(found, CODE_RULES, code, where)
    # asm strings and #include lines live in literals
    for line, lit in strings:
        for rule, level, why, pattern in STRING_RULES:
            if re.search(pattern, lit, re.I) and lit.lower() not in ('cube.exe', 'server.exe'):
                found.add(rule, level, where, why, line, lit)
        if re.search(r'\.(incbin|include|byte)\b', lit):
            found.add('ASMDATA', BLOCK, where, 'assembler directive that puts data or files into the program', line, lit)
        if re.search(r'\bfs\s*:', lit):
            found.add('PEB', BLOCK, where, 'assembly reading process internals', line, lit)
    for m in re.finditer(r'(?m)^[ \t]*#[ \t]*include[ \t]*"([^"\n]*)"', text):
        if re.match(r'^([A-Za-z]:|[\\/])', m.group(1)):
            found.add('INCLUDE', BLOCK, where, 'includes a file by absolute path', text.count('\n', 0, m.start()) + 1, m.group(0))
    if re.search(r'(?m)^[ \t]*#[ \t]*embed\b', code):
        found.add('ASMDATA', BLOCK, where, '#embed puts a file into the program')


def read_text(path, where):
    data = open(path, 'rb').read()
    try:
        text = data.decode('utf-8-sig')
    except UnicodeDecodeError:
        text = data.decode('latin-1')
    if '\0' in text:
        raise KcatError('%s: a source file with NUL bytes' % where)
    if BIDI.search(text):
        raise KcatError('%s holds bidirectional control characters (code that reads differently from how it compiles)' % where)
    return text


# ------------------------------------------------------------------ git
def parse_url(url):
    m = URL_RE.match(url)
    if not m or m.group(2) in ('.', '..'):
        raise KcatError('only https://github.com/<owner>/<repo> is accepted, not %r' % url)
    return m.group(1), m.group(2)


def git(args, cwd=None, binary=False, check=True):
    """git with no system or user configuration, no hooks and no prompts."""
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith('GIT_')}
    env.update(GIT_CONFIG_NOSYSTEM='1', GIT_CONFIG_GLOBAL=os.devnull, GIT_TERMINAL_PROMPT='0', GIT_NO_REPLACE_OBJECTS='1')
    cmd = ['git', '-c', 'core.hooksPath=' + os.devnull, '-c', 'core.fsmonitor=false', '-c', 'transfer.fsckObjects=true'] + args
    r = subprocess.run(cmd, cwd=cwd, env=env, capture_output=True)
    if check and r.returncode != 0:
        raise KcatError('git %s failed:\n%s' % (args[0], r.stderr.decode('utf-8', 'replace').strip()[-800:]))
    out = r.stdout if binary else r.stdout.decode('utf-8', 'replace').strip()
    return out if check else (r.returncode, out)


def fetch_commit(bare, source, ref):
    """Brings the repository's objects into our own bare repository; returns the full SHA of `ref`."""
    if ref.startswith('-') or not re.match(r'^[A-Za-z0-9._/-]{1,200}$', ref):
        raise KcatError('bad ref %r' % ref)
    if not os.path.isdir(bare):
        os.makedirs(bare)
        git(['init', '--bare', '-q', bare])
    git(['fetch', '-q', '--no-tags', '--no-recurse-submodules', source,
         '+HEAD:refs/intake/HEAD', '+refs/heads/*:refs/intake/heads/*', '+refs/tags/*:refs/intake/tags/*'], bare)
    names = [ref] if re.match(r'^[0-9a-f]{40}$', ref) else \
        ['refs/intake/HEAD'] if ref == 'HEAD' else ['refs/intake/tags/' + ref, 'refs/intake/heads/' + ref]
    for name in names:
        code, sha = git(['rev-parse', '-q', '--verify', name + '^{commit}'], bare, check=False)
        if code == 0:
            return sha
    raise KcatError('%s has no tag, branch or commit %r' % (source, ref))


def extract(bare, sha, subdir, dest):
    """Writes the files of commit `sha` (below `subdir`) into `dest` straight from the git objects."""
    listing = git(['ls-tree', '-r', '-z', '-l', '--full-tree', sha], bare, binary=True)
    prefix = subdir.strip('/') + '/' if subdir.strip('/') else ''
    files, seen, total = [], set(), 0
    for entry in listing.split(b'\0'):
        if not entry:
            continue
        meta, raw = entry.split(b'\t', 1)
        mode, kind, obj, size = meta.split()
        path = raw.decode('utf-8', 'replace')
        if not path.startswith(prefix):
            continue
        rel = path[len(prefix):]
        parts = rel.split('/')
        if kind != b'blob' or mode not in (b'100644', b'100755'):
            raise KcatError('%s is a symlink or a submodule; neither is accepted' % path)
        if any(p in ('', '.', '..') or p.lower() == '.git' or p.endswith(('.', ' ')) or re.search(r'[<>:"\\|?*\x00-\x1f]', p)
               or re.match(r'(?i)^(con|prn|aux|nul|com\d|lpt\d)(\..*)?$', p) for p in parts):
            raise KcatError('unsafe file name in the repository: %r' % path)
        if rel.lower() in seen:
            raise KcatError('two files differ only in letter case: %r' % path)
        seen.add(rel.lower())
        total += int(size)
        files.append((rel, obj.decode()))
        if len(files) > MAX_FILES or total > MAX_BYTES:
            raise KcatError('the repository is too large for a mod (%d files, %d bytes so far)' % (len(files), total))
    if not files:
        raise KcatError('no files under %r in %s' % (subdir, sha))
    for rel, obj in files:
        out = os.path.join(dest, *rel.split('/'))
        os.makedirs(os.path.dirname(out), exist_ok=True)
        with open(out, 'wb') as f:
            f.write(git(['cat-file', 'blob', obj], bare, binary=True))
    return sorted(r for r, _ in files)


def owner_id(owner, repo):
    """GitHub's number for the owner, to notice a repository or account that changed hands. None without gh."""
    try:
        r = subprocess.run(['gh', 'api', 'repos/%s/%s' % (owner, repo), '--jq', '.owner.id'], capture_output=True, text=True,
                           timeout=30)
    except (OSError, subprocess.SubprocessError):
        return None
    return int(r.stdout) if r.returncode == 0 and r.stdout.strip().isdigit() else None


# ------------------------------------------------------------------ record
def load_record(cat):
    path = os.path.join(cat.folder, RECORD)
    if not os.path.exists(path):
        return {}
    with open(path, encoding='utf-8') as f:
        return json.load(f)


def save_record(cat, rec):
    with open(os.path.join(cat.folder, RECORD), 'w', encoding='utf-8', newline='\n') as f:
        json.dump(rec, f, indent=2, sort_keys=True, ensure_ascii=False)
        f.write('\n')


def latest(entry):
    return max(entry['versions'], key=lambda v: kcat.Version.parse(v).key())


# ------------------------------------------------------------------ build
class Toolchain:
    def __init__(self, toolchain_bin, sdk_root):
        exe = '.exe' if os.name == 'nt' else ''
        self.bin = toolchain_bin
        self.gxx = os.path.join(toolchain_bin, 'i686-w64-mingw32-g++' + exe)
        if not os.path.isfile(self.gxx):
            self.gxx = os.path.join(toolchain_bin, 'g++' + exe)
        self.strip = os.path.join(toolchain_bin, 'strip' + exe)
        self.objdump = os.path.join(toolchain_bin, 'objdump' + exe)
        self.sdk = os.path.join(sdk_root, 'sdk', 'include')
        self.extra = [os.path.join(sdk_root, 'third_party', n) for n in ('json', 'toml')]
        if not os.path.isfile(self.gxx) or not os.path.isfile(os.path.join(self.sdk, 'kyubu_api.h')):
            raise KcatError('no compiler in %s or no SDK in %s (tools/kcat/kcat.toml)' % (toolchain_bin, sdk_root))
        self.env = {k: v for k, v in os.environ.items()
                    if k.upper() not in ('CPATH', 'C_INCLUDE_PATH', 'CPLUS_INCLUDE_PATH', 'LIBRARY_PATH', 'GCC_EXEC_PREFIX')}
        self.env['PATH'] = toolchain_bin + os.pathsep + self.env.get('PATH', '')

    def api_version(self):
        text = open(os.path.join(self.sdk, 'kyubu_api.h'), encoding='utf-8').read()
        return '.'.join(re.search(r'#define KYUBU_API_VERSION_%s (\d+)' % n, text).group(1) for n in ('MAJOR', 'MINOR'))

    def run(self, cmd, cwd):
        r = subprocess.run(cmd, cwd=cwd, env=self.env, capture_output=True, text=True, errors='replace', timeout=600)
        if r.returncode != 0:
            raise KcatError('%s failed:\n%s' % (os.path.basename(cmd[0]), (r.stdout + r.stderr).strip()[-3000:]))
        return r.stdout

    def flags(self, src_root, masm_intel):
        # The flags of cmake/kyubu_mod.cmake. -x is chosen per file by its extension.
        f = ['-O2', '-DNDEBUG', '-msse2', '-mfpmath=sse', '-I', self.sdk, '-I', src_root]
        for d in self.extra:
            f += ['-I', d]
        f += ['-I', os.path.join(src_root, 'src')]     # headers written relative to src/; searched last
        return f + (['-masm=intel'] if masm_intel else [])

    def builtin_dirs(self):
        return [os.path.dirname(os.path.dirname(os.path.abspath(self.gxx)))]

    def imports(self, dll):
        out, found, current = self.run([self.objdump, '-p', dll], os.path.dirname(dll)), set(), None
        for line in out.splitlines():
            m = re.match(r'\s*DLL Name: (\S+)', line)
            if m:
                current = m.group(1).lower()
                found.add((current, ''))
                continue
            m = re.match(r'\s+[0-9a-f]+\s+(?:<none>\s+)?\d+\s+(\S+)\s*$', line)
            if m and current:
                found.add((current, m.group(1)))
            elif current and not line.strip():
                current = None
        return found

    def link(self, units, src_root, work, out, masm_intel, libs=()):
        objs = []
        for i, unit in enumerate(units):
            obj = os.path.join(work, '%d.o' % i)
            std = ['-std=c++20'] if not unit.endswith('.c') else []
            self.run([self.gxx] + std + self.flags(src_root, masm_intel) + ['-c', unit, '-o', obj], work)
            objs.append(obj)
        os.makedirs(os.path.dirname(out), exist_ok=True)
        self.run([self.gxx, '-shared', '-static', '-static-libgcc', '-static-libstdc++', '-o', out] + objs
                 + ['-l' + x for x in libs], work)
        self.run([self.strip, out], work)

    def baseline(self, work):
        """The imports of an empty mod: what the runtime brings by itself."""
        os.makedirs(work, exist_ok=True)
        src = os.path.join(work, 'empty.cpp')
        with open(src, 'w') as f:
            f.write('#include "kyubu.hpp"\nstruct M { explicit M(kyubu::Mod&) {} };\nKYUBU_MOD("empty", KY_SIDE_CLIENT, M)\n')
        dll = os.path.join(work, 'empty.dll')
        self.link([src], work, work, dll, False)
        return self.imports(dll)


def check_unit(tc, found, unit, src_root, work, masm_intel):
    """What the compiler really sees: files pulled in from elsewhere, code hidden behind macros, assembler tricks."""
    std = ['-std=c++20'] if not unit.endswith('.c') else []
    flags = std + tc.flags(src_root, masm_intel)
    rel = os.path.relpath(unit, src_root).replace(os.sep, '/')

    def real(p):
        return os.path.normcase(os.path.realpath(p))
    allowed = [real(d) + os.sep for d in [src_root, tc.sdk] + tc.extra + tc.builtin_dirs()]
    pre = tc.run([tc.gxx] + flags + ['-E', unit], work)
    own, current, line = {}, None, 0
    for text in pre.splitlines():
        m = re.match(r'^# (\d+) "((?:\\.|[^"\\])*)"', text)
        if m:
            name = m.group(2).replace('\\\\', '\\')
            line = int(m.group(1))
            current = None
            if name.startswith('<'):
                continue
            full = real(os.path.join(work, name))
            if not any(full.startswith(a) for a in allowed):
                raise KcatError('%s pulls in a file from outside the repository and the SDK: %s' % (rel, name))
            if full.startswith(real(src_root) + os.sep):
                current = os.path.relpath(full, real(src_root)).replace(os.sep, '/')
            continue
        if current:
            own.setdefault(current, []).append(text)
        line += 1
    for name, lines in own.items():
        if not name.lower().endswith(SOURCE_EXT) or name.lower().startswith('tests/'):
            found.add('HIDDEN', BLOCK, name, 'compiled code in a file that is not read as source (wrong extension, or under tests/)')
        code, _ = split_code('\n'.join(lines))
        for rule, level, why, pattern in CODE_RULES:
            m = re.search(pattern, code) if level == BLOCK else None
            if m and not any(f['rule'] == rule and f['file'].lower() == name.lower() for f in found.items.values()):
                found.add(rule, level, name, why + ' (visible only after macro expansion)', 0, m.group(0))
    asm = os.path.join(work, 'unit.s')
    tc.run([tc.gxx] + flags + ['-S', unit, '-o', asm], work)
    m = ASM_BAD.search(open(asm, encoding='utf-8', errors='replace').read())
    if m:
        raise KcatError('%s: the assembly uses .%s (it can pull a file of this PC into the mod)' % (rel, m.group(1)))


def build_native(tc, found, src_root, work, out_dll, masm_intel, libs):
    units = []
    for root, _, files in os.walk(os.path.join(src_root, 'src')):
        units += [os.path.join(root, n) for n in files if n.lower().endswith(UNIT_EXT)]
    if not units:
        raise KcatError('no C or C++ file under src/: the pipeline compiles src/ and nothing else')
    units.sort()
    base = tc.baseline(os.path.join(work, 'baseline'))
    for unit in units:
        check_unit(tc, found, unit, src_root, work, masm_intel)
    try:
        tc.link(units, src_root, work, out_dll, masm_intel, libs)
    except KcatError as e:
        hint = '' if masm_intel else '\n(inline assembly in Intel syntax needs --masm-intel)'
        raise KcatError('%s%s' % (e, hint))
    where = os.path.basename(out_dll)
    have = tc.imports(out_dll)
    for dll, name in sorted(have - base):
        if not name:
            if dll not in NORMAL_DLLS and not dll.startswith('api-ms-win-crt-'):   # the compiler's C runtime
                found.add('DLLIMPORT', BLOCK, where, 'links against a library mods do not normally need', 0, dll)
        elif BAD_IMPORTS.match(name):
            found.add('IMPORT', BLOCK, where, 'the built DLL imports a dangerous function', 0, '%s!%s' % (dll, name))
        else:
            found.add('IMPORTS', INFO, where, 'imports beyond an empty mod', 0, '%s!%s' % (dll, name))


# ------------------------------------------------------------------ fetch
def diff_trees(old, new):
    def listing(root):
        return {os.path.relpath(os.path.join(r, n), root).replace(os.sep, '/') for r, _, fs in os.walk(root) for n in fs}
    out = []
    a, b = listing(old), listing(new)
    for rel in sorted(a | b):
        da = open(os.path.join(old, rel), 'rb').read() if rel in a else b''
        db = open(os.path.join(new, rel), 'rb').read() if rel in b else b''
        if da == db and rel in a and rel in b:
            continue
        if b'\0' in da or b'\0' in db:
            out.append('Binary file %s changed (%d -> %d bytes)\n' % (rel, len(da), len(db)))
            continue
        lines = difflib.unified_diff(da.decode('utf-8', 'replace').splitlines(), db.decode('utf-8', 'replace').splitlines(),
                                     'a/' + rel if rel in a else '/dev/null', 'b/' + rel if rel in b else '/dev/null',
                                     lineterm='')
        out.append('\n'.join(lines) + '\n')
    return ''.join(out)


def report_text(c):
    L = ['# %s %s (third party)' % (c['id'], c['version']), '',
         '- Repository: %s%s' % (c['repo'], '  folder `%s`' % c['path'] if c['path'] else ''),
         '- Commit: `%s`' % c['commit'],
         '- Replaces: %s' % ('%s (commit `%s`)' % (c['previous'], c['previous_commit']) if c['previous'] else 'nothing, first release'),
         '- Built against SDK API %s; the mod asks for kyubu %s' % (c['sdk'], c['kyubu']),
         '- Package hash: `%s`' % c['package_hash'], '']
    counts = {lvl: sum(1 for f in c['findings'] if f['level'] == lvl) for lvl in (BLOCK, REVIEW, INFO)}
    L += ['## Findings: %d blocking, %d to read, %d notes' % (counts[BLOCK], counts[REVIEW], counts[INFO]), '']
    for f in c['findings']:
        L.append('### %s `%s`: %s' % (f['level'], f['key'], f['why']))
        L += ['    %s%s' % ('%d: ' % n if n else '', t.replace('`', "'")) for n, t in f['hits']]
        L.append('')
    L += ['## Files to read (%d)' % len(c['sources']), ''] + ['- %s (%d lines)' % tuple(s) for s in c['sources']]
    L += ['', '## Not shipped (in the repository, left out of the package)', '']
    L += ['- %s' % p for p in c['ignored']] or ['- nothing']
    L += ['', 'This scan finds what is easy to find. It does not prove the mod harmless: a native mod runs with the full '
              'rights of the game. Read the source (or the diff) before approving.', '']
    return '\n'.join(L)


def fetch(cat, intake, url, ref='HEAD', path='', toolchain_bin=None, sdk_root=None, masm_intel=None, libs=None,
          source=None, say=print):
    """Gets one commit, checks it, builds it. Publishes nothing. Returns the candidate folder.
    `source` replaces the address git reads from (tests and offline dry runs only; the command line has no option)."""
    owner, name = parse_url(url)
    url = 'https://github.com/%s/%s' % (owner, name)
    rec = load_record(cat)
    known = next((i for i, e in rec.items() if e['repo'].lower() == url.lower() and e['path'] == path), None)
    key = '%s__%s' % (owner.lower(), name.lower()) + ('__' + re.sub(r'\W', '_', path) if path else '')
    home = os.path.join(intake, key)
    bare = os.path.join(home, 'repo.git')
    sha = fetch_commit(bare, source or url, ref)
    cand = os.path.join(home, sha[:12])
    if os.path.exists(cand):
        shutil.rmtree(cand, onerror=_force_remove)
    src = os.path.join(cand, 'source')
    files = extract(bare, sha, path, src)
    found = Findings()

    if 'mod.toml' not in files:
        raise KcatError('no mod.toml at %s of the repository' % (path or 'the root'))
    try:
        man = tomllib.loads(read_text(os.path.join(src, 'mod.toml'), 'mod.toml'))
    except tomllib.TOMLDecodeError as e:
        raise KcatError('mod.toml: %s' % e)
    kcat.check_manifest(man)
    mid, ver = man['id'], man['version']

    # ownership of the id: an author must never replace our mod, or another author's
    if known and known != mid:
        raise KcatError('this repository published %s before and now calls itself %s' % (known, mid))
    entry = rec.get(mid)
    if entry and (entry['repo'].lower() != url.lower() or entry['path'] != path):
        raise KcatError('%s belongs to %s; %s cannot publish it' % (mid, entry['repo'], url))
    if not entry and kcat.find_mod(cat.load(), mid):
        raise KcatError('the catalog already has a mod %s that did not come from this repository' % mid)
    previous = latest(entry) if entry else None
    prev = entry['versions'][previous] if entry else None
    if masm_intel is None:
        masm_intel = prev['masm_intel'] if prev else False
    if libs is None:
        libs = prev['libs'] if prev else []
    if any(not re.match(r'^[A-Za-z0-9_]+$', x) for x in libs):
        raise KcatError('bad library name in %r' % libs)

    oid = owner_id(owner, name) if not source else None
    if entry:
        if ver == previous or kcat.Version.parse(ver).key() <= kcat.Version.parse(previous).key():
            raise KcatError('%s %s is not newer than the approved %s; the author must raise `version` in mod.toml' % (mid, ver, previous))
        if git(['merge-base', '--is-ancestor', prev['commit'], sha], bare, check=False)[0] != 0:
            found.add('HISTORY', BLOCK, 'repository', 'history was rewritten: the approved commit is not part of this one')
        if entry.get('owner_id') and oid and oid != entry['owner_id']:
            found.add('OWNER', BLOCK, 'repository', 'the GitHub owner changed since the last approval')

    # licence
    licences = [f for f in files if '/' not in f and LICENCE_RE.match(f)]
    if not licences:
        found.add('LICENCE', BLOCK, 'repository', "no licence file: publishing our build needs the author's permission "
                  '(accept with the reason: where they gave it)')

    if man.get('manage_mods'):
        found.add('MANAGE', BLOCK, 'mod.toml', 'asks to manage other mods (manage_mods)')
    natives = {rel for side, rel in (man.get('native') or {}).items() if side in ('client', 'server', 'common')}
    if len(natives) > 1:
        raise KcatError('mod.toml names several DLLs (%s); the pipeline builds one' % ', '.join(sorted(natives)))
    dll_rel = next(iter(natives)) if natives else None
    if dll_rel and not re.match(r'^bin/[A-Za-z0-9_]+\.dll$', dll_rel):
        raise KcatError('the DLL must be bin/<name>.dll, not %r' % dll_rel)
    if natives and man.get('trust') == 'restricted':
        raise KcatError('a native mod cannot be restricted')
    scripts = [f for f in files if f.startswith('scripts/')]
    if scripts and man.get('trust', 'full') == 'full':
        found.add('TRUST', REVIEW, 'mod.toml', 'Lua scripts run with full trust (not sandboxed)')

    # what goes into the package, and what is scanned
    shipped, ignored, sources = [], [], []
    for rel in files:
        top = rel.split('/')[0]
        low = rel.lower()
        ships = rel in ('mod.toml', 'config.toml') or rel in licences or top in ('scripts', 'assets', 'symbols')
        full = os.path.join(src, *rel.split('/'))
        if ships:
            with open(full, 'rb') as f:
                head = f.read(4)
            if rel not in licences and rel not in ('mod.toml', 'config.toml') and not low.endswith(ASSET_EXT):
                raise KcatError('%s: this kind of file is not shipped (allowed: %s)' % (rel, ' '.join(ASSET_EXT)))
            if head[:2] == b'MZ' or head[:3] == b'\x1bLJ' or head[:4] == b'\x1bLua':
                raise KcatError('%s is a compiled program or bytecode; only sources are accepted' % rel)
            shipped.append(rel)
        elif top == 'tests' or not low.endswith(SOURCE_EXT):
            ignored.append(rel)
        if low.endswith('.lua') and ships:
            text = read_text(full, rel)
            _grep(found, LUA_RULES, text, rel)
            sources.append([rel, text.count('\n') + 1])
        elif low.endswith(SOURCE_EXT) and top != 'tests':
            text = read_text(full, rel)
            scan_c(found, rel, text)
            sources.append([rel, text.count('\n') + 1])
        if top == 'symbols' and ships:
            found.add('SYMBOLS', REVIEW, rel, 'overrides game addresses: check where its hooks really go')
    if dll_rel is None and not any(s.startswith('scripts/') for s in shipped):
        raise KcatError('neither a [native] DLL nor scripts/: nothing to publish')

    cfg = kcat.local_config()
    sdk_root = sdk_root or cfg.get('third_party_sdk') or os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    package = os.path.join(cand, 'package')
    for rel in shipped:
        out = os.path.join(package, *rel.split('/'))
        os.makedirs(os.path.dirname(out), exist_ok=True)
        shutil.copyfile(os.path.join(src, *rel.split('/')), out)
    with open(os.path.join(package, 'SOURCE.txt'), 'w', newline='\n') as f:
        f.write('Built by the catalog from %s\ncommit %s%s\n' % (url, sha, '\nfolder %s' % path if path else ''))
    sdk = '-'
    if dll_rel:
        toolchain_bin = toolchain_bin or cfg.get('toolchain_bin')
        if not toolchain_bin:
            raise KcatError('set toolchain_bin in tools/kcat/kcat.toml')
        tc = Toolchain(toolchain_bin, sdk_root)
        sdk = tc.api_version()
        if kcat.VersionReq(man['kyubu']).min_version().key() > kcat.Version.parse(sdk + '.0').key():
            raise KcatError('the mod needs kyubu %s, the SDK it would be built with is %s' % (man['kyubu'], sdk))
        work = os.path.join(cand, 'build')
        os.makedirs(work)
        build_native(tc, found, src, work, os.path.join(package, *dll_rel.split('/')), masm_intel, libs)
        shutil.rmtree(work, ignore_errors=True)
    kcat.inspect_folder(package)

    c = {'id': mid, 'version': ver, 'repo': url, 'path': path, 'commit': sha, 'ref': ref, 'owner': owner, 'owner_id': oid,
         'previous': previous, 'previous_commit': prev['commit'] if prev else None, 'kyubu': man['kyubu'], 'sdk': sdk,
         'masm_intel': bool(masm_intel), 'libs': list(libs), 'findings': found.sorted(), 'sources': sorted(sources),
         'ignored': ignored, 'source_hash': kcat.package_hash(src), 'package_hash': kcat.package_hash(package)}
    with open(os.path.join(cand, 'candidate.json'), 'w', encoding='utf-8') as f:
        json.dump(c, f, indent=1)
    with open(os.path.join(cand, 'report.md'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(report_text(c))
    if prev:
        old = os.path.join(cand, 'previous')
        extract(bare, prev['commit'], path, old)
        with open(os.path.join(cand, 'changes.diff'), 'w', encoding='utf-8', newline='\n') as f:
            f.write(diff_trees(old, src))
        shutil.rmtree(old, onerror=_force_remove)
    say('%s %s from %s @ %s' % (mid, ver, url, sha[:12]))
    for fnd in c['findings']:
        if fnd['level'] != INFO:
            say('  %-6s %s: %s' % (fnd['level'], fnd['key'], fnd['why']))
    say('Candidate: %s\nRead report.md%s and the source, then approve it in your own terminal:\n  kcat third-party approve %s %s'
        % (cand, ', changes.diff' if prev else '', mid, sha[:12]))
    return cand


def _force_remove(fn, path, _):
    os.chmod(path, 0o700)
    fn(path)


# ------------------------------------------------------------------ approve
def find_candidate(intake, mid, sha):
    if len(sha) < 12:
        raise KcatError('give at least 12 characters of the commit')
    hits = []
    for key in sorted(os.listdir(intake)) if os.path.isdir(intake) else []:
        cand = os.path.join(intake, key, sha[:12])
        path = os.path.join(cand, 'candidate.json')
        if os.path.isfile(path):
            with open(path, encoding='utf-8') as f:
                c = json.load(f)
            if c['id'] == mid and c['commit'].startswith(sha):
                hits.append((cand, c))
    if len(hits) != 1:
        raise KcatError('%d candidates for %s %s in %s; run `kcat third-party fetch` first' % (len(hits), mid, sha, intake))
    return hits[0]


def approve(cat, intake, mid, sha, ask, accept=None, changes='', publish=False, key=None, keys_h=None, say=print):
    """The owner's yes. `ask(prompt)` returns what they typed; it must be "<id> <12 characters of the commit>"."""
    cand, c = find_candidate(intake, mid, sha)
    accept = dict(accept or {})
    src, package = os.path.join(cand, 'source'), os.path.join(cand, 'package')
    if kcat.package_hash(package) != c['package_hash'] or kcat.package_hash(src) != c['source_hash']:
        raise KcatError('the candidate changed after it was checked; fetch it again')
    rec = load_record(cat)
    entry = rec.get(mid)
    if (latest(entry) if entry else None) != c['previous'] or (entry and entry['repo'] != c['repo']):
        raise KcatError('the catalog changed since this candidate was checked; fetch it again')
    if not entry and kcat.find_mod(cat.load(), mid):
        raise KcatError('the catalog already has a mod %s that did not come from this repository' % mid)
    blocks = {f['key']: f for f in c['findings'] if f['level'] == BLOCK}
    unknown = sorted(set(accept) - set(blocks))
    if unknown:
        raise KcatError('--accept names no blocking finding: %s' % ', '.join(unknown))
    left = [k for k in blocks if not accept.get(k, '').strip()]
    if left:
        raise KcatError('blocking findings; read them in %s, then accept each with a reason or reject the mod:\n  %s'
                        % (os.path.join(cand, 'report.md'), '\n  '.join('--accept "%s=why"' % k for k in left)))
    say(report_text(c))
    if not os.path.isfile(os.path.join(cand, 'review.md')):
        say('Note: there is no review.md in the candidate (no written review of the source).')
    word = '%s %s' % (mid, c['commit'][:12])
    if ask('Type "%s" to publish this version: ' % word).strip() != word:
        say('Not published.')
        return False

    version = c['version']
    zip_path = cat.zip_path('mods/%s/%s-%s.zip' % (mid, mid, version))
    keep = [cat.index_path, cat.index_path + '.sig', os.path.join(cat.folder, RECORD), zip_path]
    snap = {p: open(p, 'rb').read() if os.path.exists(p) else None for p in keep}
    try:
        kcat.cmd_add(cat, package, lambda q: True, changes, say)
        idx = cat.load()
        mod = kcat.find_mod(idx, mid)
        authors = [a for a in mod['authors'] if a.strip().lower() not in PLACEHOLDER_AUTHORS]
        mod['authors'] = authors or [c['owner']]
        short = c['repo'][len('https://'):]
        mod['description'] = ('%s Third-party mod, source: %s' % (mod['description'], short)).strip()
        mod['source'] = c['repo']
        v = kcat.find_version(mod, version)
        v['source'] = {'repo': c['repo'], 'commit': c['commit']}
        cat.save(idx)
        entry = entry or {'repo': c['repo'], 'path': c['path'], 'owner': c['owner'], 'owner_id': c['owner_id'], 'versions': {}}
        entry['owner_id'] = c['owner_id'] or entry['owner_id']
        entry['versions'][version] = {
            'commit': c['commit'], 'approved': datetime.date.today().isoformat(), 'source_hash': c['source_hash'],
            'package_sha256': v['sha256'], 'sdk': c['sdk'], 'masm_intel': c['masm_intel'], 'libs': c['libs'],
            'accepted': accept}
        rec[mid] = entry
        save_record(cat, rec)
        # our own copy of exactly what was approved, should the repository disappear or change
        kept = os.path.join(intake, 'approved', mid)
        os.makedirs(kept, exist_ok=True)
        with open(os.path.join(kept, '%s-%s.zip' % (version, c['commit'][:12])), 'wb') as f:
            f.write(kcat.make_zip(src))
        if key is not None:
            kcat.cmd_finish(cat, key, keys_h, '%s %s' % (mid, version), publish, say=say)
        else:
            say('Added, not signed. Run kcat sign.')
    except BaseException as e:
        # after the catalog commit there is nothing to put back (only the push failed)
        if not (isinstance(e, KcatError) and 'is made but not pushed' in str(e)):
            for p, data in snap.items():
                if data is None:
                    if os.path.exists(p):
                        os.remove(p)
                else:
                    with open(p, 'wb') as f:
                        f.write(data)
        raise
    return True


def updates(cat, say=print, resolve=None):
    """Which approved repositories have moved. Reports only: nothing is fetched into the catalog."""
    def remote_head(url):
        code, out = git(['ls-remote', url, 'HEAD'], check=False)
        return out.split()[0] if code == 0 and out else None
    resolve = resolve or remote_head
    rec = load_record(cat)
    if not rec:
        say('No third-party mods in the catalog.')
    for mid, entry in sorted(rec.items()):
        ver = latest(entry)
        head = resolve(entry['repo'])
        state = 'UNREACHABLE' if head is None else 'unchanged' if head == entry['versions'][ver]['commit'] else \
            'has new commits (%s): kcat third-party fetch %s' % (head[:12], entry['repo']
                                                                 + (' --path ' + entry['path'] if entry['path'] else ''))
        say('%s %s  %s  %s' % (mid, ver, entry['repo'], state))


# ------------------------------------------------------------------ command line
def intake_dir(given=None):
    d = given or kcat.local_config().get('intake_dir')
    if not d:
        raise KcatError('set intake_dir in tools/kcat/kcat.toml (a folder outside every git repository), or pass --intake')
    d = os.path.abspath(d)
    if kcat._in_git_tree(os.path.join(d, 'x')):
        raise KcatError('%s is inside a git repository; third-party code must stay outside' % d)
    os.makedirs(d, exist_ok=True)
    return d


def main(argv, cat, key_path):
    ap = argparse.ArgumentParser(prog='kcat third-party', description=__doc__.split('\n')[0])
    ap.add_argument('--intake', help='work folder for third-party code (default: intake_dir of kcat.toml)')
    sub = ap.add_subparsers(dest='cmd', required=True)
    s = sub.add_parser('fetch', help='get, scan and build one commit; publishes nothing')
    s.add_argument('url')
    s.add_argument('--ref', default='HEAD', help='tag, branch or full commit SHA (default: the default branch)')
    s.add_argument('--path', default='', help='folder of the mod inside the repository')
    s.add_argument('--masm-intel', action='store_true', default=None)
    s.add_argument('--lib', action='append', help='extra library to link (shows up in the scan)')
    s = sub.add_parser('approve', help='publish a checked candidate (asks you to type the id and commit)')
    s.add_argument('id')
    s.add_argument('commit')
    s.add_argument('--accept', action='append', default=[], metavar='RULE:file=reason')
    s.add_argument('--changes', default='')
    s.add_argument('--publish', action='store_true', help='also commit and push the catalog')
    sub.add_parser('updates', help='which approved repositories have new commits')
    a = ap.parse_args(argv)
    if a.cmd == 'updates':
        updates(cat)
        return 0
    intake = intake_dir(a.intake)
    if a.cmd == 'fetch':
        fetch(cat, intake, a.url, a.ref, a.path, masm_intel=a.masm_intel, libs=a.lib)
        return 0
    accept = {}
    for item in a.accept:
        k, sep, why = item.partition('=')
        if not sep or not why.strip():
            raise KcatError('--accept needs RULE:file=reason, got %r' % item)
        accept[k] = why.strip()
    if not sys.stdin.isatty():
        raise KcatError('approval is typed by a person: run this in your own terminal')
    keys_h = kcat.local_config().get('keys_h') or kcat.DEFAULT_KEYS_H
    ok = approve(cat, intake, a.id, a.commit, input, accept, a.changes, a.publish, kcat.load_key(key_path), keys_h)
    return 0 if ok else 1
