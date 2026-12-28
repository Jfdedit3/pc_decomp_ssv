"""Read-side overrides of registered QA values; never change save/profile memory.

Applied to existing generated TUs at build time as well as future lifts. Keep
stores and registrations intact: params may contain enabled development defaults.
"""
import hashlib
import re

VALUES = {0xD64498: 1, 0xD644A0: 2, 0xD0D0A0: 3,
          0xD0D0A8: 4, 0xD657C4: 5,
          0xD62B80: 6, 0xD62E30: 6, 0xD70B80: 6, 0xD62EE4: 6}

# Season updates, result snapshots and cached availability must use real progress.
# Queries nested inside them must also see real progress, not the UI override.
PROGRESS_BUILDERS = (0x773F10, 0x774EA0, 0x775160, 0x7751F0, 0x779C70,
                     0x77A980, 0x77AC40, 0x77ABB0, 0x77AF70)


# The lookup at CDBD pops only its key. The number pushed at CDB7 must
# survive until CDCD, where it is the second vararg. Match the entire
# labeled block literally, including stack bases and all four call sites.
_HEADING_CALLS = ('0052F860', '00772B30', '00A15DF0', '0052FC60')
_HEADING_QA = 'if (ss_port_qa_value(6)) eax = MEM32(edi + 0xC) + 1;'


def _heading_block(stack, silent, prior='', legacy=False):
    setup = '_sp = RECOMP_PTR(esp); ' if stack else ''

    def push(slot, arg):
        return f'PUSH32_S({slot}, {arg})' if stack else f'PUSH32(esp, {arg})'

    def call(target, slot):
        # A previously injected else prevents stack folding of this call only.
        if stack and not (legacy and target == '00772B30'):
            suffix = '_SN' if target in silent else '_S'
            return f'RECOMP_CALL{suffix}({slot}, sub_{target})'
        suffix = '_N' if target in silent else ''
        return f'RECOMP_CALL{suffix}(sub_{target})'

    decision = prior + '\n    else ' if prior else ''
    return f"""L_0047CD7B:
    {setup}{push(-4, 'ebp')}; /* 0x0047CD7B: push ebp */
    {push(-8, 'edi')}; /* 0x0047CD7C: push edi */
    edi = MEM32(0xD584E0); /* 0x0047CD7D: mov edi, dword ptr [0xd584e0] */
    ebp = {'MEM32_D(edi, 0)' if stack else 'MEM32(edi)'}; /* 0x0047CD83: mov ebp, dword ptr [edi] */
    {push(-12, '0x20u')}; /* 0x0047CD85: push 0x20 */
    edx = esp + 0x3C; /* 0x0047CD87: lea edx, [esp + 0x3c] */
    {push(-16, 'edx')}; /* 0x0047CD8B: push edx */
    ecx = esp + 0x38; /* 0x0047CD8C: lea ecx, [esp + 0x38] */
    {'MEM32_S(8)' if stack else 'MEM32(esp + 0x18)'} = 0; /* 0x0047CD90: mov dword ptr [esp + 0x18], 0 */
    {call('0052F860', -20)}; /* 0x0047CD98: call 0x52f860 */
    RECOMP_FLAGS_IN();
    {setup}{'MEM8_S(56)' if stack else 'MEM8(esp + 0x38)'} = (uint8_t)(0); /* 0x0047CD9D: mov byte ptr [esp + 0x38], 0 */
    ecx = edi; /* 0x0047CDA2: mov ecx, edi */
    {'MEM32_S(96)' if stack else 'MEM32(esp + 0x60)'} = 0; /* 0x0047CDA4: mov dword ptr [esp + 0x60], 0 */
    {decision}{call('00772B30', -4)}; /* 0x0047CDAC: call 0x772b30 */
    RECOMP_FLAGS_IN();
    ecx = MEM32(0xD584C8); /* 0x0047CDB1: mov ecx, dword ptr [0xd584c8] */
    {setup}{push(-4, 'eax')}; /* 0x0047CDB7: push eax */
    {push(-8, '0x00BB0790u')}; /* 0x0047CDB8: push 0xbb0790 */
    {call('00A15DF0', -12)}; /* 0x0047CDBD: call 0xa15df0 */
    RECOMP_FLAGS_IN();
    {setup}{push(-4, 'eax')}; /* 0x0047CDC2: push eax */
    eax = esp + 0x38; /* 0x0047CDC3: lea eax, [esp + 0x38] */
    {push(-8, '0x00BB0788u')}; /* 0x0047CDC7: push 0xbb0788 */
    {push(-12, 'eax')}; /* 0x0047CDCC: push eax */
    {call('0052FC60', -16)}; /* 0x0047CDCD: call 0x52fc60 */
    RECOMP_FLAGS_IN();
"""


# Retained flags or the pinned call_flags table (none of these four read flags).
_HEADING_FOLDED = _HEADING_QA.replace('MEM32(edi + 0xC)', 'MEM32_D(edi, 12)')
_HEADING_FORMS = tuple(
    (_heading_block(stack, silent, prior, legacy), bool(prior))
    for stack in (False, True) for silent in ((), _HEADING_CALLS)
    for prior in ('', _HEADING_QA, _HEADING_FOLDED)
    for legacy in ((False, True) if stack and prior == _HEADING_FOLDED else (False,)))
_HEADING_PCS = re.findall(r'0x0047CD[0-9A-F]{2}:', _HEADING_FORMS[0][0])


def _heading_site(text):
    owner = 'void sub_0047CD20(void) {'
    label = 'L_0047CD7B:'
    if owner not in text and label not in text and not (
            '0x0047CD' in text and any(pc in text for pc in _HEADING_PCS)):
        return None
    head = re.search(r'(?m)^' + re.escape(owner) + r'\r?\n', text)
    end = text.find('\n}', head.end()) if head else -1
    body = text[head.end():end + 1].replace('\r\n', '\n') if end >= 0 else ''
    # Count independently of the block match. Fold can add _sp to a duplicate.
    if (text.count(owner) == text.count(label) == 1 and '\nvoid sub_' not in body
            and all(text.count(pc) == 1 for pc in _HEADING_PCS)
            and all(body.count('sub_' + target) == 1 for target in _HEADING_CALLS)):
        for block, prior in _HEADING_FORMS:
            if '\n' + block in body and body.count('ss_port_qa_value') == int(prior):
                return 'prior' if prior else 'original'
    return 'invalid'


# D391 skips both D39B and D3A2. On fallthrough, guard only the byte
# assignment, leaving the push, ECX setup and call unconditional.
_D39B_IF = 'if (MEM32(edi + 0x80) != 0xFFFFFFFFu) '
_D39B_DISP = 'if (MEM32_D(edi, 128) != 0xFFFFFFFFu) '
_D39B_OWNER = re.compile(r'^void sub_0047D290\(void\) \{\r?\n.*?^}(?=\r?$)', re.M | re.S)
_D39B_STORE = re.compile(
    r'^    (?P<guard>' + re.escape(_D39B_IF) + '|' + re.escape(_D39B_DISP) + r'|)'
    r'MEM8(?:\(edi \+ 0x84\)|(?P<fold>_D\(edi, 132\))) = \(uint8_t\)\(1\); '
    r'/\* 0x0047D39B: mov byte ptr \[edi \+ 0x84\], 1 \*/\r?$', re.M)
# Whole unguarded sub_0047D290, from "void" through "}", LF, before
# and after guest_address.fold without facts. This pins all entry paths,
# EDI producer, flags, stack slots, D459 bypass and D468 return edge.
_D39B_DIGEST = (
    'e1e23e5006e365d07eb46778f44014ff421a77f63695270b0ef72b20f9ae521a',
    '8ead9f9dc81ee376a84ea7e151801b9cae9f43406e6347655278a75bfc53f55c',
)


def _d39b_store(body):
    store = _D39B_STORE.search(body)
    if not store or (store['guard'] == _D39B_DISP and not store['fold']):
        return None
    # Undo exactly the optional predicate at this store and the flag
    # transfer variants emitted by shorten_calls. Never join code tokens.
    start, end = store.span('guard')
    raw = (body[:start] + body[end:]).replace('\r\n', '\n')
    folded = bool(store['fold'])
    suffix = '_SN' if folded else '_N'
    raw = re.sub(r'\bRECOMP_(I?CALL)' + suffix + r'\(', r'RECOMP_\1' + ('_S(' if folded else '('), raw)
    raw = raw.replace('RECOMP_FLAGS_DEAD(); esp += ', 'RECOMP_FLAGS_OUT(); esp += ')
    if hashlib.sha256(raw.encode()).hexdigest() == _D39B_DIGEST[folded]:
        return store


# Reject-only inventory outside the verified owner. Keep data separate from
# executable tokens. Even a damaged annotation retains a PC and delimiter
# or an instruction operand. A mnemonic in ordinary prose is insufficient.
_D39B_NONCODE = re.compile(
    r'/\*.*?(?:\*/|\Z)|//[^\n]*|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'', re.S)
_D39B_PC = re.compile(
    r'(?:0x)?0047d(?:290|380|384|38a|391|397|399|39b|3a2|3a7|459|45f|461|463|468)')
_D39B_OPERAND = re.compile(
    r'(?:mov(?:eax,|ecx,|dwordptr\[|byteptr\[)|cmpbyteptr\[|push(?:-1|0)|(?:jne|jmp|call)0x[0-9a-f])')
_D39B_CODE = re.compile(
    r'voidsub_0047d290(?!\((?:void)?\);)|sub_0047d290(?:\([^;{}]*\))?\{'
    r'|recomp_enter[^;{}]*?0047d290'
    r'|(?<!goto)l_0047d290|gotol_0047d290(?!;)|l_0047d(?:397|459)')


def _d39b_conflict(outside, has_owner):
    # Translation phase 2 precedes comments, even inside an identifier.
    logical = outside.replace('\r\n', '\n').replace('\\\n', '')
    annotation = False

    def mask(match):
        nonlocal annotation
        token = match[0]
        if token.startswith('/') and '0' in token:
            payload = ''.join(token[2:].removesuffix('*/').lower().split())
            pc = _D39B_PC.match(payload)
            if pc and (pc.end() == len(payload) or payload[pc.end()] in ':;'
                       or (token.startswith('/*') and not token.endswith('*/'))
                       or _D39B_OPERAND.match(payload, pc.end())):
                annotation = True
        return ' '

    if has_owner:
        logical = re.sub(r'(?m)^#(?:define RECOMP_GENERATED_CODE|include "functions\.h")$', '', logical)
    code = _D39B_NONCODE.sub(mask, logical)
    if has_owner:
        # A placeholder must remain a visible top-level line, outside
        # comments, nested functions and conditional compilation.
        prefix, marker, _ = code.partition('\0')
        if not marker or (prefix and not prefix.endswith('\n')):
            return True
        if '#' in prefix or '\\' in prefix or prefix.count('{') != prefix.count('}'):
            return True
        if prefix.strip() and not prefix.rstrip().endswith(('}', ';')):
            return True
    compact = ''.join(code.lower().split())
    return (annotation or _D39B_CODE.search(compact) is not None
            or any(compact.startswith(':', pc.end()) for pc in _D39B_PC.finditer(compact)))


def _d39b_site(text):
    owner = _D39B_OWNER.search(text)
    if owner:
        store = _d39b_store(owner[0])
        if not store:
            return 'invalid'
        outside = text[:owner.start()] + '\0' + text[owner.end():]
        if '\0' in text or _d39b_conflict(outside, True):
            return 'invalid'
        return owner.start() + store.start('guard'), bool(store['guard'])
    return 'invalid' if _d39b_conflict(text, False) else None


# Reviewed complete generated owners (LF, unguarded), plain and guest_address.fold.
# Normalise only the flag transfer variants and the single optional predicate.
# This keeps every incoming edge, the call, flags reload, bypass and later clears.
_PEERS = {
    '0047AE82': ('0047AAD0', '0047AE62', '0047AE93', 'ebp',
                 '29e517dff390b2a35c8aeee4c0d728479d256a4c6c0484f527c2a5f93d1bc8a2',
                 '0f4ccab185c77569ce3be0c6327c6cec238c73c0a1b069d5252a4d7a229df702'),
    '0080E3AA': ('0080E120', '0080E38E', '0080E3B8', 'esi',
                 'c617c151aa71c498e29a166c84f5cb1fca91b59deb39b451cf26174582cfa0d6',
                 '424ca8c8ec0d9866926d90d9adaf996e407d6f16d7fa7029a358a2bdb18badda'),
}


def _peer_site(text, pc):
    owner, block, skip, reg, plain, folded = _PEERS[pc]
    # Only generated identity markers are evidence of an orphan. A call to
    # the owner, a prototype or the same field on an unrelated object isn't.
    if not any(a in text for a in (owner, block, skip, pc)) and '\\' not in text:
        return None
    logical = text.replace('\r\n', '\n').replace('\\\n', '')
    code = _D39B_NONCODE.sub(lambda m: ' ' * len(m[0]), logical)
    heads = list(re.finditer(rf'^void sub_{owner}\(void\) \{{$', code, re.M))
    markers = re.findall(rf'/\*\s*0x{pc}\s*:', logical, re.I)
    identities = re.findall(rf'void\s+sub_{owner}\s*\([^)]*\)\s*\{{|'
                            rf'RECOMP_ENTER\s*\(\s*0x{owner}|L_(?:{owner}|{block}|{skip})\s*:', code, re.I)
    if not heads and not markers and not identities:
        return None
    if len(heads) != 1 or len(markers) != 1 or len(identities) != 5 or '\\\n' in text.replace('\r\n', '\n'):
        return 'invalid'
    prefix = code[:heads[0].start()]
    prefix = re.sub(r'(?m)^#(?:define RECOMP_GENERATED_CODE|include +)$', '', prefix)
    if ('#' in prefix or prefix.count('{') != prefix.count('}')
            or prefix.strip() and not prefix.rstrip().endswith(('}', ';'))):
        return 'invalid'
    match = re.search(rf'^void sub_{owner}\(void\) \{{\r?\n.*?^}}(?=\r?$)', text, re.S | re.M)
    if not match or len(text[:match.start()].replace('\r\n', '\n')) != heads[0].start():
        return 'invalid'
    predicate = f'if (MEM8({reg} + 0x138) == 0) '
    displaced = f'if (MEM8_D({reg}, 312) == 0) '
    store = re.search(
        r'^    (?P<guard>' + re.escape(predicate) + '|' + re.escape(displaced) + r'|)'
        rf'MEM8(?:\({reg} \+ 0x139\)|(?P<fold>_D\({reg}, 313\))) = \(uint8_t\)\(1\); '
        rf'/\* 0x{pc}: mov byte ptr \[{reg} \+ 0x139\], 1 \*/\r?$', match[0], re.M)
    if not store or (store['guard'] == displaced and not store['fold']):
        return 'invalid'
    start, end = store.span('guard')
    raw = (match[0][:start] + match[0][end:]).replace('\r\n', '\n')
    raw = re.sub(r'\bRECOMP_(I?CALL)_SN\(', r'RECOMP_\1_S(', raw)
    raw = re.sub(r'\bRECOMP_(I?CALL)_N\(', r'RECOMP_\1(', raw)
    raw = raw.replace('RECOMP_FLAGS_DEAD(); esp += ', 'RECOMP_FLAGS_OUT(); esp += ')
    if hashlib.sha256(raw.encode()).hexdigest() != (folded if store['fold'] else plain):
        return 'invalid'
    return match.start() + start, '' if store['guard'] else predicate


def check_matches(counts):
    expected = {f'qa:{address:08X}': 1 for address in VALUES}
    expected.update({'qa:00D62E30': 2, 'qa:00D70B80': 4, 'qa:00D62EE4': 11,
                     'text:0047CDAC': 1, 'guard:0047D39B': 1})
    expected.update({'guard:' + pc: 1 for pc in _PEERS})
    expected.update({f'progress:{address:08X}': 1 for address in PROGRESS_BUILDERS})
    bad = [f'{key}={counts.get(key)!r} expected {value}' for key, value in expected.items()
           if type(counts.get(key)) is not int or counts[key] != value]
    for key in counts.keys() - expected.keys():
        if key == 'invalid:0047CDAC':
            bad.append('expected exactly one valid episode heading at text:0047CDAC')
            continue
        bad.append('unexpected ' + str(key).replace('invalid:', 'invalid guard:'))
    if bad:
        raise RuntimeError('port settings coverage mismatch; regenerate or review: ' + ', '.join(bad))


def _direct_qa(text, hit, diagnostic):
    """Scoped source tests only. No path, roster or production credit.

    Reuse the contract's owner and operand checks instead of guessing from
    the line above a read. Already projected text stays unchanged and cannot
    supply any QA or progress hits. The build always enters through prepare().
    """
    import settings_qa_contract as qa
    data = text.encode()
    owners = {h.decode() for h in qa._HEAD.findall(data) if h in qa._OWNERS}
    if not owners:
        return text
    if b'#include "functions.h"' not in data:
        # The isolated season unit test passes individual plain functions
        # without includes or a match sink. Only project pinned raw reads.
        if diagnostic:
            raise RuntimeError('QA fragment cannot provide coverage; regenerate complete source')
        sites = [s for s in qa.SITES if s.owner in owners]
        if sites and b'ss_port_qa_value' not in data:
            code = qa._mask(data, sites[0].owner)[0]
            if hashlib.sha256(qa._normal(code)).hexdigest() != qa._OWNER_SHA[sites[0].owner]:
                raise RuntimeError('unverified QA fragment; review ' + sites[0].owner)
            for site, m in reversed(list(zip(sites, qa._LITERAL.finditer(code), strict=True))):
                at = m.start() - site.operand.index(b'0x')
                if data[at:at + len(site.operand)] != site.operand:
                    raise RuntimeError('unverified QA fragment span')
                data = data[:at] + f'ss_port_qa_value({site.key})'.encode() + data[at + len(site.operand):]
        return data.decode()
    if b'ss_port_qa_value' in data:
        if qa._LITERAL.search(qa._mask(data, '')[0]):
            raise RuntimeError('mixed QA input; regenerate with QA deferred to build')
        return text
    units = {s.unit for s in qa.SITES if s.owner in owners}
    if len(units) != 1:
        raise RuntimeError('ambiguous QA owners; regenerate or review')
    import guest_address
    name = f'functions_{units.pop():04d}.c'
    record, include, bounds = qa._scan('splitsecond', name, data,
                                      folded=bool(guest_address.DONE.search(data)))
    projected = qa._render(record, record, data, include, bounds)
    for read in record.reads:
        hit('qa:00' + read.site.address)
    for owner in record.progress:
        hit('progress:' + owner)
    return projected.output.decode()


def settings_hooks(text, scopes=True, matches=None, *, defer_qa=False):
    """Lift retains every raw operand. Production builds project QA separately.

    Direct scoped calls remain available to fragment tests. Their textual
    replacement counts alone cannot authorise a build.
    """
    def hit(key, count=1):
        if matches is not None:
            matches[key] = matches.get(key, 0) + count

    is_bytes = isinstance(text, bytes)
    if is_bytes:
        text = text.decode('utf-8')
    guard = _d39b_site(text)
    if guard == 'invalid':
        hit('invalid:0047D39B')
        if matches is None:
            raise RuntimeError('invalid guard:0047D39B')
        # Do not let another rewrite consume a damaged guard or earn
        # credit from it. The independent heading can still be counted.
        if ('0x0047AE82:' in text or '0x0080E3AA:' in text
                or any(f'void sub_{a:08X}(void) {{' in text for a in PROGRESS_BUILDERS)
                or any(f'MEM{32 if k in (3, 4) else 8}(0x{a:X})' in text for a, k in VALUES.items())):
            raise RuntimeError('overlapping rewrite in invalid guard:0047D39B')
    elif guard:
        at, prior = guard
        if not prior:
            text = text[:at] + _D39B_IF + text[at:]
    peers = {pc: _peer_site(text, pc) for pc in _PEERS}
    invalid = [pc for pc, site in peers.items() if site == 'invalid']
    if invalid:
        for pc in invalid:
            hit('invalid:' + pc)
        if matches is None:
            raise RuntimeError('invalid guard:' + ', '.join(invalid))
        return text.encode('utf-8') if is_bytes else text
    for at, predicate in sorted((site for site in peers.values() if site), reverse=True):
        text = text[:at] + predicate + text[at:]
    changed = False
    direct = scopes and not defer_qa
    if direct:
        text = _direct_qa(text, hit, matches is not None)
    # QA may select an episode with no saved order. Keep the original OFF path.
    site = _heading_site(text) if scopes else None
    if site == 'invalid':
        if matches is None:
            raise RuntimeError('invalid episode heading at text:0047CDAC')
        hit('invalid:0047CDAC')
    elif site:
        if site == 'original':
            at = text.rindex('RECOMP_CALL', 0, text.index('0x0047CDAC:'))
            nl = '\r\n' if text.endswith('\r\n    ', 0, at) else '\n'
            text = text[:at] + _HEADING_QA + nl + '    else ' + text[at:]
        hit('text:0047CDAC')
        changed = True
    scoped = False
    for address in (PROGRESS_BUILDERS if direct and '#include "functions.h"' not in text else ()):
        name = f'sub_{address:08X}'
        marker = f'static void {name}_progress(void);'
        head = f'void {name}(void) {{'
        if head in text and marker not in text:
            wrapper = (marker + '\n' + head + '\n'
                       f'    ss_port_progress_begin(); {name}_progress(); ss_port_progress_end();\n'
                       f'}}\nstatic void {name}_progress(void) {{')
            text = text.replace(head, wrapper, 1)
            scoped = True
            hit(f'progress:{address:08X}')
    decl = 'extern uint32_t ss_port_qa_value(int);'
    if changed and decl not in text.splitlines():
        text = re.sub(r'(#include "functions.h"(\r?\n))', lambda m: m[0] + decl + m[2], text, count=1)
        if matches is not None and decl not in text.splitlines():
            raise RuntimeError('port settings QA declaration matched zero times')
    scope_decl = 'extern void ss_port_progress_begin(void);\nextern void ss_port_progress_end(void);\n'
    if scoped and scope_decl not in text:
        text = re.sub(r'(#include "functions.h"\r?\n)', lambda m: m.group(0) + scope_decl, text, count=1)
        if matches is not None and scope_decl not in text:
            raise RuntimeError('port settings progress declaration matched zero times')
    valid = guard is not None and guard != 'invalid'
    if valid:
        # Heading/declaration edits can move the owner in the final unit.
        current = _d39b_site(text)
        if not isinstance(current, tuple) or not current[1]:
            hit('invalid:0047D39B')
            raise RuntimeError('failed to verify guard:0047D39B')
    hit('guard:0047D39B', int(valid))
    for pc, site in peers.items():
        if site:
            current = _peer_site(text, pc)
            if not isinstance(current, tuple) or current[1]:
                hit('invalid:' + pc)
                raise RuntimeError('failed to verify guard:' + pc)
        hit('guard:' + pc, int(bool(site)))
    return text.encode('utf-8') if is_bytes else text
