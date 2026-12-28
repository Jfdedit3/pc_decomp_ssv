"""Offline reduced-image selection against the native library receipt."""
import hashlib
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import library_receipt as receipt
import pack_images as pack


def section(name):
    image = object.__new__(pack.Image)
    image.name = name
    image.base, image.size = 0x400000, 0x10000
    image.sections = image.code = [('.text', image.base, image.size, 0, 32)]
    image.data = bytes(image.size)
    return image


class ReducedRoster(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.enterContext(patch.object(pack, 'ROOT', self.root))
        self.game = self.root / 'generated/splitsecond'
        self.library = self.root / 'build/test.so'
        self.patched = self.library.parent / 'patched'
        for folder in (self.game, self.root / 'android/host', self.root / 'config', self.patched):
            folder.mkdir(parents=True)
        for name in ('modules', 'call_flags'):
            (self.root / f'config/{name}.json').write_text('{}')
        (self.root / 'generated/dispatch.c').write_text('{0x00406000u, fn},\n')
        self.report = self.game / 'report.json'
        self.selected = self.game / 'functions_0000.c'
        self.extra = self.game / 'functions_0001.c'
        self.report.write_text(json.dumps(dict(status='GENERATED', sources=[self.selected.name],
                                               dispatch_entries=['0x00406000'], functions=1, module='test')))
        self.selected.write_bytes(b'void sub_00406000(void) {\n    return;\n}\n')
        self.extra.write_bytes(b'void sub_00407000(void) {\n    return;\n}\n')
        self.images = [section('splitsecond')]
        self.library.write_bytes(b'fixture')
        self.info = dict(sha256=hashlib.sha256(self.library.read_bytes()).hexdigest(),
                         image_audit=False, link_test=False, source_sha256=receipt.source_digest(self.root),
                         compiled_sha256=receipt.compiled_digest(self.patched))
        self.library.with_suffix('.json').write_text(json.dumps(self.info))
        self.assertEqual(self.validate(), self.info)

    def validate(self):
        return receipt.validate(self.library, root=self.root)

    def windows(self):
        pack.plan(self.images, self.patched)
        return [(a, b) for a, b in self.images[0].keep if a < b]

    def test_surplus(self):
        self.assertEqual(self.windows(), [])
        for addr in (0x407000, 0x406000):
            with self.subTest(addr=hex(addr)):
                self.extra.write_bytes(b'void sub_00407000(void) {\n    x = MEM32(0x%08X);\n}\n' % addr)
                self.assertEqual(self.validate(), self.info)
                self.assertEqual(self.windows(), [])
                reads = {}
                self.assertEqual(pack.references(self.images, self.patched, reads), set())
                self.assertEqual(reads, {})

    def test_selected(self):
        self.selected.write_bytes(b'void sub_00406000(void) {\n    x = MEM32(0x00407000);\n}\n')
        with self.assertRaisesRegex(ValueError, 'lifted/host source digest differs'):
            self.validate()
        self.assertEqual(self.windows(), [(0x406FC0, 0x407204)])
        self.selected.write_bytes(b'void sub_00406000(void) {\n    x = MEM32(0x00406000);\n}\n')
        with self.assertRaisesRegex(ValueError, 'lifted/host source digest differs'):
            self.validate()
        with self.assertRaisesRegex(ValueError, r'00406000 .*functions_0000\.c:2 is outside'):
            self.windows()

    def test_report_adds_source(self):
        self.extra.write_bytes(b'void sub_00407000(void) {\n    x = MEM32(0x00407000);\n}\n')
        report = json.loads(self.report.read_bytes())
        report.update(sources=[self.selected.name, self.extra.name], functions=2,
                      dispatch_entries=['0x00406000', '0x00407000'])
        self.report.write_text(json.dumps(report))
        with self.assertRaisesRegex(ValueError, 'lifted/host source digest differs'):
            self.validate()
        self.assertEqual(pack.references(self.images, self.patched), {0x407000})

    def test_missing_report(self):
        self.report.unlink()
        with self.assertRaisesRegex(ValueError, 'lifted/host source digest differs'):
            self.validate()
        with self.assertRaisesRegex(ValueError, r'report\.json'):
            self.windows()

    def test_invalid_report(self):
        for data in ('{', '[]', '{}', '{"status":"FAILED","sources":["functions_0000.c"]}',
                     '{"status":"GENERATED","sources":["functions_0001.c"]}'):
            with self.subTest(data=data):
                self.report.write_text(data)
                with self.assertRaises(ValueError):
                    pack.references(self.images, self.patched)

    def test_missing_listed_source(self):
        self.selected.unlink()
        for check in (self.validate, self.windows):
            with self.assertRaisesRegex(ValueError, 'Missing generated source'):
                check()

    def test_patched(self):
        lean = self.patched / 'splitsecond/functions_0000_lean.c'
        lean.parent.mkdir()
        lean.write_bytes(b'x = MEM32(0x00407000);')
        with self.assertRaisesRegex(ValueError, 'compiled source digest differs'):
            self.validate()
        self.assertEqual(self.windows(), [(0x406FC0, 0x407204)])
        lean.write_bytes(b'x = MEM32(0x00406000);')
        with self.assertRaisesRegex(ValueError, r'00406000 .*functions_0000_lean\.c:1 is outside'):
            self.windows()

    def test_default_patched_root(self):
        source = self.root / 'build/parallel-guest/patched/generated/dispatch.c'
        source.parent.mkdir(parents=True)
        source.write_bytes(b'x = MEM32(0x00406000);')
        self.assertEqual(self.validate(), self.info)
        self.assertEqual(self.windows(), [])
        with self.assertRaisesRegex(ValueError, r'00406000 .*dispatch\.c:1 is outside'):
            pack.plan(self.images)

    def test_other_inputs(self):
        self.images.append(section('fmodex'))
        other = self.root / 'generated/fmodex/functions_0007.c'
        other.parent.mkdir()
        paths = {0x407000: other, 0x408000: self.root / 'generated/modules.inc',
                 0x409000: self.root / 'android/host/sample.h'}
        for addr, path in paths.items():
            with self.subTest(path=path):
                path.write_bytes(b'x = MEM32(0x%08X);' % addr)
                with self.assertRaisesRegex(ValueError, 'lifted/host source digest differs'):
                    self.validate()
                reads = {}
                self.assertEqual(pack.references(self.images, self.patched, reads), {addr})
                self.assertEqual(reads, {addr: (path, 1)})
                path.unlink()


if __name__ == '__main__':
    unittest.main()
