"""Offline refresh checks using real pack/dump codecs and a synthetic packgen."""
import contextlib
import io
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
# Keep the compiler and game corpus dependencies out of this test process.
with patch.dict(sys.modules, generate=SimpleNamespace(ROOT=HERE.parents[1], build_packgen=None)):
    import refresh
    import build_program_pack as pack


def verify_refresh(before, after, cache, expected_missing):
    """Standalone check against independently pinned (position, state, missing stages) rows."""
    old = [r for r in pack.read_pack(before) if not r['srgb'] & (1 << 22)]
    new = list(pack.read_pack(after))
    files = {f.name for f in cache.iterdir() if f.is_file()}
    if len(new) != len(old):
        raise AssertionError('record count changed')
    missing = []
    for pos, (src, dst) in enumerate(zip(old, new)):
        key = (src['vs_key'], src['ps_key'], src['mask'], src['alpha'], src['srgb'])
        if key != (dst['vs_key'], dst['ps_key'], dst['mask'], dst['alpha'], dst['srgb']) or src['group'] != dst['group']:
            raise AssertionError(f'identity drift at {pos}')
        stages = (f'vs_{key[0]:016x}.bin', f'ps_{key[1]:016x}.bin')
        absent = tuple(name for name in stages if name not in files)
        if absent:
            missing.append((pos, key, absent))
            if src != dst:
                raise AssertionError(f'unavailable record changed at {pos}')
    if missing != expected_missing:
        raise AssertionError(f'unavailable keys differ: {missing!r}')
    return sum(a != b for a, b in zip(old, new))


A = dict(vs_key=10, ps_key=11, mask=0x1a, alpha=-1, srgb=0x7800, group=0,
         usage=bytes(16), index=bytes(16), count=1, names=b'', vs=b'v', ps=b'p')
B = dict(A, ps_key=12, group=2)
MISSING_B = [(1, (10, 12, 0x1a, -1, 0x7800), ('ps_000000000000000c.bin',))]


def dump(n, r):
    attrs = r['names'].splitlines() or [b'-'] * r['count']
    header = (f'SSPROG1\norder {n}\nframe 0\nvs {r["vs_key"]:016x}\nps {r["ps_key"]:016x}\n'
              f'mask {r["mask"]:x}\nalpha {r["alpha"]}\nsrgb {r["srgb"]:x}\nattr {r["count"]}\n')
    rows = b''.join(b'%d %d %s\n' % (r['usage'][i], r['index'][i], name) for i, name in enumerate(attrs))
    return header.encode() + rows + b'text %d %d\n' % (len(r['vs']), len(r['ps'])) + r['vs'] + r['ps']


class RefreshTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.old, self.out = self.root / 'input.bin', self.root / 'output.bin'
        self.cache = self.root / 'cache'
        self.cache.mkdir()
        (self.cache / 'vs_000000000000000a.bin').touch()
        (self.cache / 'ps_000000000000000b.bin').touch()

    def invoke(self, inputs, batches, *options):
        def emit(cmd, **kwargs):
            listing, folder = map(Path, cmd[1:])
            self.requests.append(listing.read_text().splitlines())
            for n, record in enumerate(batches[len(self.requests) - 1]):
                (folder / f'{n:06d}.txt').write_bytes(dump(n, record))

        self.requests = []
        args = ['refresh.py', '--work', str(self.cache), '--pack', str(self.old), '--output', str(self.out), *options]
        with contextlib.redirect_stdout(io.StringIO()) as log, patch.object(sys, 'argv', args), \
                patch.object(refresh, 'build_packgen') as self.build, patch.object(refresh.subprocess, 'run', emit):
            pack.write_pack(inputs, self.old)
            refresh.main()
        return log.getvalue()

    def rejected(self, inputs, batches, pattern, *options):
        with self.assertRaisesRegex(SystemExit, pattern):
            self.invoke(inputs, batches, *options)
        self.assertFalse(self.out.exists())

    def test_serialized_changes(self):
        changes = dict(count=2, usage=b'\x01' + bytes(15), index=b'\x03' + bytes(15),
                       vs=b'new vertex', ps=b'new pixel', names=b'position\n')
        for field, value in changes.items():
            with self.subTest(field=field):
                updated = dict(A, **{field: value})
                log = self.invoke([A], [[updated]])
                self.assertEqual(list(pack.read_pack(self.out)), [updated])
                self.assertEqual(verify_refresh(self.old, self.out, self.cache, []), 1)
                self.assertIn('; 1 changed;', log)

    def test_repeated_requests_preserve_groups_and_count_per_record(self):
        records = [dict(A, group=2, ps=b'old'), dict(A, srgb=A['srgb'] | (1 << 22)), A, dict(A, group=1)]
        log = self.invoke(records, [[A, A, A]])
        self.assertEqual(self.requests, [['vs_000000000000000a.bin ps_000000000000000b.bin 1a -1 7800'] * 3])
        self.assertEqual(list(pack.read_pack(self.out)), [dict(A, group=2), A, dict(A, group=1)])
        self.assertEqual(verify_refresh(self.old, self.out, self.cache, []), 1)
        self.assertIn('3 records refreshed; 1 changed; 0 unavailable', log)

    def test_conflicting_duplicates(self):
        for change in (dict(ps=b'other'), dict(index=b'\x02' + bytes(15))):
            with self.subTest(change=change):
                self.rejected([A, dict(A, group=1)], [[A, dict(A, **change)]], 'conflicting')

    def test_batch_boundary(self):
        self.assertIn('; 0 changed;', self.invoke([A] * 129, [[A] * 128, [A]]))
        for last, reason in (([dict(A, vs=b'other')], 'conflicting'), ([], 'missing')):
            with self.subTest(reason=reason):
                self.out = self.root / f'{reason}.bin'
                self.rejected([A] * 129, [[A] * 128, last], reason)

    def test_missing_and_unexpected(self):
        self.rejected([A], [[]], 'missing|could not be regenerated')
        for inputs, outputs, reason in (([A, A], [A], 'missing'), ([A], [A, A], 'unexpected'),
                                        ([A, B], [A, B], 'unexpected')):
            with self.subTest(inputs=len(inputs), outputs=len(outputs)):
                self.out = self.root / f'{len(inputs)}-{len(outputs)}.bin'
                self.rejected(inputs, [outputs], reason, '--keep-unavailable')

    def test_identity_drift(self):
        for field in ('vs_key', 'ps_key', 'mask', 'alpha', 'srgb'):
            with self.subTest(field=field):
                self.rejected([A], [[dict(A, **{field: A[field] + 1})]], 'unexpected|could not be regenerated')
        (self.cache / 'ps_000000000000000c.bin').touch()
        self.rejected([A, B], [[B, A]], 'unexpected')
        self.assertIn('; 0 changed;', self.invoke([B, A], [[B, A]]))

    def test_returned_mapping_must_match_available_requests(self):
        a = (10, 11, 0x1a, -1, 0x7800)
        b = (10, 12, 0x1a, -1, 0x7800)
        for fault, result in [('missing', {}), ('extra', {a: A, b: B}), ('drift', {a: B})]:
            with self.subTest(fault=fault), patch.object(refresh, 'fresh_records', return_value=result):
                self.out = self.root / f'{fault}.bin'
                self.rejected([A, B], [], 'identity', '--keep-unavailable')

    def test_unavailable_requires_opt_in(self):
        self.rejected([A, B], [], '1 records lack cached bytecode')
        self.build.assert_not_called()

    def test_independent_unavailable_identity(self):
        log = self.invoke([A, B], [[A]], '--keep-unavailable')
        self.assertIn('1 records refreshed; 0 changed; 1 unavailable', log)
        self.assertEqual(verify_refresh(self.old, self.out, self.cache, MISSING_B), 0)
        # Swap the absent stage while both the kept count and output bytes stay identical.
        self.cache = self.root / 'other'
        self.cache.mkdir()
        (self.cache / 'vs_000000000000000a.bin').touch()
        (self.cache / 'ps_000000000000000c.bin').touch()
        log = self.invoke([A, B], [[B]], '--keep-unavailable')
        self.assertIn('1 records refreshed; 0 changed; 1 unavailable', log)
        self.assertEqual(self.old.read_bytes(), self.out.read_bytes())
        with self.assertRaisesRegex(AssertionError, 'unavailable keys differ'):
            verify_refresh(self.old, self.out, self.cache, MISSING_B)

    def test_independent_output_checks(self):
        for bad, reason in (([B, A], 'identity'), ([dict(A, group=1), B], 'identity'),
                            ([A, dict(B, count=2)], 'unavailable record'), ([A], 'record count')):
            with self.subTest(reason=reason), contextlib.redirect_stdout(io.StringIO()):
                pack.write_pack([A, B], self.old)
                pack.write_pack(bad, self.out)
                with self.assertRaisesRegex(AssertionError, reason):
                    verify_refresh(self.old, self.out, self.cache, MISSING_B)


if __name__ == '__main__':
    unittest.main()
