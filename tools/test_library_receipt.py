"""Prepared invalid libraries/trees must fail the same guard used by the APK builder."""
import hashlib
import json
from pathlib import Path
import tempfile
import unittest
import library_receipt as receipt


class ReceiptTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        for folder in ('config', 'generated/fmodex', 'android/host', 'android/runtime', 'tools', 'build/patched'):
            (self.root/folder).mkdir(parents=True, exist_ok=True)
        for name in ('modules', 'call_flags'):
            (self.root/f'config/{name}.json').write_text('{}')
        self.source = self.root/'generated/fmodex/functions_0000.c'
        self.source.write_text('void sub_10000000(void) {}')
        self.host = self.root/'android/host/core.c'; self.host.write_text('int host;')
        self.compiled = self.root/'build/patched/a.c'; self.compiled.write_text('int compiled;')
        self.library = self.root/'build/libsplitsecond.so'; self.library.write_bytes(b'prepared library fixture')
        self.info = dict(sha256=hashlib.sha256(self.library.read_bytes()).hexdigest(), image_audit=False,
                         source_sha256=receipt.source_digest(self.root), compiled_sha256=receipt.compiled_digest(self.library.parent/'patched'))
        self.save()

    def save(self):
        self.library.with_suffix('.json').write_text(json.dumps(self.info))

    def valid(self, full=False):
        return receipt.validate(self.library, full, root=self.root)

    def test_valid(self): self.valid()
    def test_missing(self):
        self.library.with_suffix('.json').unlink()
        with self.assertRaisesRegex(ValueError, 'receipt is missing'): self.valid()
    def test_unreadable(self):
        self.library.with_suffix('.json').write_text('{')
        with self.assertRaisesRegex(ValueError, 'receipt is unreadable'): self.valid()
    def test_incomplete(self):
        del self.info['image_audit']; self.save()
        with self.assertRaisesRegex(ValueError, 'receipt is incomplete'): self.valid()
    def test_library(self):
        self.library.write_bytes(b'foreign library')
        with self.assertRaisesRegex(ValueError, 'library SHA-256 differs'): self.valid()
    def test_audit(self):
        self.info['image_audit']=True; self.save()
        with self.assertRaisesRegex(ValueError, 'requires --full-images'): self.valid()
        self.valid(full=True)
    def test_lifted(self):
        self.source.write_text('void sub_10000000(void) { int changed; }')
        with self.assertRaisesRegex(ValueError, 'lifted/host source digest differs'): self.valid()
    def test_host(self):
        self.host.write_text('int changed;')
        with self.assertRaisesRegex(ValueError, 'lifted/host source digest differs'): self.valid()
    def test_hook(self):
        (self.root/'tools/guest_address.py').write_text('changed = True')
        with self.assertRaisesRegex(ValueError, 'lifted/host source digest differs'): self.valid()
    def test_compiled(self):
        self.compiled.write_text('int changed;')
        with self.assertRaisesRegex(ValueError, 'compiled source digest differs'): self.valid()


if __name__ == '__main__': unittest.main()
