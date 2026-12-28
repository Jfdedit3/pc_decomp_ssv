"""Compiled-only references and dispatch-entry reads cannot silently lose image data."""
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import pack_images as pack


class Fixture:
    base=0x10000000; size=0x10000
    name='fmodex'; code=[('.text',base,size,0,0x20)]
    keep=[[base+0x100,base+0x110]]
    file='fixture.dll'; data=b'\x90'*size; sections=code
    def in_code(self, value): return self.base <= value < self.base+self.size
    def u32(self, value): return 0


class ImageGuards(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name)
        for folder in ('generated/fmodex','android/host','compiled'):
            (self.root/folder).mkdir(parents=True,exist_ok=True)
        self.source=self.root/'compiled/only.c'

    def scan(self):
        reads={}
        with patch.object(pack,'ROOT',self.root):
            constants=pack.references([Fixture()],self.root/'compiled',reads)
        return constants,reads

    def test_compiled_only(self):
        self.source.write_text('void sub_10000100(void) { int x = MEM32(0x10000200u); }')
        constants,reads=self.scan()
        self.assertIn(0x10000200,constants);self.assertIn(0x10000200,reads)
        with self.assertRaisesRegex(ValueError,'10000200.*outside kept ranges'):
            pack.validate_reads([Fixture()],reads)

    def test_dispatch_entry_is_data(self):
        self.source.write_text('int x = MEM32(0x10000110u);')
        _,reads=self.scan()
        with self.assertRaisesRegex(ValueError,'10000110.*outside kept ranges'):
            pack.validate_reads([Fixture()],reads)

    def test_plan_refuses_dispatch_entry_read(self):
        self.source.write_text('int x = MEM32(0x10008000u);')
        with patch.object(pack,'ROOT',self.root), patch.object(pack,'dispatch_entries',return_value={0x10008000}), patch.object(pack,'input_tables',return_value=[]):
            with self.assertRaisesRegex(ValueError,'10008000.*outside kept ranges'):
                pack.plan([Fixture()],self.root/'compiled')

    def test_plan_keeps_compiled_constant(self):
        self.source.write_text('int x = MEM32(0x10008000u);')
        image=Fixture()
        with patch.object(pack,'ROOT',self.root), patch.object(pack,'dispatch_entries',return_value=set()), patch.object(pack,'input_tables',return_value=[]):
            pack.plan([image],self.root/'compiled')
        self.assertTrue(any(a<=0x10008000 and b>=0x10008004 for a,b in image.keep))

    def test_read_width(self):
        self.source.write_text('int x = MEM32(0x1000010Fu);')
        with self.assertRaisesRegex(ValueError,'outside kept ranges'):
            pack.validate_reads([Fixture()],self.scan()[1])

    def test_kept_and_inline_comment(self):
        self.source.write_text('int x; /* comment */ x = MEM32(0x10000100u);')
        reads=self.scan()[1];self.assertIn(0x10000100,reads)
        pack.validate_reads([Fixture()],reads)

    def test_comments_offsets_labels(self):
        self.source.write_text('/* MEM32(0x10000200u); */\nint x=MEM32(eax - 0x10000200u);\nL_10000200:;')
        self.assertEqual(self.scan()[1],{})


if __name__=='__main__':unittest.main()
