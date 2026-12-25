"""Conservatively identify lifted game entries independent of incoming lazy flags.

Only the exact, unhooked generated prologue and classified straight-line
register, guest-memory and stack operations are accepted. Reads of *any* flag before all four writes reject the candidate.
This deliberately leaves many safe entries unlisted. Run from any directory.
"""
from collections import Counter, defaultdict
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
GENERATED = ROOT / 'generated'
OUTPUT = ROOT / 'android/host/call_flags_dead.inc'
DEF = re.compile(r'^void (sub_[0-9A-Fa-f]+)\(void\)\s*\{', re.M)
CALL = re.compile(r'\bRECOMP_CALL\(\s*([A-Za-z_]\w*)\s*\)')
DISPATCH = re.compile(r'^\s*\{0x([0-9A-Fa-f]+)u,\s*(sub_[0-9A-Fa-f]+)\s*\}', re.M)
COMMENTS = re.compile(r'/\*.*?\*/|//[^\n]*', re.S)
FLAG = re.compile(r'\b(?:_flag_\w+|_cf|g_flag_\w+)\b')
IDENT = re.compile(r'\b[A-Za-z_][A-Za-z_0-9]*\b')
REGS = set('eax ecx edx ebx esp ebp esi edi'.split())
FLAGS = {'_flag_k', '_flag_a', '_flag_b', '_cf'}
TOKENS = REGS | {'uint32_t', 'int32_t', 'uint8_t', 'int8_t', 'uint16_t', 'int16_t', 'FS_BASE'}
EXPR_CALLS = {'MEM8', 'MEM16', 'MEM32', 'LO8', 'HI8', 'LO16'}
# Deliberately only arithmetic/test flag kinds with a complete zero carry.
KINDS = {'FK_TEST', 'FK_CMP', 'FK_ADD', 'FK_SUB'}
PROLOGUE = re.compile(r'''\s*uint32_t\s+_cf\s*=\s*0\s*;
\s*int\s+_df\s*=\s*1\s*;
\s*uint32_t\s+_flag_k\s*=\s*FK_NONE\s*;
\s*uint32_t\s+_flag_a\s*=\s*0\s*,\s*_flag_b\s*=\s*0\s*;
\s*uint32_t\s+_itail_tgt\s*=\s*0\s*;
\s*RECOMP_REGS_LOCALS\s+RECOMP_ENTER\(0x([0-9A-Fa-f]+)u\)\s*;
\s*L_([0-9A-Fa-f]+)\s*:\s*''', re.X)
ASSIGN = re.compile(r'\s*([A-Za-z_]\w*)\s*=\s*([^;{}]+);')
STORE = re.compile(r'\s*(MEM8|MEM16|MEM32)\((.*?)\)\s*=\s*([^;{}]+);', re.S)
MACRO = re.compile(r'\s*(PUSH32|SET_LO8|SET_HI8|SET_LO16)\(\s*(eax|ecx|edx|ebx|esp|ebp|esi|edi)\s*,\s*([^;{}]+)\)\s*;')


def clean_expr(expr, *, flag_kind=False):
    """Only pure, side-effect-free scalar expressions and known guest reads."""
    if FLAG.search(expr) or re.search(r'[^A-Za-z0-9_\s()+*\-&|^~<>]|\+\+|--', expr):
        return False
    # Bare pointer dereferences and pointer casts are not guest-memory macros.
    if re.search(r'\(\s*(?:u?int(?:8|16|32)_t)\s*\*|(?:^|[+*\-&|^~<(])\s*\*', expr):
        return False
    if expr.count('(') != expr.count(')'):
        return False
    depth = 0
    for ch in expr:
        depth += (ch == '(') - (ch == ')')
        if depth < 0:
            return False
    calls = re.findall(r'\b([A-Za-z_]\w*)\s*\(', expr)
    if any(name not in EXPR_CALLS for name in calls):
        return False
    scrub = re.sub(r'\b(?:0x[0-9A-Fa-f]+|[0-9]+)[uUlL]*\b', '', expr)
    valid = TOKENS | EXPR_CALLS | (KINDS if flag_kind else set())
    return all(x in valid for x in IDENT.findall(scrub))


def analyze(name, body):
    body = COMMENTS.sub('', body)
    p = PROLOGUE.match(body)
    va = int(name[4:], 16)
    if not p or int(p[1], 16) != va or int(p[2], 16) != va:
        return False, 'nonstandard prologue, hook, or entry label'
    pos = p.end()
    written = set()
    while True:
        # Guest stores and the explicitly understood stack/sub-register macros
        # have no flag effects. Reject POP and all other macro calls.
        m = STORE.match(body, pos)
        if m:
            _, address, value = m.groups()
            if not clean_expr(address) or not clean_expr(value):
                return False, 'unclassified memory store expression'
            pos = m.end()
            continue
        m = MACRO.match(body, pos)
        if m:
            macro, reg, value = m.groups()
            if (macro == 'PUSH32' and reg != 'esp') or not clean_expr(value):
                return False, 'unclassified stack or sub-register expression'
            pos = m.end()
            continue
        m = ASSIGN.match(body, pos)
        if not m:
            return False, 'control flow, call, label, or unknown statement'
        lhs, rhs = m.groups()
        if lhs not in REGS | FLAGS or FLAG.search(rhs):
            return False, 'flag read or unsupported assignment'
        if not clean_expr(rhs, flag_kind=lhs == '_flag_k'):
            return False, 'unknown expression or flag read'
        if lhs == '_cf' and rhs.strip() not in ('0', '0u', '0U'):
            return False, 'nonzero or partial carry assignment'
        if lhs == '_flag_k' and rhs.strip() not in KINDS:
            return False, 'unknown flag kind'
        if lhs in FLAGS:
            written.add(lhs)
        if written == FLAGS:
            return True, 'four full assignments before any flag read or transfer'
        pos = m.end()



def safe_returns(body):
    """Accept only unconditional generated returns and no implicit fallthrough."""
    code = COMMENTS.sub('', body)
    canonical = re.compile(
        r'^\s*RECOMP_FLAGS_OUT\(\);\s*esp\s*\+=\s*\d+;'
        r'\s*\{\s*RECOMP_REGS_OUT\(\);\s*return\s*;\s*\}')
    returns = [line for line in code.splitlines() if re.search(r'\breturn\s*;', line)]
    end = code.rfind('}')
    if not returns or end < 0 or not all(canonical.match(line) for line in returns):
        return False
    lines = [line.strip() for line in code[:end].splitlines() if line.strip()]
    return (len(lines) >= 2 and lines[-1] == 'RECOMP_REGS_OUT();'
            and bool(canonical.match(lines[-2])))


def main():
    definitions = Counter()
    candidates = []
    calls = Counter()
    for path in sorted(GENERATED.rglob('*.c')):
        text = path.read_text(encoding='utf-8')
        calls.update(CALL.findall(text))
        defs = list(DEF.finditer(text))
        definitions.update(m[1] for m in defs)
        if path.parent.name != 'splitsecond':
            continue
        for i, m in enumerate(defs):
            end = defs[i+1].start() if i + 1 < len(defs) else len(text)
            body = text[m.end():end]
            # Unpublished returns (including dynamic tail returns which can
            # target RECOMP_RETADDR) can expose the caller's prior globals.
            # Require every textual return to publish, even if a tail is
            # actually unreachable or necessarily publishes: conservative.
            safe_exits = safe_returns(body)
            candidates.append((m[1], path.relative_to(ROOT).as_posix(), body[:4096], safe_exits))
    # Any native definition with the same symbol is an alternate implementation.
    for path in (ROOT / 'android/host').rglob('*'):
        if path.suffix not in ('.c', '.h', '.inc'):
            continue
        text = path.read_text(encoding='utf-8', errors='replace')
        definitions.update(m[1] for m in DEF.finditer(text))
    rows = DISPATCH.findall((GENERATED / 'dispatch.c').read_text(encoding='utf-8'))
    by_symbol, by_addr = defaultdict(list), defaultdict(list)
    for va, symbol in rows:
        by_symbol[symbol].append(int(va, 16))
        by_addr[int(va, 16)].append(symbol)
    listed, rejected = [], []
    for name, path, body, safe_exits in candidates:
        va = int(name[4:], 16)
        if definitions[name] != 1 or by_symbol[name] != [va] or by_addr[va] != [name]:
            rejected.append((name, path, 'duplicate definition or dispatch alias/replacement'))
            continue
        if not safe_exits:
            rejected.append((name, path, 'unproved return flag publication'))
            continue
        ok, reason = analyze(name, body)
        (listed if ok else rejected).append((name, path, reason))
    out = '/* Generated by tools/call_flags_allowlist.py; do not edit by hand. */\n'
    out += ''.join(f'#define RECOMP_FO_DEAD_{name} RECOMP_FO_PROBE()\n' for name, _, _ in sorted(listed))
    if not OUTPUT.exists() or OUTPUT.read_text(encoding='utf-8') != out:
        OUTPUT.write_text(out, encoding='utf-8', newline='\n')
    print(f'functions scanned: {len(candidates)}')
    print(f'functions listed: {len(listed)}')
    covered = sum(calls[n] for n, _, _ in listed)
    total = sum(calls.values())
    print(f'static direct call sites listed: {covered}/{total} ({100 * covered / total:.2f}%)')
    print('listed examples:', listed[:5])
    print('rejected examples:', rejected[:5])


if __name__ == '__main__':
    main()
