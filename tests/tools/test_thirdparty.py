"""pytest suite for `kcat third-party`: local git repositories stand in for GitHub. The tests that compile need
toolchain_bin in tools/kcat/kcat.toml and are skipped without it."""
import json
import os
import subprocess
import sys

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'kcat'))

import kcat          # noqa: E402
import thirdparty    # noqa: E402

URL = 'https://github.com/someone/their_mod'
QUIET = lambda *a: None   # noqa: E731
TOOLCHAIN = kcat.local_config().get('toolchain_bin')
native = pytest.mark.skipif(not TOOLCHAIN or not os.path.isdir(TOOLCHAIN), reason='no toolchain_bin in kcat.toml')

CPP = '#include "kyubu.hpp"\n%s\nstruct M { explicit M(kyubu::Mod&) {%s} };\nKYUBU_MOD("their_mod", KY_SIDE_CLIENT, M)\n'


def toml(version='1.0.0', native_dll=False, extra=''):
    text = ('id = "their_mod"\nname = "Their mod"\nversion = "%s"\nkyubu = "^1.1"\nsides = ["client"]\n'
            'authors = ["you"]\ndescription = "A mod."\n%s' % (version, extra))
    return text + ('[native]\nclient = "bin/their_mod.dll"\n' if native_dll else '')


def lua_files(version='1.0.0', script='-- hello\n', licence=True):
    files = {'mod.toml': toml(version, extra='trust = "restricted"\n'), 'scripts/client.lua': script}
    if licence:
        files['LICENSE'] = 'MIT\n'
    return files


def run(repo, *args):
    subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@example.invalid', '-c', 'core.autocrlf=false'] + list(args),
                   cwd=repo, check=True, capture_output=True)


def commit(repo, files, amend=False):
    if not os.path.isdir(os.path.join(repo, '.git')):
        os.makedirs(repo, exist_ok=True)
        run(repo, 'init', '-q')
    for rel, data in files.items():
        path = os.path.join(repo, *rel.split('/'))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, 'wb') as f:
            f.write(data if isinstance(data, bytes) else data.encode('utf-8'))
    run(repo, 'add', '-A', '-f')
    run(repo, 'commit', '-q', '--allow-empty', '-m', 'x', *(['--amend'] if amend else []))


@pytest.fixture
def env(tmp_path):
    cat = kcat.Catalog(str(tmp_path / 'catalog'))
    os.makedirs(cat.folder)
    return {'cat': cat, 'intake': str(tmp_path / 'intake'), 'repo': str(tmp_path / 'repo'), 'tmp': tmp_path}


def fetch(env, url=URL, **kw):
    cand = thirdparty.fetch(env['cat'], env['intake'], url, source=env['repo'], say=QUIET, **kw)
    with open(os.path.join(cand, 'candidate.json'), encoding='utf-8') as f:
        return cand, json.load(f)


def approve(env, c, accept=None, typed=None):
    typed = typed if typed is not None else '%s %s' % (c['id'], c['commit'][:12])
    return thirdparty.approve(env['cat'], env['intake'], c['id'], c['commit'][:12], lambda q: typed, accept, say=QUIET)


def blocks(c):
    return [f['key'] for f in c['findings'] if f['level'] == 'BLOCK']


def test_only_github_urls():
    for bad in ('http://github.com/a/b', 'https://gitlab.com/a/b', 'file:///c:/x', 'https://github.com/a', '--upload-pack=x',
                'https://github.com/a/b?x', 'git@github.com:a/b.git', 'https://github.com/a/..'):
        with pytest.raises(kcat.KcatError):
            thirdparty.parse_url(bad)
    assert thirdparty.parse_url('https://github.com/a-b/c.d.git') == ('a-b', 'c.d')


def test_publish_records_the_commit_and_the_source(env):
    commit(env['repo'], lua_files())
    _, c = fetch(env)
    assert blocks(c) == []
    assert env['cat'].load()['mods'] == []                        # fetching publishes nothing
    assert approve(env, c, typed='yes') is False and env['cat'].load()['mods'] == []
    assert approve(env, c)
    mod = env['cat'].load()['mods'][0]
    assert mod['authors'] == ['someone']                          # "you" is a placeholder
    assert 'github.com/someone/their_mod' in mod['description']
    assert mod['versions'][0]['source'] == {'repo': URL, 'commit': c['commit']}
    rec = thirdparty.load_record(env['cat'])['their_mod']
    assert rec['versions']['1.0.0']['commit'] == c['commit']
    assert os.listdir(os.path.join(env['intake'], 'approved', 'their_mod'))


def test_update_needs_a_new_version_and_shows_the_diff(env):
    commit(env['repo'], lua_files())
    approve(env, fetch(env)[1])
    commit(env['repo'], {'scripts/client.lua': '-- changed\n'})
    with pytest.raises(kcat.KcatError, match='not newer'):
        fetch(env)
    commit(env['repo'], lua_files('1.1.0', 'os.execute("x")\n'))
    cand, c = fetch(env)
    assert c['previous'] == '1.0.0' and blocks(c) == ['PROCESS:scripts/client.lua']
    with open(os.path.join(cand, 'changes.diff'), encoding='utf-8') as f:
        assert '+os.execute' in f.read()
    assert len(env['cat'].load()['mods'][0]['versions']) == 1      # still only the approved one
    said = []
    thirdparty.updates(env['cat'], say=said.append, resolve=lambda url: c['commit'])
    assert 'has new commits' in said[0]


def test_rewritten_history_blocks(env):
    commit(env['repo'], lua_files())
    approve(env, fetch(env)[1])
    commit(env['repo'], lua_files('2.0.0'), amend=True)
    assert 'HISTORY:repository' in blocks(fetch(env)[1])


def test_blocking_findings_need_a_reason(env):
    commit(env['repo'], lua_files(licence=False))
    _, c = fetch(env)
    assert blocks(c) == ['LICENCE:repository']
    with pytest.raises(kcat.KcatError, match='blocking'):
        approve(env, c)
    with pytest.raises(kcat.KcatError, match='names no blocking'):
        approve(env, c, {'NETWORK:x': 'y'})
    assert approve(env, c, {'LICENCE:repository': 'author agreed'})
    assert thirdparty.load_record(env['cat'])['their_mod']['versions']['1.0.0']['accepted']


def test_changed_candidate_is_refused(env):
    commit(env['repo'], lua_files())
    cand, c = fetch(env)
    with open(os.path.join(cand, 'package', 'scripts', 'client.lua'), 'a') as f:
        f.write('-- slipped in\n')
    with pytest.raises(kcat.KcatError, match='changed after'):
        approve(env, c)


def test_nobody_takes_over_an_id(env):
    commit(env['repo'], lua_files())
    approve(env, fetch(env)[1])
    commit(env['repo'], lua_files('9.0.0'))
    with pytest.raises(kcat.KcatError, match='belongs to'):
        fetch(env, url='https://github.com/intruder/their_mod')
    os.remove(os.path.join(env['cat'].folder, thirdparty.RECORD))   # as if it were one of our own mods
    with pytest.raises(kcat.KcatError, match='did not come from'):
        fetch(env)


@pytest.mark.parametrize('files, why', [
    ({'assets/x.png': b'MZ\x90\x00'}, 'compiled program'),
    ({'assets/x.exe': b'x'}, 'not shipped'),
    ({'scripts/b.lua': b'\x1bLJ\x02'}, 'compiled program'),
    ({'scripts/b.lua': '-- \u202e\n'}, 'bidirectional'),
])
def test_refused_outright(env, files, why):
    commit(env['repo'], dict(lua_files(), **files))
    with pytest.raises(kcat.KcatError, match=why):
        fetch(env)


def test_symlinks_are_refused(env):
    commit(env['repo'], lua_files())
    blob = subprocess.run(['git', 'hash-object', '-w', '--stdin'], cwd=env['repo'], input=b'C:/Users', capture_output=True,
                          check=True).stdout.decode().strip()
    run(env['repo'], 'update-index', '--add', '--cacheinfo', '120000,%s,assets/link' % blob)
    run(env['repo'], 'commit', '-q', '-m', 'link')
    with pytest.raises(kcat.KcatError, match='symlink'):
        fetch(env)


def test_source_scan():
    def scan(text):
        found = thirdparty.Findings()
        thirdparty.scan_c(found, 'a.cpp', text)
        return {f['rule'] for f in found.sorted()}
    assert scan('// CreateProcessA( in a comment\n/* socket( */ int a;') == set()
    assert scan('CreateProc\\\nessA(0);') == {'PROCESS'}
    assert scan('auto u = "http://example.invalid";') == {'URL'}
    assert scan('asm(".incbin \\"k\\"");') == {'ASM', 'ASMDATA'}
    assert scan('#include <winsock2.h>') == {'NETWORK'}
    assert scan('auto p = __readfsdword(0x30);') == {'PEB'}


def native_repo(env, top='', body='', extra=None):
    files = {'mod.toml': toml(native_dll=True), 'src/main.cpp': CPP % (top, body), 'LICENSE': 'MIT\n',
             'bin/their_mod.dll': b'MZ their own build'}
    files.update(extra or {})
    commit(env['repo'], files)


@native
def test_builds_from_source_and_leaves_their_binary(env):
    native_repo(env)
    cand, c = fetch(env)
    assert blocks(c) == []
    with open(os.path.join(cand, 'package', 'bin', 'their_mod.dll'), 'rb') as f:
        dll = f.read()
    assert dll[:2] == b'MZ' and b'their own build' not in dll
    assert not os.path.exists(os.path.join(cand, 'package', 'src'))


@native
def test_macro_hidden_calls_are_found(env):
    native_repo(env, '#include <windows.h>\n#define JOIN(a, b) a##b\n', 'JOIN(Win, Exec)("x", 0);')
    _, c = fetch(env)
    assert 'PROCESS:src/main.cpp' in blocks(c) and 'IMPORT:their_mod.dll' in blocks(c)


@native
def test_included_text_file_is_not_a_hiding_place(env):
    native_repo(env, '#include "../assets/code.txt"\n', extra={'assets/code.txt': 'int hidden;\n'})
    assert 'HIDDEN:assets/code.txt' in blocks(fetch(env)[1])


@native
def test_includes_outside_the_repository_stop_the_build(env):
    secret = env['tmp'] / 'secret.h'
    secret.write_text('#define X 1\n')
    native_repo(env, '#define F "%s"\n#include F\n' % str(secret).replace('\\', '/'))
    with pytest.raises(kcat.KcatError, match='outside the repository'):
        fetch(env)


@native
def test_assembler_cannot_embed_a_local_file(env):
    native_repo(env, 'asm(".in" "cbin \\"k\\"");')
    with pytest.raises(kcat.KcatError, match='incbin'):
        fetch(env)
