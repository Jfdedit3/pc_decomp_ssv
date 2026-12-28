"""Offline receipt checks for the binary embedded by d3d9_progpack.inc."""
import hashlib
import json
from pathlib import Path
import tempfile
import unittest

import library_receipt as receipt


class ProgramPackTests(unittest.TestCase):
    original = b'\x00\xff\x01\x80'

    def setUp(self):
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        (self.root / 'config').mkdir()
        for name in ('modules.json', 'call_flags.json'):
            (self.root / 'config' / name).write_text('{}')
        self.pack = self.root / 'android/host/program_pack.bin'
        self.pack.parent.mkdir(parents=True)
        self.library = self.root / 'fixture.so'
        self.library.write_bytes(b'unchanged library')

    def record(self):
        info = dict(sha256=hashlib.sha256(self.library.read_bytes()).hexdigest(),
                    source_sha256=receipt.source_digest(self.root), image_audit=False,
                    compiled_sha256=receipt.compiled_digest(self.root / 'patched'))
        self.library.with_suffix('.json').write_text(json.dumps(info))
        self.assertEqual(self.validate(), info)

    def validate(self):
        return receipt.validate(self.library, root=self.root)

    def test_same_size_mutation(self):
        self.pack.write_bytes(self.original)
        self.record()
        self.pack.write_bytes(b'\x00\xfe\x01\x80')
        with self.assertRaisesRegex(ValueError, 'lifted/host source digest differs'):
            self.validate()
        self.pack.write_bytes(self.original)
        self.validate()

    def test_removal_and_restoration(self):
        self.pack.write_bytes(self.original)
        self.record()
        self.pack.unlink()
        with self.assertRaisesRegex(ValueError, 'lifted/host source digest differs'):
            self.validate()
        self.pack.write_bytes(self.original)
        self.validate()

    def test_absence_and_addition(self):
        self.record()
        self.pack.write_bytes(b'')
        with self.assertRaisesRegex(ValueError, 'lifted/host source digest differs'):
            self.validate()
        self.pack.unlink()
        self.validate()

    def test_sparse_host(self):
        generated = self.root / 'scratch'
        game = generated / 'splitsecond'
        game.mkdir(parents=True)
        (game / 'report.json').write_text('{"status":"GENERATED","sources":["functions_0000.c"]}')

        def digest():
            return receipt.source_digest(self.root, generated, host_only=True)

        absent = digest()
        self.pack.write_bytes(self.original)
        before = digest()
        self.pack.write_bytes(b'changed')
        self.assertNotEqual(digest(), before)
        self.pack.unlink()
        self.assertEqual(digest(), absent)
        self.assertNotEqual(absent, before)

    def test_unrelated_binaries_ignored(self):
        self.pack.write_bytes(self.original)
        self.record()
        (self.pack.parent / 'other.bin').write_bytes(b'other')
        (self.root / 'android/runtime').mkdir()
        (self.root / 'android/runtime/program_pack.bin').write_bytes(b'other')
        self.validate()


if __name__ == '__main__':
    unittest.main()
