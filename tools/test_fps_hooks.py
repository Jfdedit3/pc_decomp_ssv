"""Validate timing hook anchors against this worktree's prepared guest sources."""
from pathlib import Path
import json

from fps_hooks import RINGS, fps_hooks
from port_settings_hooks import settings_hooks

ROOT = Path(__file__).resolve().parents[1]


def run():
    owners = {owner for owner, *_ in RINGS} | {0x4B2760, 0x4B5080, 0x4AF900}
    seen = set()
    changed = 0
    for path in (ROOT / 'generated/splitsecond').glob('functions_*.c'):
        text = path.read_bytes()
        present = {a for a in owners if f'void sub_{a:08X}(void)'.encode() in text}
        if not present:
            continue
        seen |= present
        out = fps_hooks(text)
        assert fps_hooks(out) == out, path
        for owner, site, old, new in RINGS:
            if owner not in present:
                continue
            line = next(s for s in out.splitlines() if f'0x{site:08X}:'.encode() in s)
            assert new.encode() in line.split(b'/*')[0]
            bad = text.replace(f'0x{site:08X}:'.encode(), b'BAD:')
            try:
                fps_hooks(bad)
            except ValueError:
                pass
            else:
                raise AssertionError(f'missing anchor accepted: {site:X}')
            changed += 1
        if 0x4B2760 in present:
            assert b'ss_fps_counter_step(0)' in out
            for identity in (b'MEM32(esi + 0x1A738) + ebp', b'MEM32(ebx + 0x1A748) + 1'):
                assert identity in out, identity
        if 0x4AF900 in present:
            qa = settings_hooks(text)
            for key in (1, 2, 3, 4):
                assert f'ss_port_qa_value({key})'.encode() in qa
    assert owners == seen, owners - seen
    assert changed == 6, changed
    spec = json.loads((ROOT / 'android/port.json').read_text(encoding='utf-8'))
    row = next(r for r in spec['options'] if r['key'] == 'slow_motion_60')
    assert row['default'] is False and row['live'] and row['section'] == 'picture'
    for field in ('title', 'hint'):
        assert set(row[field]) == set(spec['app']['languages'])
    for entry in spec['app']['licenses']:
        assert (ROOT / 'android/app' / entry['path']).is_file()
    print('PASS: six rewind constants, missing-anchor rejection, counter flags, QA scaler, seven languages and licenses')


if __name__ == '__main__':
    run()
