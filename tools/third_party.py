"""Upstream sources of the build: git submodules in third_party/, with this port's changes from patches/.

The submodules themselves are never edited. prepared() exports the checked-out commit to
build/third_party/<name> and applies patches/<name>.patch to that copy.
"""
import hashlib
import io
import os
from pathlib import Path
import shutil
import subprocess
import tarfile

ROOT = Path(__file__).resolve().parents[1]
PINNED = {
    'mojoshader': 'cf2661bcb55d9a8732e86f79922592d7efdf5383',
    'pcrecomp': '904ac3129d0c9d05efbeec19a1dce6abbe7f5d26',
    'fidelityfx-fsr': 'a21ffb8f6c13233ba336352bdff293894c706575',
}


def submodule(name):
    """Return the submodule folder after checking that it holds the pinned commit."""
    source = ROOT / 'third_party' / name
    if not (source / '.git').exists():
        raise SystemExit(f'Missing submodule third_party/{name}; run: git submodule update --init')
    head = subprocess.run(['git', '-C', str(source), 'rev-parse', 'HEAD'], check=True,
                          capture_output=True, text=True).stdout.strip()
    if head != PINNED[name]:
        raise SystemExit(f'third_party/{name} is at {head}, expected {PINNED[name]}; run: git submodule update')
    return source


def prepared(name):
    """Return build/third_party/<name>: the pinned commit plus patches/<name>.patch."""
    source = submodule(name)
    patch = ROOT / 'patches' / (name + '.patch')
    changes = patch.read_bytes().replace(b'\r\n', b'\n') if patch.is_file() else b''
    key = hashlib.sha256(PINNED[name].encode() + changes).hexdigest()
    target = ROOT / 'build/third_party' / name
    stamp = target.with_name(name + '.stamp')
    if target.is_dir() and stamp.is_file() and stamp.read_text() == key:
        return target
    stamp.unlink(missing_ok=True)
    if target.exists():
        shutil.rmtree(target)
    target.mkdir(parents=True)
    archive = subprocess.run(['git', '-c', 'core.autocrlf=false', '-c', 'core.eol=lf', '-C', str(source),
                              'archive', '--format=tar', 'HEAD'], check=True, capture_output=True).stdout
    with tarfile.open(fileobj=io.BytesIO(archive)) as files:
        files.extractall(target, filter='data')
    if changes:
        # Outside any repository: otherwise git apply skips the files of an ignored folder.
        environment = dict(os.environ, GIT_CEILING_DIRECTORIES=str(target.parent))
        subprocess.run(['git', '-c', 'core.autocrlf=false', 'apply', '--whitespace=nowarn', '-'], cwd=target,
                       input=changes, env=environment, check=True)
    stamp.write_text(key)
    return target


if __name__ == '__main__':
    for dependency in PINNED:
        print(prepared(dependency))
