"""Offline D39B source regression. Run python -I -B tools/test_settings_d39b.py [source-root].

Exercise the hook and this checkout's lift, build and physical count statements.
The optional root supplies unchanged helper modules, call flags and generated C.
"""
import ast
from collections import Counter
from functools import cache
from itertools import product
import json
from pathlib import Path
import re
import sys
import tempfile

HERE = Path(__file__).resolve().parent
G = 'guard:0047D39B'
X = 'invalid:0047D39B'
H = 'text:0047CDAC'
HEAD = 'void sub_0047D290(void) {'
GUARD = 'if (MEM32(edi + 0x80) != 0xFFFFFFFFu) '
DISP = 'if (MEM32_D(edi, 128) != 0xFFFFFFFFu) '
MODES = ('plain', 'retained', 'partial', 'configured')
PEERS = (19, 25, 26, 28, 29, 35, 55, 207, 208, 209, 213, 243, 263)


def once(text, old, new):
    assert text.count(old) == 1, old
    return text.replace(old, new)


def wrap(text):
    line, = [s for s in text.splitlines() if s.startswith('    MEM8') and '0x0047D39B:' in s]
    return once(text, line, '    ' + GUARD + line[4:])


def heading(text, nl):
    inc = '#include "functions.h"' + nl
    text = once(text, inc, inc + 'extern uint32_t ss_port_qa_value(int);' + nl)
    at = text.rindex('RECOMP_CALL', 0, text.index('0x0047CDAC:'))
    return text[:at] + 'if (ss_port_qa_value(6)) eax = MEM32(edi + 0xC) + 1;' + nl + '    else ' + text[at:]


def check_path(text, mode, guard):
    rows = [s.partition('/*')[0].strip() for s in text.splitlines()]
    start = rows.index('L_0047D397:')
    folded = mode != 'plain'
    field = 'MEM8_D(edi, 132)' if folded else 'MEM8(edi + 0x84)'
    suffix = '_SN' if mode == 'configured' else '_S' if folded else ''
    assert rows[start-4:start] == [
        f'_flag_a = (uint32_t)({field}) << 24; _flag_b = (uint32_t)(0) << 24;',
        '_cf = (uint32_t)CMP_B(_flag_a, _flag_b);',
        '_flag_k = FK_NARROW(FK_CMP, 24);',
        'if (CMP_NE(_flag_a, _flag_b)) goto L_0047D459;',
    ]
    assert rows[start+1:start+7] == [
        ('_sp = RECOMP_PTR(esp); PUSH32_S(-4, ' if folded else 'PUSH32(esp, ') + '0xFFFFFFFFu);',
        'ecx = ebx;', guard + field + ' = (uint8_t)(1);',
        f'RECOMP_CALL{suffix}(' + ('-8, ' if folded else '') + 'sub_004564E0);',
        'RECOMP_FLAGS_IN();', 'ecx = MEM32(0xD62AF8);',
    ]
    skip = rows.index('L_0047D459:')
    assert start < rows.index('L_0047D43E:') < skip
    assert rows[skip+4:skip+8] == [
        f'RECOMP_CALL{suffix}(' + ('-12, ' if folded else '') + 'sub_00451CC0);',
        'RECOMP_FLAGS_IN();', 'RECOMP_BACKEDGE();', 'goto L_0047D43E;',
    ]


def run(root, scratch):
    sys.path[:0] = [str(HERE), str(root / 'tools')]
    from port_settings_hooks import check_matches, settings_hooks
    from settings_accounting import SettingsPlan, digest
    import test_settings_wire as wire
    import guest_address

    wire.setup_callers()
    # The repeat and fragment cases exercise the precise hook statement.
    # Previously projected text cannot be re-admitted as a raw build input.
    rewrite, = [n for n in wire.COMPILE if isinstance(n, ast.If) and ast.unparse(n.test) == 'rewritten']
    hook, = [n for n in ast.walk(rewrite) if isinstance(n, ast.Assign)
             and ast.unparse(n).startswith('transformed = settings_hooks(')]
    gate, = [n for n in wire.MAIN if isinstance(n, ast.If)
             and ast.unparse(n.body[0]).startswith('check_native_applied(')]
    count, = [n for n in gate.body if ast.unparse(n).startswith('check_matches(')]

    def lift(text):
        return wire.apply_host_adapter(wire.SPEC, 0, text)

    def final(data, sink=None):
        env = dict(projected=data, matches={} if sink is None else sink, settings_hooks=settings_hooks)
        wire.statements([hook], env)
        return env['transformed'], Counter(env['matches'])

    @cache
    def physical(size):
        # One distinct synthetic unsplit file per supplied map. Keep actual
        # validation, observation, collection, re-reads and final aggregation.
        gen = scratch / 'generated'
        game = gen / 'splitsecond'
        obj = scratch / 'obj/generated/splitsecond'
        for folder in (game, obj):
            folder.mkdir(parents=True, exist_ok=True)
        paths = [game / f'functions_{n:04}.c' for n in range(size)]
        for p in paths:
            p.touch()
            (obj / p.with_suffix('.o').name).touch()
        plan = SettingsPlan(scratch, gen, scratch, paths, {p: digest(b'') for p in paths}, ())
        plan.validate([(p, []) for p in paths])
        return plan, paths, obj

    def accepts(*maps):
        plan, paths, obj = physical(len(maps))
        plan.results.clear()
        for p, hits in zip(paths, maps, strict=True):
            result = plan.observe(p, False, b'', b'', b'', b'', hits, p, b'')
            plan.accept((p, []), obj / p.with_suffix('.o').name, result)
        try:
            wire.statements([count], dict(settings_plan=plan, check_matches=check_matches))
        except RuntimeError as err:
            assert G in str(err), err
            return False
        return True

    def source(n):
        return (root / f'generated/splitsecond/functions_{n:04}.c').read_text(encoding='utf-8')

    unit = source(27)
    owner = unit[unit.index(HEAD):unit.index('\n}', unit.index(HEAD)) + 2]
    prior = wrap(owner)
    lines = owner.splitlines()
    at = lines.index('L_0047D397:')
    title = unit[unit.index('L_0047CD7B:'):unit.index('0x0047CDCD:')]
    cfg = json.loads((root / 'config/call_flags.json').read_bytes())['splitsecond']

    def facts(mode):
        if mode == 'plain':
            return False
        sample = title if mode == 'partial' else owner + title
        selected = {int(s, 16) for s in re.findall(r'RECOMP_CALL\(sub_([A-F0-9]+)\)', sample)}
        facts = dict(all=selected, bodies=selected, jumps={}, never=range(0x1181000, 0x1e18000))
        if mode != 'retained':
            facts.update({k: set(cfg[k]) for k in ('in', 'out')})
        return facts

    def prepare(text, mode):
        return text.encode() if mode == 'plain' else guest_address.fold(text.encode(), facts(mode))

    peers = [wire.consume(n, source(n).encode())[1] for n in PEERS]
    other = sum(peers, Counter({H: 1}))
    assert not other[G] and len(other) == 21 and accepts(other, {G: 1})
    assert sum(v for k, v in other.items() if k.startswith('qa:')) == 23
    assert sum(v for k, v in other.items() if k.startswith('progress:')) == 9
    totals, failures = Counter(), Counter()

    def check(group, passed):
        totals[group] += 1
        if not passed:
            failures[group] += 1

    def refused(text, scopes):
        try:
            if scopes:
                settings_hooks(text)
            else:
                lift(text)
        except RuntimeError as err:
            return G in str(err)
        return False

    def build_refused(text, mode='plain'):
        try:
            wire.consume(27, text.encode(), facts(mode))
        except wire.qa.QAError as err:
            return 'functions_0027.c' in str(err) and G in str(err)
        return False

    for value in (0, 2, -1, True, 1.0, '1'):
        try:
            check_matches(dict(other, **{G: value}))
        except RuntimeError as err:
            check('invalid count', G in str(err))
        else:
            check('invalid count', False)
    check('invalid count', not accepts(other, {G: 1}, {X: 1}))
    check('invalid count', not accepts(other, {G: 1}, {G: 1}))

    def stub(*body, head=HEAD.replace('290', '291')):
        return '\n'.join([head, *lines[1:7], *body, *lines[-2:]])

    annotation = lines[at+3].partition('/*')[2]
    pc = '/*' + annotation
    splice = '\\\n'
    bad = {}
    for key, base, token in (
            ('head', stub(head=HEAD), 'sub_'), ('enter', stub(lines[7]), 'RECOMP_ENTER'),
            ('label290', stub(lines[9]), 'L_'), ('label397', stub(lines[at]), 'L_'),
            ('label459', stub('L_0047D459:'), 'L_')):
        bad[key] = base
        for side, replacement in (('before', splice + '_'), ('after', '_' + splice)):
            bad[key + ' ' + side] = once(base, token, token.replace('_', replacement))
    bad.update({
        'pc splice': stub(pc.replace('39B:', '39' + splice + 'B:')),
        'pc space': stub(pc.replace('39B:', '39 B:')),
        'pc': stub(pc), 'colon space': stub(pc.replace('B:', 'B :')),
        'comment head': stub(head=HEAD.replace(') {', ')/**/{')),
        'interrupted head': stub(head=HEAD.replace('0047', '00/**/47')),
        'truncated PC': stub('    /* 0x0047D39B'),
        'comment enter': stub(lines[7].replace('ENTER(', 'ENTER/**/(')),
        'comment label': stub('L_0047D290/**/:', '    return;'),
        'bypass': stub(*lines[lines.index('L_0047D43E:'):lines.index('L_0047D46A:')]),
        'cut': '\n'.join(lines[:at-7] + ['}']).replace(') {', '){', 1),
        'bare store': lines[at+3],
    })
    neutral = {
        'call prose': stub('    /* Does 0x0047D290 call anything? */'),
        'address first prose': stub('    /* 0x0047D290 calls anything? */'),
        'invoke prose': stub('    /* Does 0x0047D290 invoke anything? */'),
        'prototype': stub('    void sub_0047D290(void);'),
        'reference': stub('    RECOMP_CALL(sub_0047D290);'),
        'empty': stub(),
        'decoy': stub('    /* saved value 0x0047D39B */', lines[at+3].partition(' /*')[0]),
        'comment': stub('    /* ' + HEAD + ' RECOMP_ENTER(0x0047D290u); L_0047D290: */'),
        'data': stub('    const char *s = "L_0047D397: /* 0x0047D39B: mov */";'),
    }

    def probe(text, expected, credits, scopes, sink=None):
        if sink is None:
            sink = {}
        before = Counter(sink)
        if scopes:
            out, _ = final(text, sink)
        else:
            out = settings_hooks(text, scopes, matches=sink)
        return type(out) is type(text) and out == expected and Counter(sink) == before + credits

    # Each physical role must independently poison a second map, including
    # the isolated bypass edge and PCs with no surviving executable code.
    for role in '290 380 384 38A 391 397 399 39B 3A2 3A7 459 45F 461 463 468'.split():
        marker, = re.findall(r'/\* 0x0047D' + role + r': .*? \*/', owner)
        for token in (marker, marker.replace(':', ' :'), marker.replace(':', ''), marker.lower(),
                      marker.partition(':')[0]):
            text = stub('    ' + token)
            sink = {}
            check('isolated PC', probe(text, text, Counter({X: 1}), True, sink))
            check('isolated PC', not accepts(other, sink, {G: 1}))
    edge = stub('    goto L_0047D459;')
    check('isolated edge', probe(edge, edge, Counter({X: 1}), True))

    for key, sibling in {**bad, **neutral}.items():
        invalid = key in bad
        for nl, binary, scopes in product(('\n', '\r\n'), (False, True), (False, True)):
            def encode(s):
                s = s.replace('\n', nl)
                return s.encode() if binary else s

            item = encode(sibling)
            credits = Counter({X: int(invalid)})
            check(key, refused(item, scopes) if invalid else settings_hooks(item, scopes) == item)
            check(key, probe(item, item, credits, scopes))
            for good, first in product((owner, prior), (False, True)):
                parts = [(sibling, sibling, credits), (good, prior, Counter({G: 1}))]
                if first:
                    parts.reverse()
                joined = encode('\n'.join(p[0] for p in parts))
                expected = joined if invalid else encode('\n'.join(p[1] for p in parts))
                one, shared, separate = {}, {}, []
                check(key, probe(joined, expected, credits if invalid else Counter({G: 1}), scopes, one))
                for start, end, hits in parts:
                    local = {}
                    for sink in (shared, local):
                        check(key, probe(encode(start), encode(end), hits, scopes, sink))
                    separate.append(local)
                for maps in ([one], [shared], separate):
                    check(key, accepts(other, *maps) == (not invalid))

    for nl in ('\n', '\r\n'):
        raw = unit.replace('\n', nl)
        lifted = lift(raw)
        assert lifted == wrap(raw) and lift(lifted) == lifted
        for mode, old in product(MODES, (False, True)):
            data = prepare(lifted if old else raw, mode)
            result, hits = final(data)
            expected = heading(data.decode() if old else wrap(data.decode()), nl).encode()
            assert result == expected
            guard = DISP if old and mode != 'plain' else GUARD
            assert result.count(guard.encode()) == 1
            assert result.count(b'0x0047D39B:') == 1
            check_path(result.decode(), mode, guard)
            built, observed = wire.consume(27, (lifted if old else raw).encode(), facts(mode))
            check_path(built.decode(), mode, guard)
            check('build positive', observed == hits and accepts(*peers, observed))
            check('prior' if old else 'fresh', hits == Counter({G: 1, H: 1}) and accepts(*peers, hits))
            again, recount = final(result)
            check('repeat', again == result and recount == Counter({G: 1, H: 1}) and accepts(*peers, recount))
            for key in ('head before', 'pc splice', 'pc space', 'call prose', 'invoke prose'):
                sibling = {**bad, **neutral}[key]
                doc = once(unit, owner, owner + '\n\n' + sibling).replace('\n', nl)
                if old:
                    if key in bad:
                        check('lift ' + key, refused(doc, False))
                        doc = wrap(doc)
                    else:
                        doc = lift(doc)
                data = prepare(doc, mode)
                if key in bad:
                    check('build ' + key, build_refused(doc, mode))
                else:
                    built, observed = wire.consume(27, doc.encode(), facts(mode))
                    check_path(built.decode(), mode, guard)
                    check('build ' + key, observed == Counter({H: 1, G: 1}) and accepts(*peers, observed))
                out, hits = final(data)
                expected = heading(data.decode() if old or key in bad else wrap(data.decode()), nl)
                want = Counter({H: 1, X if key in bad else G: 1})
                check('full ' + key, out == expected.encode() and hits == want)
                check('full ' + key, final(out) == (out, want))
                check('full ' + key, not accepts(*peers, hits, {G: 1}) if key in bad else accepts(*peers, hits))

    previous = unit[:unit.index(HEAD)].rstrip().rsplit('\nvoid ', 1)[1]
    nested = 'void ' + previous[:-1] + '// }\n\n' + owner + '\n}'
    for mode in MODES:
        for original in (owner, prior):
            text = prepare(original, mode).decode()
            block = text.splitlines()
            faults = [text[:-1], text + 'return;', '/* end */ #if 0\n' + text + '\n#endif',
                      prepare(nested, mode).decode(), lines[at+3], text + '\n' + lines[at+3]]
            for offset in range(-7, 7):
                for replacement in ('', '    return;\n', '    if (0)\n', block[at+offset] + '\n'):
                    rows = block.copy()
                    rows[at+offset] = replacement + (rows[at+offset] if replacement else '')
                    faults.append('\n'.join(rows))
            for old, new in [('edi = eax; /* 0x0047D356:', 'edi = ebx; /* 0x0047D356:'),
                             ('sub_00775E40', 'sub_00775E41'), ('goto L_0047D46A;', 'goto L_0047D397;'),
                             ('goto L_0047D459;', 'goto L_0047D46A;'), ('sub_004564E0', 'sub_004564E1'),
                             ('sub_00451CC0', 'sub_00451CC1'), ('D43E; /* 0x0047D468:', 'D397; /* 0x0047D468:')]:
                faults.append(once(text, old, new))
            for offset, old, new in [(-4, '<< 24', '<< 16'), (-3, 'CMP_B', 'CMP_BE'),
                                     (-2, 'FK_CMP', 'FK_SUB'), (-1, 'CMP_NE', 'CMP_EQ'),
                                     (1, 'FFFFFFFF', '0'), (2, 'ebx', 'eax'), (3, 'MEM8', 'MEM32'),
                                     (3, '(1);', '(0);'), (5, 'FLAGS_IN', 'FLAGS_OUT'), (6, 'D62AF8', 'D62AFC')]:
                rows = block.copy()
                rows[at+offset] = rows[at+offset].replace(old, new)
                assert rows != block
                faults.append('\n'.join(rows))
            if mode != 'plain':
                for offset, old, new in [(1, '-4,', '-8,'), (3, '132', '136'), (4, '-8,', '-4,')]:
                    faults.append(once(text, block[at+offset], block[at+offset].replace(old, new)))
            if original == prior:
                pred = GUARD if mode == 'plain' else DISP
                for replacement in (pred.replace('!=', '=='), pred * 2, pred.replace('edi', 'esi'),
                                    pred.replace(') ', '); ', 1), DISP if pred == GUARD else pred.replace('128', '132')):
                    faults.append(once(text, pred, replacement))
            for damaged in faults:
                sink = {}
                check('build context ' + mode, build_refused(damaged))
                check('context ' + mode, refused(damaged, False))
                check('context ' + mode, probe(damaged, damaged, Counter({X: 1}), True, sink))
                check('context ' + mode, not accepts(other, {G: 1}, sink))

    for a, b in product((owner, prior), repeat=2):
        check('duplicate', probe(a + '\n' + b, a + '\n' + b, Counter({X: 1}), True))
        check('duplicate', not accepts(other, final(a.encode())[1], final(b.encode())[1]))
    damaged = '#include "functions.h"\n' + prior.replace(HEAD, HEAD.replace('290', '291'))
    for overlap in ('MEM32(0xD0D0A0)', 'MEM8(0xD62E30)', '/* 0x0047AE82: */', 'void sub_00773F10(void) {'):
        text = once(damaged, 'MEM32(edi + 0x80)', overlap)
        sink = {}
        try:
            settings_hooks(text, matches=sink)
        except RuntimeError as err:
            check('overlap', 'overlapping rewrite' in str(err) and sink == {X: 1})
        else:
            check('overlap', False)

    for name in totals:
        print(f'{name}: {totals[name]-failures[name]}/{totals[name]}')
    print(f'{sum(totals.values())} checks, {sum(failures.values())} failures')
    if sum(failures.values()):
        raise SystemExit(1)


if __name__ == '__main__':
    if not __debug__:
        raise SystemExit('Run with assertions enabled')
    with tempfile.TemporaryDirectory() as temp:
        run(Path(sys.argv[1]) if len(sys.argv) > 1 else HERE.parent, Path(temp).resolve())
