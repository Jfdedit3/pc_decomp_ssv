"""Every rewritten line of guest_address.fold() translated back and compared with the lifted text; nothing is run.
    python tools/check_guest_address.py [module/unit.c ...]      default: all units; "--plant" adds faults that must be found

The way back does not use fold(): it follows the distance of esp from _sp in the NEW text, turns X_S(d) and X_D(a, d) into
X(address) again, writes all addresses of both texts as terms and one constant modulo 2^32, and wants equal lines. Anything
that is not known to leave esp alone ends the distance; an access from _sp after that is an error. What only a run can show
(the callee reads no flags: _N, RECOMP_FLAGS_DEAD) is left to the build with -DRECOMP_FLAGS_POISON."""
from collections import Counter
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path
import random
import re
import sys

import build_android
import call_facts
import guest_address

ROOT = Path(__file__).resolve().parent.parent
MODULES = ('splitsecond', 'fmodex', 'fmod_event', 'binkw32')
NAMES = r'(?:MEM8|MEM16|MEM32|MEM64|MEMF|MEMD|ADDR)'
COMMENT = re.compile(r'/\*.*?\*/')
PLAIN = re.compile(r'\b(' + NAMES + r')(_D|_S)?\(((?:[^()]|\(-\w+\))*)\)')
CONSTANT = re.compile(r'\(?(-?)(0x[0-9A-Fa-f]+|\d+)u?\)?$')
BODY = re.compile(r'^void (sub_[0-9A-F]+)\(void\) \{')


def harmless():
    """The words before a bracket that leave esp alone: C, CPUID (all registers out and in again), and what recomp_types.h defines without a mention of esp or of a word that is not harmless"""
    text = ''.join((ROOT / 'android/host' / name).read_text('utf-8') for name in ('recomp_types.h', 'instruction_math.h'))
    text = re.sub(r'\\\n', ' ', re.sub(r'(?s)/\*.*?\*/', '', text.replace('\r', '')))
    made = {}
    for m in re.finditer(r'^[ \t]*#[ \t]*define (\w+)\([^)]*\)(.*)$|^static [^\n;=]*?\b(\w+)\([^;{]*\)\s*\{(.*?)^\}|^static [^\n;=]*?\b(\w+)\([^;{\n]*\)\s*\{(.*)\}$', text, re.M):
        name = m[1] or m[3] or m[5]
        made[name] = made.get(name, '') + ' ' + (m[2] or m[4] or m[6] or '')
    for m in re.finditer(r'^static [^\n;=]*?\b(\w+)\([^;{]*\)\s*\{\n(.*?)^\}', text, re.M | re.S):
        made[m[1]] = made.get(m[1], '') + ' ' + m[2]
    good = {n for n, t in made.items() if not re.search(r'\b(?:esp|_sp|RECOMP_REGS_IN|RECOMP_\w*CALL\w*|recomp_\w*(?:call|hook)\w*)\b', t) or re.search(r'^(?:MEM|ADDR)\w*_S$', n)}
    while True:
        worse = {n for n in good if any(w in made and w not in good for w in re.findall(r'\b\w+\b', made[n]))}
        if not worse:
            return good | {'if', 'while', 'switch', 'sizeof', 'fabs', 'sqrt', 'sin', 'cos', 'tan', 'atan', 'atan2', 'fmod', 'pow', 'exp', 'log', 'log10', 'floor', 'ceil', 'isfinite', 'isnan', 'isinf', 'signbit', 'CPUID', 'memset', 'memcpy', 'memmove'}
        good -= worse


HARMLESS, STOPS = harmless(), Counter()
EVENT = re.compile(r'\b(?P<name>PUSH32_S|POP32_S|RECOMP_I?CALL_SN?|' + NAMES + r'_S)\((?P<d>-?\d+)|\besp = esp (?P<sign>[+-]) (?P<step>0x[0-9A-F]+|\d+)u?;'
                   r'|_sp = RECOMP_PTR\(esp\);|(?P<other>\besp\s*(?:[-+*/&|^]|<<|>>)?=(?!=))|\b(?P<word>\w+)\((?P<esp>esp, |esp\))?|(?P<open>[({])|(?P<close>[)}])|\b(?P<stop>return|goto|PUSHAD|POPAD)\b')


def canonical(name, inside, extra=0):
    terms, constant = [], extra
    for part in inside.split(' + '):
        number = CONSTANT.match(part)
        if number:
            constant += int(number[2], 0) * (-1 if number[1] else 1)
        else:
            terms.append(part)
    return '%s[%s;%08X]' % (name, ' + '.join(terms), constant & 0xFFFFFFFF)


class Back:
    """One body: `distance` = esp - _sp, None where it is not known."""
    distance = None

    def line(self, text):
        out, at, brackets = [], 0, []
        if re.match(r'\s*(?:L_\w+:|case\b|default\b|else\b|\})', text):
            self.distance = None
        while True:
            match = EVENT.search(text, at)
            if not match:
                break
            out.append(text[at:match.start()])
            at, word, whole = match.end(), match['name'], match[0]
            if whole.startswith('_sp = '):
                self.distance, whole, at = 0, '', at + 1
            elif word:
                if self.distance is None:
                    raise ValueError('distance not known')
                d = int(match['d'])
                if word == 'PUSH32_S':
                    good, whole = d == self.distance - 4, 'PUSH32(esp'
                    brackets.append('push')
                elif word == 'POP32_S':
                    good, whole = d == self.distance, 'POP32_VAL(esp'
                    self.distance += 4
                    brackets.append('')
                elif word.startswith('RECOMP'):
                    good, whole = d == self.distance - 4, word.split('_S')[0] + ('_N(' if word.endswith('N') else '(')
                    at += 2
                    brackets.append('call')
                else:
                    good, whole = True, canonical(word[:-2], 'esp', d - self.distance)
                    at += 1
                if not good:
                    raise ValueError('wrong slot')
            elif match['sign']:
                if self.distance is not None:
                    self.distance += int(match['step'], 0) * (1 if match['sign'] == '+' else -1)
            elif match['other'] or match['stop']:
                self.distance = None
            elif match['word']:
                brackets.append('')
                if whole.endswith(')'):
                    brackets.pop()
                if match['esp'] or match['word'] not in HARMLESS and not match['word'].startswith(('uint', 'int')):
                    STOPS[match['word']] += self.distance is not None
                    self.distance = None
            elif match['open']:
                brackets.append('{' if whole == '{' else '')
            elif match['close']:
                kind = brackets.pop() if brackets else 'outside'
                if kind == 'push' and self.distance is not None:
                    self.distance -= 4
                elif kind in ('call', 'outside'):
                    self.distance = None
            out.append(whole)
        if '{' in brackets:
            self.distance = None
        return ''.join(out) + text[at:]


def addresses(text):
    def one(match):
        if match[2] == '_D':
            inside, d = match[3].rsplit(', ', 1)
            if abs(int(d)) > 0xFFFF:
                raise ValueError('far offset')
            return canonical(match[1], inside, int(d))
        return match[0] if match[2] else canonical(match[1], match[3])
    return PLAIN.sub(one, text)


def targets(text, jumps):
    """Calls and jumps written the old way; the checks of their targets."""
    text = re.sub(r'RECOMP_TAIL(?:_N)?\(0x([0-9A-F]{8})u, sub_\1\)', r'RECOMP_ITAIL(0x\1u)', text)
    text = re.sub(r'\bRECOMP_(I?CALL)_N\(', r'RECOMP_\1(', text)
    return re.sub(r'\bRECOMP_CALL\(sub_([0-9A-F]{8})\)', lambda m: 'RECOMP_CALL(sub_%s)' % jumps.get(m[1], m[1]), text)


def check(unit, old, new, jumps, count, bad):
    a, b = old.replace('\r', '').split('\n'), new.replace('\r', '').split('\n')
    if len(a) != len(b):
        bad.append((unit, 'number of lines'))
        return
    back, body = Back(), ''
    for x, y in zip(a, b):
        if BODY.match(y):
            back, body = Back(), y[5:17]
        x, y = COMMENT.sub('', x), COMMENT.sub('', y).replace(' uint8_t *_sp;', '').replace('RECOMP_FLAGS_DEAD()', 'RECOMP_FLAGS_OUT()')
        try:
            z = targets(addresses(back.line(y)), jumps)
        except ValueError as e:
            bad.append((unit, body, str(e), y.strip()[:120]))
            back.distance = None
            continue
        if x != y:
            count['lines'] += 1
            count['_S'] += y.count('_S')
            count['_D'] += y.count('_D(')
        if z != targets(addresses(x), jumps):
            bad.append((unit, body, x.strip()[:120], y.strip()[:120], z.strip()[:120]))


def plant(new, random):
    """One wrong number in one access."""
    text = COMMENT.sub(lambda m: ' ' * len(m[0]), new)
    places = [m for m in re.finditer(r'(?:_S\(|_SN\(|_D\(e\w\w, )(-?\d+)', text)]
    m = random.choice(places)
    return new[:m.start(1)] + str(int(m[1]) + random.choice((-4, 4, 1))) + new[m.end(1):]


def work(job):
    unit, jumps, facts, planted = job
    old = (ROOT / 'generated' / unit).read_bytes()
    new = guest_address.fold(old, facts).decode('latin-1')
    old, count, bad = old.decode('latin-1'), Counter(units=1), []
    check(unit, old, new, jumps, count, bad)
    if planted and not bad and '_S(' in new:
        dice = random.Random(unit)
        for _ in range(3):
            found = []
            check(unit, old, plant(new, dice), jumps, Counter(), found)
            count['planted'] += 1
            count['found'] += bool(found)
    return count, bad


JUMP_ONLY = re.compile(r'^void sub_([0-9A-F]{8})\(void\) \{\n(?:    (?:uint32_t|int) _\w+ = \w+(?:, _\w+ = \w+)*;\n)*    RECOMP_REGS_LOCALS\n    RECOMP_ENTER\(0x\1u\);\n\nL_\1:\n'
                       r'    goto L_(\w{8}); /\*[^\n]*\n    \{ RECOMP_REGS_OUT\(\); return; \}[^\n]*\n    L_\2: RECOMP_ITAIL\(0x\2u\); \{ RECOMP_REGS_OUT\(\); return; \}\n    RECOMP_REGS_OUT\(\);\n\}', re.M)


def single_jumps(module):
    """Bodies that only jump, from the text: {address: target}"""
    return {m[1]: m[2] for p in call_facts.lifted(ROOT / 'generated' / module) for m in JUMP_ONLY.finditer(p.read_text('latin-1').replace('\r', ''))}


def main():
    arguments = [a for a in sys.argv[1:] if a != '--plant']
    texts = {module: call_facts.lifted(ROOT / 'generated' / module) for module in MODULES}
    facts = call_facts.load([p for paths in texts.values() for p in paths], build_android.NATIVE_KERNELS)
    count, bad, jobs = Counter(), [], []
    for module in MODULES:
        jumps = single_jumps(module)
        for a in list(jumps):
            for _ in range(8):
                jumps[a] = jumps.get(jumps[a], jumps[a])
        jobs += [(f'{module}/{p.name}', jumps, facts[module], '--plant' in sys.argv) for p in texts[module]
                 if not arguments or f'{module}/{p.name}' in arguments]
    with ProcessPoolExecutor(3) as pool:
        for c, b in pool.map(work, jobs, chunksize=4):
            count += c
            bad += b
    print(dict(count), len(bad), 'wrong')
    for line in bad[:12]:
        print('  ', line)
    return bool(bad) or count['found'] != count['planted']


if __name__ == '__main__':
    raise SystemExit(main())
