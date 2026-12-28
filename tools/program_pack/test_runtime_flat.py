"""Check dump and old-pack ingestion without a compiler or game data."""
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import generate
import refresh
import build_program_pack as pack


class RuntimeFlat(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.dumps = self.root / 'dumps'
        self.dumps.mkdir()
        self.old = self.root / 'old.bin'
        self.out = self.root / 'out.bin'
        self.work = self.root / 'work'
        self.work.mkdir()
        self.game = self.root / 'empty'
        self.game.mkdir()
        flat = self.dumps / 'flat.txt'
        flat.write_bytes(b'SSPROG1\norder 1\nframe 1\nvs a\nps b\nmask 0\nalpha 9\nsrgb 407800\nattr 0\ntext 1 1\nvp')
        bad = dict(pack.read_dump(flat)[2], group=0)
        self.good = dict(bad, srgb=0x7800)
        pack.write_pack([self.good, bad, dict(bad, srgb=0x607800, group=2)], self.old)

    def invoke(self, module, *args):
        with patch.object(sys, 'argv', [module.__file__, *map(str, args), '--output', str(self.out)]):
            module.main()
        self.assertEqual(list(pack.read_pack(self.out)), [self.good])

    def test_generate(self):
        with patch.object(generate.subprocess, 'run'):
            self.invoke(generate, self.game, '--work', self.work, '--reuse-packgen',
                        '--pack', self.old, '--dumps', self.dumps)

    def test_refresh(self):
        for stage, key in [('vs', 10), ('ps', 11)]:
            (self.work / f'{stage}_{key:016x}.bin').touch()
        with patch.object(refresh, 'fresh_records', return_value={refresh.state(self.good): self.good}) as fresh:
            self.invoke(refresh, '--work', self.work, '--pack', self.old)
            fresh.assert_called_once_with(self.work.resolve(), [self.good])

    def test_refresh_without_bytecode(self):
        with patch.object(refresh, 'fresh_records', return_value={}):
            self.invoke(refresh, '--work', self.work, '--pack', self.old, '--keep-unavailable')

    def test_direct_pack(self):
        self.invoke(pack, self.dumps, '--predicted', self.dumps, '--keep', self.old)


if __name__ == '__main__':
    unittest.main()
