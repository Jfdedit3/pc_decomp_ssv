"""Offline. Run this file directly. Add --fixtures ROOT for real generated
C (read only), --roster for all 725, --baseline for pinned old caller probes.
No driver imports, code generation, compiler, game or external processes.
"""
import argparse
from collections import Counter
from dataclasses import FrozenInstanceError
from hashlib import sha256
import json
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import settings_qa_contract as qa

MODULE = 'splitsecond'
HEADER = b'#define RECOMP_GENERATED_CODE\n#include "functions.h"\n'
FIXTURES = None
ROSTER = BASELINE = False
UNITS = (19, 25, 26, 27, 28, 29, 35, 55, 207, 208, 209, 213, 243, 263)
ALIASES = ('D62B80', 'D62E30', 'D70B80', 'D62EE4')


def name(u):
    return f'functions_{u:04d}.c'


def splice(data, span, value):
    a, b = span
    return data[:a] + value + data[b:]


def observe(u, data):
    return qa.observe(MODULE, name(u), data)


class Standalone(unittest.TestCase):
    def test_inventory(self):
        sites = qa.SITES
        self.assertEqual(len(sites), 23)
        self.assertEqual(len({(s.owner, s.pc) for s in sites}), 23)
        self.assertEqual(len({s.pc for s in sites}), 20)
        self.assertEqual(Counter(s.key for s in sites), {0: 2, 1: 1, 2: 1, 3: 1, 4: 1, 5: 1, 6: 16})
        self.assertEqual([sum(s.address == a for s in sites) for a in ALIASES], [1, 2, 4, 11])
        self.assertEqual([(s.owner, s.pc, s.role) for s in sites if not s.key],
                         [('0077ABB0', '0077ABEA', 'cmp:bl'), ('0077AF70', '0077B09F', 'cmp:0')])
        self.assertEqual(Counter(s.width for s in sites), {8: 21, 32: 2})

    def test_raw_identity(self):
        data = HEADER + b'/* ss_port_qa_value(0) */\nchar *s = "ss_port_qa_value(6)";\n'
        data += b'// MEM8(0xD62EE4)\n/* words 0x0077ABEA: cmp */\n'
        record = observe(19, data)
        self.assertEqual(record.reads, ())
        self.assertEqual(record.sha256, sha256(data).hexdigest())
        with self.assertRaises(FrozenInstanceError):
            record.destination = name(25)
        self.assertEqual(qa.validate_output(MODULE, name(19), data, data).raw, record)
        with self.assertRaises(qa.QAError):
            qa.validate_output(MODULE, name(19), data + b'\n', data)
        with self.assertRaises(qa.QAError):
            observe(19, data.decode())

    def test_negative_units(self):
        for bad in (b'ss_port_qa_value(6);', b'ss_port_qa_value /* gap */ (0);',
                    b'ss_port_qa_\\\nvalue(0);', b'ss_port_progress_begin();',
                    b'extern uint32_t ss_port_qa_value(int);', b'/* 0x0077B09F: detached */',
                    b'void sub_0077ABB0(void) {}', b'void sub_0077ABB0() {}',
                    b'RECOMP_ENTER(0x0077ABB0u);',
                    b'x = MEM8(0xD62EE4);', b'if (0) x = MEM32 (0x00d62e30u);',
                    b'x = MEM8(' + str(0xD62B80).encode() + b');',
                    b'#if 0\n#endif\n', b'/* unfinished'):
            with self.subTest(bad=bad), self.assertRaises(qa.QAError):
                observe(19, HEADER + bad)
        for module, dest in [('other', name(19)), (MODULE, '../' + name(19)),
                             (MODULE, name(725)), (MODULE, 'functions_19.c')]:
            with self.assertRaises(qa.QAError):
                qa.observe(module, dest, HEADER)

    def test_writes_and_pushes(self):
        data = HEADER + b''.join(f'MEM8(0x{a}) = (uint8_t)(LO8(eax));\n'.encode()
                                 for a in ('D62B80', 'D62E30', 'D62EE4'))
        self.assertEqual(qa.project(MODULE, name(213), data).output, data)
        with self.assertRaises(qa.QAError):
            observe(213, data.replace(b'LO8(eax)', b'0'))
        self.assertFalse(observe(574, HEADER + b'PUSH32(esp, 0x00D62B80u);\n').reads)

    def test_cmp_fragment(self):
        # Deliberately too small for a complete owner. Exercise the local
        # executable and marker checks but never grant this fragment credit.
        site = next(s for s in qa.SITES if s.pc == '0048680D')
        data = (b'L_0048680D:\n/* cmp MEM8(0xD62EE4), 0 */ '
                b'/* 0x0048680D: cmp byte ptr [0xd62ee4], 0 */\n\n/* prose */\n'
                b'_flag_a = (uint32_t)(MEM8(0xD62EE4)) << 24; _flag_b = (uint32_t)(0) << 24;\n'
                b'_cf = (uint32_t)CMP_B(_flag_a, _flag_b);\n_flag_k = FK_NARROW(FK_CMP, 24);\n'
                b'if (CMP_EQ(_flag_a, _flag_b)) goto L_0048681B;\nL_00486816:\n')

        def check(data):
            code, marks, cmps = qa._mask(data, '')
            return qa._check_role(site, code, (0, len(code)), qa._LITERAL.search(code),
                                  marks[0], cmps[0], False, '')

        self.assertEqual(data[slice(*check(data).span)], b'MEM8(0xD62EE4)')
        for old, new in [(b'cmp byte', b'test byte'), (b'CMP_EQ', b'CMP_NE'),
                         (b'D62EE4', b'D62B80'), (b'_flag_a =', b'if (0) _flag_a ='),
                         (b'L_00486816:', b'L_00486817:')]:
            with self.assertRaises(qa.QAError):
                check(data.replace(old, new))
        with self.assertRaises(qa.QAError):
            observe(29, HEADER + data)


class Fixtures(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if FIXTURES is None:
            raise unittest.SkipTest('use --fixtures ROOT for real C inputs')
        cls.generated = FIXTURES / 'generated/splitsecond'
        cls.data = {u: (cls.generated / name(u)).read_bytes()
                    for u in (*UNITS, 574, 575, 576, 580, 590)}
        cls.raw = {u: observe(u, data) for u, data in cls.data.items()}
        cls.pairs = [(name(u), cls.data[u]) for u in UNITS]
        cls.stages = {u: qa.project(MODULE, name(u), data) for u, data in cls.data.items()}

    def test_coverage(self):
        observations = qa.observe_all(MODULE, reversed(self.pairs))
        self.assertEqual(sum(len(o.reads) for o in observations), 23)
        self.assertEqual(sum(len(o.progress) for o in observations), 9)
        for u, p in self.stages.items():
            self.assertEqual(p.raw, self.raw[u])
            self.assertEqual(p.sha256, sha256(p.output).hexdigest())
            self.assertEqual(p.output.count(b'ss_port_progress_begin();'), len(p.raw.progress))
            for read, span in zip(p.raw.reads, p.call_spans, strict=True):
                self.assertEqual(self.data[u][slice(*read.span)], read.site.operand)
                self.assertEqual(p.output[slice(*span)], f'ss_port_qa_value({read.site.key})'.encode())
            if not p.raw.reads:
                self.assertEqual(p.output, self.data[u])

    def test_fold(self):
        flags = json.loads((FIXTURES / 'config/call_flags.json').read_bytes())['splitsecond']
        report = json.loads((self.generated / 'report.json').read_bytes())
        facts = {'all': {int(a, 0) for a in report['dispatch_entries']},
                 'jumps': {}, 'never': range(0x01181000, 0x01E18000), 'bodies': set(),
                 'in': set(flags['in']), 'out': set(flags['out'])}
        for mode in (None, facts):
            for u, data in self.data.items():
                p = qa.project(MODULE, name(u), data, fold=True, facts=mode)
                self.assertEqual(p.raw, self.raw[u])
                self.assertEqual([r.site for r in p.raw.reads], [r.site for r in p.before.reads])
                self.assertEqual(p.output.count(b'ss_port_qa_value(0)'), 2 if u == 209 else 0)
            qa.validate_output(MODULE, name(209), self.data[209],
                               qa.project(MODULE, name(209), self.data[209], fold=True,
                                          facts=mode).output, fold=True, facts=mode)
        with self.assertRaisesRegex(qa.QAError, 'consumer'):
            qa.project(MODULE, name(209), self.data[209], fold=True,
                       facts=dict(facts, jumps={0x773870: 0x7736C0}))

    def test_implanted_and_aliases(self):
        planted = aliases = adjusted = 0
        for u, rec in self.raw.items():
            for read in rec.reads:
                data, s = self.data[u], read.site
                bad = splice(data, read.span, f'ss_port_qa_value({s.key})'.encode())
                with self.assertRaisesRegex(qa.QAError, 'adapted or mixed'):
                    observe(u, bad)
                planted += 1
                if s.key != 6:
                    continue
                for other in ALIASES:
                    if other != s.address:
                        bad = splice(data, read.span, f'MEM8(0x{other})'.encode())
                        with self.assertRaises(qa.QAError):
                            observe(u, bad)
                        aliases += 1
                if s.pc in ('0047360E', '007749D0'):
                    other = b'D62E30' if u == 25 else b'D62B80'
                    a = s.address.encode()
                    bad = data.replace(a, other, 2).replace(a.lower(), other.lower(), 1)
                    with self.assertRaises(qa.QAError):
                        observe(u, bad)
                    adjusted += 1
        self.assertEqual((planted, aliases, adjusted), (23, 48, 2))

    def test_separators(self):
        for nl in (b'\n', b'\r\n'):
            data = self.data[209].replace(b'\r\n', b'\n').replace(b'\n', nl)
            for pc in (b'0077ABEA', b'0077B09F'):
                i = data.index(nl, data.index(b'/* 0x' + pc + b':')) + len(nl)
                data = data[:i] + nl + ' /* ordinary café */'.encode() + nl + data[i:]
            for fold in (False, True):
                p = qa.project(MODULE, name(209), data, fold=fold)
                self.assertEqual(p.output.count(b'ss_port_qa_value(0)'), 2)
                self.assertEqual(p.raw.sha256, sha256(data).hexdigest())
                self.assertNotEqual(p.raw.sha256, self.raw[209].sha256)
                self.assertEqual(p.output.count('ordinary café'.encode()), 2)

    def test_role_swap(self):
        # Two complete owner bodies share a PC, read address and key. Leave
        # both headers, entry tags, physical placements and counts intact.
        pair = [(28, b'004852F0'), (29, b'004867D0')]
        pieces = []
        token = b'RECOMP_ENTER(0x'
        for u, owner in pair:
            data = self.data[u]
            i = data.index(token + owner) + len(token) + len(owner)
            j = data.index(b'\n}', i)
            pieces.append((data[:i], data[i:j], data[j:]))
        for k, (u, _) in enumerate(pair):
            prefix, _, suffix = pieces[k]
            bad = prefix + pieces[1 - k][1] + suffix
            self.assertEqual(bad.count(b'MEM8(0xD62EE4)'), self.data[u].count(b'MEM8(0xD62EE4)'))
            with self.assertRaisesRegex(qa.QAError, 'executable changed'):
                observe(u, bad)

    def test_damage(self):
        cases = [
            (29, b'0048680D:', b'0077B09F:'), (29, b'0x0048680D:', b'0x0048680E:'),
            (29, b'0x0048680D:', b'0x0048680D: detached */ /* 0x0077B09F:'),
            (29, b'0x0048680D:', b'0x0048680D: detached */ /* 0x0048680D:'),
            (29, b'RECOMP_BACKEDGE();', b''), (25, b'MEM32(esp + 0x1C) = ebx;', b''),
            (25, b'RECOMP_ENTER(0x004735C0u);', b'RECOMP_ENTER(0x004735C1u);'),
            (25, b'L_004735F5:', b'L_004735F6:'),
            (209, b'goto L_0077ABFF;', b'goto L_0077ABF8;'),
            (209, b'goto L_0077B0B7;', b'goto L_0077B0AF;'),
            (209, b'ecx, MEM8(ebx + ebp * 8 + 0x4)', b'ecx, MEM8(ebx + ebp * 4 + 0x4)'),
            (209, b'sub_00773870);', b'sub_007736C0);'),
            (209, b'sub_007736C0);', b'sub_00773870);'),
            (209, b'ebx = 0;', b'ebx = 1;'),
            (209, b'LO8(ebx)) << 24;', b'LO8(eax)) << 24;'),
            (35, b'_xmm[0].u64[1] = 0;', b'_xmm[0].u64[1] = 1;'),
            (35, b'_xmm[0].u64[0] = MEM32(0xD0D0A8)', b'_xmm[1].u64[0] = MEM32(0xD0D0A8)'),
            (35, b'goto L_004AFA09;', b'goto L_004AFA03;'),
        ]
        for u, old, new in cases:
            with self.subTest(old=old):
                self.assertIn(old, self.data[u])
                with self.assertRaises(qa.QAError):
                    observe(u, self.data[u].replace(old, new))
        for read in self.raw[209].reads[-2:]:
            data = self.data[209]
            pos = data.rindex(b'_flag_a =', 0, read.span[0])
            for old, new in [(b'MEM8(', b'MEM32('), (b'CMP_EQ', b'CMP_NE'),
                             (b'_flag_a =', b'if (0) _flag_a ='), (b' << 24', b' << 16')]:
                with self.assertRaises(qa.QAError):
                    observe(209, data[:pos] + data[pos:].replace(old, new, 1))

    def test_placement(self):
        for u, v in ((25, 208), (208, 25), (29, 19), (19, 29)):
            with self.assertRaises(qa.QAError):
                observe(u, self.data[v])
        data = self.data[208]
        start = data.index(b'void sub_007749D0(void)')
        body = data[start:data.index(b'\n}', start) + 2]
        for extra in (body, body.replace(b'D62E30', b'D62EE4')):
            for bad in (data + b'\n' + extra, extra + b'\n' + data):
                with self.assertRaises(qa.QAError):
                    observe(208, bad)
        for extra in ([(name(208), data)], [(name(18), HEADER + b'ss_port_qa_value(6);')]):
            for seq in (extra + self.pairs, self.pairs + extra):
                with self.assertRaises(qa.QAError):
                    qa.observe_all(MODULE, seq)
        with self.assertRaises(qa.QAError):
            qa.observe_all(MODULE, self.pairs[2:])

    def test_output_binding(self):
        p = self.stages[209]
        def validate(data, output):
            return qa.validate_output(MODULE, name(209), data, output)
        self.assertEqual(validate(self.data[209], p.output), p)
        with self.assertRaisesRegex(qa.QAError, 'adapted or mixed'):
            validate(p.output, p.output)
        with self.assertRaises(qa.QAError):
            validate(self.data[209] + b'\n', p.output)
        for old, new in [(b'ss_port_qa_value(0)', b'ss_port_qa_value(6)'),
                         (b'ss_port_progress_end();', b''),
                         (b'sub_0077ABB0_progress();', b'sub_0077AF70_progress();'),
                         (b'extern uint32_t ss_port_qa_value(int);', b''),
                         (b'sub_007736C0);', b'sub_00773870);')]:
            self.assertIn(old, p.output)
            with self.assertRaisesRegex(qa.QAError, 'output differs'):
                validate(self.data[209], p.output.replace(old, new, 1))

    def test_roster(self):
        if not ROSTER:
            self.skipTest('use --roster for complete reported source scan')
        listing = json.loads((self.generated / 'report.json').read_bytes())['sources']
        self.assertEqual(listing, [name(i) for i in range(725)])
        obs = qa.observe_all(MODULE, ((n, (self.generated / n).read_bytes()) for n in listing))
        self.assertEqual((len(obs), sum(len(o.reads) for o in obs)), (725, 23))

    def test_baseline_red(self):
        if not BASELINE:
            self.skipTest('use --baseline with pinned old tools')
        tools = FIXTURES / 'tools'
        self.assertEqual(sha256((tools / 'port_settings_hooks.py').read_bytes()).hexdigest(),
                         '7e681489096478d9a545cf358eca284224219fb73a89de82f2c26cb41196d374')
        from port_settings_hooks import settings_hooks, check_matches

        # Only the two exact settings statements. No build/lift imports.
        def statement(file, n, expected):
            line = (tools / file).read_text(encoding='utf-8').splitlines()[n - 1]
            self.assertEqual(line.partition('#')[0].strip(), expected)
            return compile(expected, file, 'exec')

        lift = statement('lift_splitsecond.py', 343, 'text = settings_hooks(text, scopes=False)')
        build = statement('build_android.py', 747,
                          'transformed = settings_hooks(transformed, matches=matches)')

        def first(data):
            d = dict(text=data.decode().replace('\r\n', '\n'), settings_hooks=settings_hooks)
            exec(lift, d)
            return d['text'].encode().replace(b'\n', b'\r\n' if b'\r\n' in data else b'\n')

        def last(data):
            d = dict(transformed=data, settings_hooks=settings_hooks, matches=Counter())
            exec(build, d)
            return d['transformed'], d['matches']

        fresh = {u: last(self.data[u])[1] for u in UNITS}
        total = sum(fresh.values(), Counter())
        prior = first(self.data[29])
        for counts, n in [(total, 23), (total - fresh[29] + last(prior)[1], 17),
                          (total + fresh[208], 25)]:
            check_matches(counts)
            self.assertEqual(sum(v for k, v in counts.items() if k.startswith('qa:')), n)
        with self.assertRaisesRegex(qa.QAError, 'adapted or mixed'):
            observe(29, prior)
        for u, other in ((25, b'D62E30'), (208, b'D62B80')):
            read = self.raw[u].reads[0]
            bad = splice(self.data[u], read.span, b'MEM8(0x' + other + b')')
            self.assertEqual(first(self.data[u]), first(bad))
            with self.assertRaises(qa.QAError):
                qa.validate_output(MODULE, name(u), bad, self.stages[u].output)
        for u, pc, insert in [(29, b'0048680D', b'/* 0x0077B09F: detached */'),
                              (209, b'0077ABEA', b''), (209, b'0077B09F', b'/* harmless */')]:
            data = self.data[u]
            i = data.index(b'\n', data.index(b'/* 0x' + pc + b':')) + 1
            changed = data[:i] + insert + b'\n' + data[i:]
            out, counts = last(changed)
            self.assertEqual(counts, fresh[u])
            self.assertEqual(out.count(b'ss_port_qa_value(0)'), 1)
            with self.assertRaises(qa.QAError):
                qa.validate_output(MODULE, name(u), changed, out)
        # Exact agreement with the old hook on untouched QA-only fixtures.
        for u in set(UNITS) - {26, 27, 243}:
            self.assertEqual(last(self.data[u])[0], self.stages[u].output)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--fixtures', type=Path)
    parser.add_argument('--roster', action='store_true')
    parser.add_argument('--baseline', action='store_true')
    args, rest = parser.parse_known_args()
    FIXTURES, ROSTER, BASELINE = args.fixtures, args.roster, args.baseline
    if FIXTURES:
        sys.path.insert(0, str(FIXTURES.resolve() / 'tools'))
    elif ROSTER or BASELINE:
        parser.error('--fixtures ROOT required with --baseline or --roster')
    unittest.main(argv=[sys.argv[0], *rest])
