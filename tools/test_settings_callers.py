"""Offline caller integration. python -I -B -S tools/test_settings_callers.py [source-root]

Exercise the full and incremental lift branches and real compile_one cache
decisions with source fixtures. The emitter and object writer are doubles.
"""
import ast
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import threading
from types import SimpleNamespace
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_settings_wire as wire
from test_generated_accounting import selected, statements, MAIN, LIFT, INCREMENTAL, BUILD
import settings_pipeline as pipeline
from generated_roster import inventory, owners
from settings_accounting import SettingsPlan


def sha(data):
    return hashlib.sha256(data).hexdigest()


class Callers(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not wire.source(29).exists():
            raise unittest.SkipTest('requires generated C fixtures')
        wire.setup_callers()
        cls.report = json.loads((wire.GAME / 'report.json').read_bytes())
        cls.entries = {int(a, 0) for a in cls.report['dispatch_entries']}
        cls.spec = dict(wire.SPEC, sha256=cls.report['original_sha256'])

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.gen = self.root / 'generated'
        self.game = self.gen / 'splitsecond'
        self.game.mkdir(parents=True)
        self.args = SimpleNamespace(scratch_dir=self.gen, input_image=None)
        self.scope = dict(vars(wire), ROOT=self.root, generated=self.gen, output_root=self.gen,
                          directory=self.game, spec=self.spec, args=self.args, functions=self.entries,
                          report=self.report, image_hash=self.report['image_sha256'], x87_requested=None,
                          x87_seen=set(), binary=None, options={})
        (self.game / 'report.json').write_text(json.dumps(self.report))

    def seed(self, u, emitted=False):
        path = self.game / wire.source(u).name
        data = wire.lf(wire.source(u).read_bytes())
        path.write_bytes(wire.emit_sample(u, data) if emitted else data)
        return path

    def test_inventory(self):
        units = inventory(wire.GAME, self.report)
        pipeline.check_roster(self.report, units)
        self.assertEqual(len(units), 725)
        self.assertEqual(sum(len(a) for a, _ in units.values()), 72251)
        self.assertFalse(any(path.name == 'functions_0725.c' for path in units))
        a, b = wire.source(153), wire.source(154)
        for partial in (True, False):
            with self.assertRaisesRegex(ValueError, 'placement'):
                pipeline.check_roster(self.report, {**units, a: units[b]}, partial=partial)
        with self.assertRaisesRegex(ValueError, 'dispatch'):
            pipeline.check_roster(dict(self.report, dispatch_entries=['0x0']), units)

    def test_full_branch(self):
        # Sparse fixture envelope only. Dispatch and placement checked independently above.
        a, b = self.seed(26, True), self.seed(55, True)
        before = a.read_bytes()
        original = b.read_bytes()
        branch = next(n for n in ast.walk(LIFT) if isinstance(n, ast.If)
                      and ast.unparse(n.test) == "spec['name'] == 'splitsecond'"
                      and 'settings_pipeline.full_lift(' in ast.unparse(n.body[-1]))
        def partial(d, report):
            return inventory(d, report, partial=True)
        check = pipeline.check_roster
        with patch.object(pipeline, 'inventory', partial), patch.object(
                pipeline, 'check_roster', lambda r, u: check(r, u, partial=True)):
            b.write_bytes(original.replace(b'D657C4', b'D62EE4'))
            with self.assertRaisesRegex(ValueError, 'QA'):
                statements([branch], self.scope)
            self.assertEqual(a.read_bytes(), before)
            b.write_bytes(original)
            statements([branch], self.scope)
        self.assertIn(b'if (MEM8(ebp + 0x138) == 0)', a.read_bytes())
        self.assertEqual(wire.lf(b.read_bytes()), wire.lf(wire.source(55).read_bytes()))
        for path in (a, b):
            pipeline.check_raw(path, path.read_bytes())

    def test_incremental_branch(self):
        a, b = self.seed(26), self.seed(29)
        old = a.read_bytes(), b.read_bytes()
        self.args.function = [owners(old[0])[0]]
        def collect(binary, records, **kw):
            return None, None, None, {r['address']: None for r in records}, []
        def emit(scratch, imports, decoder, functions, **kw):
            scratch.mkdir(parents=True, exist_ok=True)
            out = scratch / 'replacement_0000.c'
            out.write_bytes(self.replacement)
            return dict(sources=[out.name])
        self.scope.update(emit_functions=emit, collect_functions=collect)
        def run():
            statements(selected(INCREMENTAL, 'import re', 'print('), self.scope)
        self.replacement = old[0].replace(b'D62EE4', b'D62E30')
        with self.assertRaisesRegex(ValueError, 'QA'):
            run()
        self.assertEqual(a.read_bytes(), old[0])
        b.write_bytes(wire.qa.project('splitsecond', b.name, old[1]).output)
        self.replacement = old[0].replace(b'\n', b'\r\n')
        with self.assertRaisesRegex(ValueError, 'regenerate'):
            run()
        self.assertEqual(a.read_bytes(), old[0])
        b.write_bytes(old[1])
        run()
        self.assertEqual(b.read_bytes(), old[1])
        self.assertIn(b'if (MEM8(ebp + 0x138) == 0)', a.read_bytes())
        self.assertEqual(len(pipeline.check_raw(a, a.read_bytes()).reads), 1)
        self.assertNotIn(b'ss_port_qa_value', a.read_bytes())

    def graft(self, u, pc, data):
        line, = [s for s in wire.source(u).read_bytes().splitlines() if ('0x' + pc + ':').encode() in s]
        wrong = line.replace(b'(1);', b'(0);')
        self.assertNotEqual(line, wrong)
        at = data.index(b'    RECOMP_ENTER(')
        bad = data[:at] + wrong + b'\n' + data[at:]
        self.assertEqual(owners(bad), owners(data))
        self.assertEqual(wire.hooks._peer_site(bad.decode(), pc), 'invalid')
        return bad

    def peer_incremental(self, partial):
        # All destinations are temporary. For a full seed, back the untouched
        # empty files with read-only fixture bytes instead of copying 725 TUs.
        self.args.scratch_dir = self.gen if partial else None
        if not partial:
            for name in self.report['sources']:
                (self.game / name).touch()
        read, write = Path.read_bytes, Path.write_bytes

        def contents(path):
            data = read(path)
            if not data and path.parent == self.game and path.suffix == '.c':
                return read(wire.GAME / path.name)
            return data

        def record(path, data):
            if path.parent == self.game:
                writes.append(path.name)
            return write(path, data)

        def collect(binary, records, **kw):
            return None, None, None, {r['address']: None for r in records}, []

        def emit(scratch, imports, decoder, functions, **kw):
            emitted.append(request.name)
            scratch.mkdir(parents=True, exist_ok=True)
            (scratch / 'replacement_0000.c').write_bytes(original)
            return dict(sources=['replacement_0000.c'])

        self.scope.update(emit_functions=emit, collect_functions=collect)
        for u, pc, _, _ in wire.PEERS:
            other = 243 if u == 26 else 26
            for victim in ((19, other) if partial else (19 if u == 26 else 207,)):
                with self.subTest(pc=pc, victim=victim):
                    for n in (19, 26, 207, 243):
                        self.seed(n)
                    damaged = self.game / wire.source(victim).name
                    damaged.write_bytes(self.graft(u, pc, wire.source(victim).read_bytes()))
                    request = self.game / wire.source(other if victim == 19 else u).name
                    original = request.read_bytes()
                    self.args.function = [owners(original)[0]]
                    before = {p: sha(read(p)) for p in self.game.iterdir()}
                    writes, emitted = [], []
                    error = None
                    with patch.object(Path, 'read_bytes', contents), patch.object(Path, 'write_bytes', record):
                        try:
                            statements(selected(INCREMENTAL, 'import re', 'print('), self.scope)
                        except wire.qa.QAError as exc:
                            error = str(exc)
                    self.assertEqual(writes, [], f'{pc} wrote {writes}, requested {request.name}')
                    self.assertEqual(emitted, [])
                    self.assertEqual(before, {p: sha(read(p)) for p in self.game.iterdir()})
                    self.assertIn(damaged.name, error or '')
                    self.assertIn(pc, error)

    def test_peer_sparse_seed(self):
        self.peer_incremental(True)

    def test_peer_full_seed(self):
        self.peer_incremental(False)

    def test_peer_build_original_and_prepared(self):
        for u, pc, _, _ in wire.PEERS:
            for victim in (19, 243 if u == 26 else 26):
                path = wire.source(victim)
                clean = path.read_bytes()
                bad = self.graft(u, pc, clean)
                for stage in ('original', 'prepared', 'unchanged'):
                    with self.subTest(pc=pc, victim=victim, stage=stage):
                        calls = []

                        def pad(_, text):
                            calls.append(text)
                            return (bad if stage == 'prepared' else clean).decode()

                        with self.assertRaisesRegex(wire.qa.QAError, path.name + '.*' + pc):
                            wire.consume(victim, clean if stage == 'prepared' else bad,
                                         pad=None if stage == 'unchanged' else pad)
                        self.assertEqual(len(calls), int(stage == 'prepared'))

    def test_peer_lift_placement(self):
        for u, pc, _, _ in wire.PEERS:
            data = wire.source(u).read_bytes()
            path = wire.source(19)
            for valid in (data, wire.hooks.settings_hooks(data, scopes=False)):
                pipeline.check_raw(wire.source(u), valid)
                with self.assertRaisesRegex(wire.qa.QAError, path.name + '.*' + pc):
                    pipeline.check_raw(path, valid)
            bad = self.graft(u, pc, path.read_bytes())
            with self.assertRaisesRegex(wire.qa.QAError, path.name + '.*' + pc):
                pipeline.adapt_unit(self.spec, path, owners(bad), bad,
                                    lambda *_: self.fail('adapter saw an ambiguous original'))

    def test_cache_decisions(self):
        game = self.game
        files = [self.seed(i) for i in (29, 208)]
        out = self.root / 'out/test.so'
        writes = []
        def write(argv, **kwargs):
            writes.append(Path(argv[-3]).read_bytes())
            Path(argv[-1]).write_bytes(b'test object')
            Path(argv[-5]).write_text('')
            return SimpleNamespace(returncode=0, stderr='')
        program = SimpleNamespace(x87_texts={}, call_facts={'splitsecond': None})
        self.scope.update(CLANG='unused', whole_program_lock=threading.Lock(),
                          whole_program=lambda: program, x87_split=True, lifted_key=b'test',
                          base_digest=b'base', out=out, included_files=lambda *_: [],
                          subprocess=SimpleNamespace(run=write), sha=lambda p: sha(p.read_bytes()))
        self.args.__dict__.update(rebuild=False, shared=False, native_math=False, no_fast_rep_movs=False,
                                  keep_dead_debug_prints=False, pgo_allow_stale=False)
        jobs = [(p, []) for p in files] + [(files[1], ['-DRECOMP_X87_LEAN'])]
        workers = selected(MAIN, 'native_applied =', 'monitor =')
        statements([n for n in workers if not isinstance(n, ast.For)], self.scope)
        def run(reverse):
            plan = SettingsPlan(self.root, self.gen, out.parent, files,
                                {p: sha(p.read_bytes()) for p in files}, wire.X87_SPLIT_TUS)
            self.scope['settings_plan'] = plan
            plan.validate(jobs)
            with patch.dict(sys.modules, lift_splitsecond=SimpleNamespace(hook_pad_labels=wire.hook_pad_labels)):
                for job in reversed(jobs) if reverse else jobs:
                    obj, reused, result = self.scope['compile_one'](job)
                    plan.accept(job, obj, result)
            return plan.counts()
        counts = run(False)
        self.assertEqual(len(writes), 3)
        self.assertEqual(counts['qa:00D62EE4'], 6)
        self.assertEqual(counts['qa:00D62E30'], 2)
        self.assertEqual(sum(x.count(b'ss_port_qa_value(6)') for x in writes), 8)
        stamp = out.parent / 'obj/generated/splitsecond/functions_0029.json'
        prior = json.loads(stamp.read_bytes())
        quick = sha(b'testgenerated/splitsecond/functions_0029.c[]')
        stamp.write_text(json.dumps(dict(prior, quick=quick, matches={'qa:00D62EE4': 90})))
        self.assertEqual(run(True), counts)
        self.assertEqual(len(writes), 3)
        self.assertNotIn('matches', json.loads(stamp.read_bytes()))
        files[0].write_bytes(writes[0])
        with self.assertRaisesRegex(ValueError, 'regenerate'):
            run(False)
        self.assertEqual(len(writes), 3)


if __name__ == '__main__':
    unittest.main()
