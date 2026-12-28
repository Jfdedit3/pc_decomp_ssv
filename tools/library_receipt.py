"""Bind a native library to the lifted inputs, host sources and compiled hooks."""
import hashlib
import json
from pathlib import Path
from generated_roster import report_sources

ROOT = Path(__file__).resolve().parents[1]
TEXT = {'.c', '.cpp', '.h', '.inc'}


def digest_paths(paths, base):
    digest = hashlib.sha256()
    for path in sorted(set(paths)):
        digest.update(path.relative_to(base).as_posix().encode() + b'\0')
        with path.open('rb') as stream:
            digest.update(hashlib.file_digest(stream, 'sha256').digest())
    return digest.hexdigest()


def source_digest(root=ROOT, generated=None, *, host_only=False):
    root = Path(root)
    generated = (Path(generated) if generated else root / 'generated').resolve()
    paths = [p for p in generated.rglob('*') if p.suffix in TEXT and '.incremental' not in p.parts]
    game = generated / 'splitsecond'
    report = game / 'report.json'
    # Host and link tests still hash available generated text, including headers,
    # but do not consume the game roster, which may be only partially seeded.
    if not host_only and report.is_file():
        # Include the selection itself. Leftover numbered TUs are not build inputs.
        paths = [p for p in paths if p.parent != game or not p.match('functions_*.c')]
        paths.extend(report_sources(game, json.loads(report.read_bytes())))
        paths.append(report)
    # Keep paths independent of the chosen generated output directory.
    lifted = digest_paths(paths, generated)
    paths = [p for folder in ('android/host', 'android/runtime') for p in (root / folder).rglob('*') if p.suffix in TEXT]
    # d3d9_progpack.inc embeds this file via .incbin. Sparse trees may omit it.
    pack = root / 'android/host/program_pack.bin'
    if pack.is_file():
        paths.append(pack)
    paths += list((root / 'tools').glob('*.py'))
    paths += [root / 'config/modules.json', root / 'config/call_flags.json']
    return hashlib.sha256((lifted + digest_paths(paths, root)).encode()).hexdigest()


def compiled_digest(folder):
    folder = Path(folder)
    return digest_paths((p for p in folder.rglob('*') if p.suffix in TEXT), folder)


def validate(library, full_images=False, root=ROOT):
    library = Path(library)
    receipt = library.with_suffix('.json')
    if not receipt.is_file():
        raise ValueError('Native library build receipt is missing; rebuild the library before packaging.')
    try:
        info = json.loads(receipt.read_text(encoding='utf-8'))
    except (ValueError, OSError) as exc:
        raise ValueError('Native library build receipt is unreadable; rebuild the library before packaging.') from exc
    if not {'sha256', 'image_audit', 'source_sha256', 'compiled_sha256'} <= info.keys() or type(info['image_audit']) is not bool:
        raise ValueError('Native library build receipt is incomplete; rebuild the library before packaging.')
    with library.open('rb') as stream:
        actual = hashlib.file_digest(stream, 'sha256').hexdigest()
    if actual != info['sha256']:
        raise ValueError('Native library SHA-256 differs from its build receipt; rebuild the library before packaging.')
    if info['image_audit'] and not full_images:
        raise ValueError('Image-audit library requires --full-images; the tracer cannot use reduced images.')
    if source_digest(root) != info['source_sha256']:
        raise ValueError('Native library lifted/host source digest differs from this tree; rebuild the library before packaging.')
    if compiled_digest(library.parent / 'patched') != info['compiled_sha256']:
        raise ValueError('Native library compiled source digest differs from its build receipt; rebuild the library before packaging.')
    return info
