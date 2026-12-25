"""Guest addresses of the lifted code as pointer and displacement (recomp_types.h), written into the build copies by tools/build_android.py.

The lifted code adds in 32 bits and then moves the sum into the guest window: two instructions for most x86 loads. Here
    MEM32(esi + 0x1C)      -> MEM32_D(esi, 28)       fields behind one register share its translation, the load carries the offset
    PUSH32(esp, eax)       -> PUSH32_S(-4, eax)      in a run of code without another change of esp all stack accesses
    MEM32(esp + 0x10)      -> MEM32_S(12)              use one pointer, _sp, taken from esp at the start of the run
    RECOMP_CALL(sub_X)     -> RECOMP_CALL_SN(-4, sub_X)   no flags for a callee that reads none; none back where nobody reads them (call_facts.py)
    RECOMP_ITAIL(0xXu)     -> RECOMP_TAIL_N(0xXu, sub_X)  a jump to another body without the dispatch table
The value is the same unless a sum wraps at 4 GiB; the comment at ADDR_D says why such an access faults either way.
Taken from the Cryostasis port (its commit 795f509), without its rewriting of loops. Check: tools/check_guest_address.py."""
import re

SMALL = rb'(?:0x[0-9A-F]{1,4}|\d{1,4})u?|\(-(?:0x[0-9A-F]{1,4}|\d{1,4})\)'
TERM = rb'e(?:ax|bx|cx|dx|si|di|bp|sp)\b(?: \* [248])?'
WIDE = rb'(?:0x[0-9A-F]{5,8}u?|\(-0x[0-9A-F]{5,8}\))'
OFFSETS = rb'((?: \+ (?:' + SMALL + rb'))*)'
NAMES = rb'(MEM8|MEM16|MEM32|MEM64|MEMF|MEMD|ADDR)'
ACCESS = re.compile(rb'\b' + NAMES + rb'\((e(?:ax|bx|cx|dx|si|di|bp|sp)\b(?: \+ ' + TERM + rb')?(?: \+ ' + WIDE + rb')?)' + OFFSETS + rb'\)')
LIMIT = 0xFFFF
DONE = re.compile(rb'\b(?:' + NAMES + rb'|PUSH32|POP32|RECOMP_I?CALL)_(?:D|S|SN)\(')

BODY = re.compile(rb'^void (sub_[0-9A-F]+)\(void\) \{[^\n]*\n(.*?)^\}', re.S | re.M)
DECLARE = b'RECOMP_REGS_LOCALS'
COMMENT = re.compile(rb'/\*.*?\*/')
STACK = re.compile(rb'\b' + NAMES + rb'\(esp' + OFFSETS + rb'\)'
                   rb'|(?P<push>\bPUSH32\(esp, )|(?P<pop>\bPOP32_VAL\(esp\))'
                   rb'|\besp = esp (?P<sign>[+-]) (?P<step>0x[0-9A-F]{1,4}|\d{1,4})u?;'
                   rb'|(?P<call>\bRECOMP_I?CALL\()'
                   rb'|(?P<other>\besp\s*(?:[-+*/&|^]|<<|>>)?=(?!=)|\b\w+\(esp\b(?=, )|\b(?:POP32|POP16_VAL)\(esp|\b(?:PUSHAD|POPAD)\b)'
                   rb'|(?P<leave>\b(?:RECOMP_(?!FLAGS_|REGS_|RETADDR)\w+|void_\w+|sub_\w+|ss_\w+|port_\w+|recomp_yield_hook|__asm__|_ITAIL\w*|return)\b)'
                   rb'|(?P<open>[{(])|(?P<close>[})])')
CONTROL = re.compile(rb'^\s*(?:else\b|case\b|default\b|\})')
LABEL = re.compile(rb'^\s*L_[0-9A-F]+:')


def number(text):
    return int(text.strip(b'()').rstrip(b'u'), 0)


def total(offsets):
    return sum(number(part) for part in offsets.split(b' + ')[1:])


def displacements(text):
    def access(match):
        offset = total(match[3])
        return match[0] if abs(offset) > LIMIT else b'%s_D(%s, %d)' % (match[1], match[2], offset)
    return ACCESS.sub(access, text)


class Run:
    """The stack pointer since the last place where it was taken: `at` = esp - _sp, None outside a run."""
    at = None


def stack_line(line, run):
    """One line of code with its stack accesses relative to _sp. Returns the line and whether it needs `_sp` taken before it."""
    comments, plain, at = [], [], 0
    for comment in COMMENT.finditer(line):
        plain.append(line[at:comment.start()])
        comments.append(comment[0])
        plain.append(b'\0')
        at = comment.end()
    code = b''.join([*plain, line[at:]])
    start = run.at is None and not CONTROL.match(code)
    offset = 0 if start else run.at
    if offset is None:
        run.at = None
        return line, False
    out, position, used, closers, depth = [], 0, False, [], 0
    while True:
        match = STACK.search(code, position)
        if not match:
            break
        out.append(code[position:match.start()])
        position = match.end()
        text = match[0]
        if match['open']:
            closers.append(None)
            depth += text == b'{'
        elif match['close']:
            if closers and closers[-1] is not None:      # the end of a PUSH32: esp moves after its operand was read
                offset -= 4
                text = b')'
                out[closers[-1]] = b'PUSH32_S(%d, ' % offset
            depth -= text == b'}'
            if closers:
                closers.pop()
            if depth < 0:
                offset = None
        elif match['push']:
            closers.append(len(out))
            used = True
        elif match['pop']:
            text = b'POP32_S(%d)' % offset
            offset += 4
            used = True
        elif match['sign']:
            offset += number(match['step']) * (1 if match['sign'] == b'+' else -1)
        elif match['call']:
            text = b'%s_S(%d, ' % (text[:-1], offset - 4)
            closers.append(None)
            used = True
            out.append(text)
            offset = None
            break
        elif match['other'] or match['leave']:
            out.append(text)
            offset = None
            break
        elif match[1]:
            here = offset + total(match[2])
            if abs(here) > LIMIT:
                offset = None
                out.append(text)
                break
            text = b'%s_S(%d)' % (match[1], here)
            used = True
        if offset is None or abs(offset) > LIMIT:
            out.append(text)
            offset = None
            break
        out.append(text)
    if any(c is not None for c in closers):         # an operand with something unexpected in it
        run.at = None
        return line, False
    out.append(code[position:])
    if depth:                                       # a block that goes on over the next lines
        offset = None
    run.at = offset if used or not start else None
    result = b''.join(out)
    for comment in comments:
        result = result.replace(b'\0', comment, 1)
    return result if used else line, start and used


def stack(body):
    """Runs end at labels, calls, any other change of esp and at blocks over several lines."""
    out, run, changed, open_end = [], Run(), False, False
    for line in body.split(b'\n'):
        if LABEL.match(line):
            run.at = None
        code = COMMENT.sub(b'', line).strip()
        if not code:
            out.append(line)
            continue
        if open_end and run.at is None:             # the second line of a statement: nothing can be put before it
            new, take = line, False
        else:
            new, take = stack_line(line, run)
        if take:
            label = LABEL.match(new)
            at = label.end() if label else len(new) - len(new.lstrip())
            new = new[:at] + b'_sp = RECOMP_PTR(esp); ' + new[at:]
            changed = True
        out.append(new)
        open_end = code[-1:] not in b';{}:'
        if open_end:
            run.at = None
    return b'\n'.join(out), changed


CALL = re.compile(rb'\bRECOMP_(I?)CALL(_S)?\(((?<=_S\()-?\d+, )?(sub_[0-9A-F]{8}\))?')
RETURN = b'RECOMP_FLAGS_OUT(); esp += '
TAIL = re.compile(rb'\bRECOMP_ITAIL\(0x([0-9A-F]{8})u\)')


def shorten_calls(name, body, facts):
    """No flags for a callee that does not read them and none back where nobody does; a call to a body that is one jump goes to its
    target; jumps to other bodies without the dispatch table. facts: one module of call_facts.load()"""
    address, known = int(name[4:], 16), 'in' in facts
    if address in facts['never']:
        return body

    def silent(target):
        return known and target in facts['all'] and 'sub_%08X' % target not in facts['in']

    def call(match):
        if match[4]:
            target = int(match[4][4:12], 16)
            target = facts['jumps'].get(target, target)
            return b'RECOMP_CALL%s%s(%ssub_%08X)' % (match[2] or b'', (b'N' if match[2] else b'_N') if silent(target) else b'', match[3] or b'', target)
        if match[1] and known:
            return b'RECOMP_ICALL%s(%s' % (b'_SN' if match[2] else b'_N', match[3] or b'')
        return match[0]

    def tail(match):
        target = int(match[1], 16)
        if target not in facts['bodies']:
            return match[0]
        return b'RECOMP_TAIL%s(0x%08Xu, sub_%08X)' % (b'_N' if silent(target) else b'', target, target)

    if known and name not in facts['out']:
        body = body.replace(RETURN, RETURN.replace(b'OUT', b'DEAD'))
    return TAIL.sub(tail, CALL.sub(call, body))


def fold(text, facts=None):
    out, at = [], 0
    for match in BODY.finditer(text):
        body = match[2]
        if DONE.search(body):
            raise ValueError(match[1].decode() + ' was rewritten before')
        where, changed = body.find(DECLARE), False
        if where >= 0 and b'_sp' not in body:       # fmodex's memset has a variable of that name for its native kernel
            body, changed = stack(body)
        if changed:
            end = where + len(DECLARE)
            body = body[:end] + b' uint8_t *_sp;' + body[end:]
        if facts:
            body = shorten_calls(match[1].decode(), body, facts)
        out += [text[at:match.start(2)], displacements(body)]
        at = match.end(2)
    return b''.join([*out, text[at:]])
