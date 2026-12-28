"""Refresh an existing program pack from cached bytecode after shader source edits.

Run generate.py first when adding shader keys or when its bytecode cache is absent.
Use --keep-unavailable to preserve existing records that have no cached bytecode.
Run from the repository root: python tools/program_pack/refresh.py --work build/gfx-pack
"""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

from generate import ROOT, build_packgen
sys.path.insert(0, str(ROOT / 'tools'))
from build_program_pack import packable, read_dump, read_pack, write_pack


def state(record):
    return tuple(record[k] for k in ('vs_key', 'ps_key', 'mask', 'alpha', 'srgb'))


def fresh_records(work, records):
    lines = []
    requested = []
    for r in records:
        v, p = (f'{stage}_{r[stage+"_key"]:016x}.bin' for stage in ('vs', 'ps'))
        for name in (v, p):
            if not (work / name).is_file():
                raise SystemExit(f'Missing {work/name}; run generate.py with the game data first')
        lines.append(f'{v} {p} {r["mask"]:x} {r["alpha"]} {r["srgb"]:x}\n')
        requested.append(state(r))
    # Always compile the production helpers again, including both shader stages.
    build_packgen(work, ROOT / 'android/host')
    fresh = {}
    with tempfile.TemporaryDirectory(prefix='fresh-texts-', dir=work) as directory:
        out = Path(directory)
        # packgen caches parsed shaders until exit; bound its lifetime and cache.
        for at in range(0, len(lines), 128):
            batch = out / str(at)
            batch.mkdir()
            listing = batch / 'list.txt'
            listing.write_text(''.join(lines[at:at+128]), encoding='utf-8')
            subprocess.run([str(work/'packgen.exe'), str(listing), str(batch)], cwd=work, check=True, timeout=60)
            # packgen numbers successful dumps from zero in request order each batch.
            expected = requested[at:at+128]
            dumps = sorted(f for f in batch.glob('*.txt') if f != listing)
            if len(dumps) < len(expected):
                raise SystemExit(f'batch {at}: missing {len(expected) - len(dumps)} outputs; pack unchanged')
            for i, path in enumerate(dumps):
                order, _, record = read_dump(path)
                key = state(record)
                if key in fresh and fresh[key] != record:
                    raise SystemExit(f'conflicting dumps for {key} at request {at+i}; pack unchanged')
                if i >= len(expected) or order != i or key != expected[i]:
                    raise SystemExit(f'batch {at}: unexpected output {path.name}, order {order}, state {key}; pack unchanged')
                fresh[key] = record
    return fresh


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work', type=Path, required=True)
    parser.add_argument('--pack', type=Path, default=ROOT/'android/host/program_pack.bin')
    parser.add_argument('--output', type=Path)
    parser.add_argument('--keep-unavailable', action='store_true', help='keep records without cached bytecode, as generate.py does for non-game shaders')
    args = parser.parse_args()
    records = [r for r in read_pack(args.pack) if packable(r)]
    work = args.work.resolve()
    available = [r for r in records if all((work/f'{stage}_{r[stage+"_key"]:016x}.bin').is_file() for stage in ('vs', 'ps'))]
    kept = len(records) - len(available)
    if kept and not args.keep_unavailable:
        raise SystemExit(f'{kept} records lack cached bytecode; run generate.py or explicitly use --keep-unavailable')
    fresh = fresh_records(work, available)
    # Only unavailable states may fall back to their original records.
    if fresh.keys() != {state(r) for r in available} or any(state(r) != key for key, r in fresh.items()):
        raise SystemExit('refresh identity mismatch for available records; pack unchanged')
    updated = [dict(fresh.get(state(r), r), group=r['group']) for r in records]
    changed = sum(old != new for old, new in zip(records, updated))
    write_pack(updated, args.output or args.pack)
    print(f'{len(available)} records refreshed; {changed} changed; {kept} unavailable records kept; groups and keys preserved')


if __name__ == '__main__':
    main()
