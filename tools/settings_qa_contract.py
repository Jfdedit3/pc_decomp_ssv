"""C contract for splitsecond functions_NNNN.c before address erasure.

Pass the exact UTF-8 bytes consumed, module 'splitsecond' and report basename.
Use observe() at lift, retaining reads. At build project() runs just before
settings (before guest_address.fold, if enabled). This isolated stage owns
QA reads and progress wrappers ONLY. Run guards and the independent heading
adapter separately. validate_output() rederives this stage from raw bytes.
No prior call, submitted fold result or observation record grants credit.

Bounded generated dialect, not a C parser. The owner pins are regression
constraints on raw executable C, not approval of the source or its x86 origin.
The caller owns the physical roster, snapshot, facts and all other stages.
"""
from dataclasses import dataclass
from hashlib import sha256
import re


class QAError(ValueError):
    """Stop the complete transaction, including all sibling units."""


@dataclass(frozen=True, slots=True)
class Site:
    unit: int
    owner: str
    block: str
    pc: str
    address: str
    width: int
    key: int
    role: str
    edge: str
    target: str
    fallthrough: str

    @property
    def operand(self):
        return f'MEM{self.width}(0x{self.address})'.encode('ascii')

    @property
    def operand_index(self):
        return 1 if self.width == 32 else 0


# CMP operand 0 captured into _flag_a vs the specified RHS. MOVSS operand
# 1 feeds xmm0.low with upper clear. Preserve repeated PCs across owners.
# TU  owner    block    pc       address bits key role    edge taken    fallthrough
_ROWS = """
0025 004735C0 004735F5 0047360E D62B80   8  6  cmp:0   NE 004736FA 0047361F
0026 00479790 00487090 00487090 D62EE4   8  6  cmp:0   EQ 0048709C 00487099
0028 004852F0 00485348 00485348 D62EE4   8  6  cmp:0   NE 00485341 00485351
0029 004867D0 00485348 00485348 D62EE4   8  6  cmp:0   NE 00485341 00485351
0029 00486800 0048680D 0048680D D62EE4   8  6  cmp:0   EQ 0048681B 00486816
0029 004868E0 004869FF 004869FF D62EE4   8  6  cmp:0   NE 00486A15 00486A0B
0029 00486DC0 00486E33 00486E3B D62EE4   8  6  cmp:0   NE 00486E4A 00486E44
0029 00486EC0 00486E33 00486E3B D62EE4   8  6  cmp:0   NE 00486E4A 00486E44
0029 00487070 00487090 00487090 D62EE4   8  6  cmp:0   EQ 0048709C 00487099
0035 004AF900 004AF9DD 004AF9DD D64498   8  1  cmp:0   EQ 004AF9F0 004AF9E6
0035 004AF900 004AF9E6 004AF9E6 D0D0A0  32  3  movss   JMP 004AFA09 -
0035 004AF900 004AF9F0 004AF9F0 D644A0   8  2  cmp:0   EQ 004AFA03 004AF9F9
0035 004AF900 004AF9F9 004AF9F9 D0D0A8  32  4  movss   JMP 004AFA09 -
0055 0051AA10 0051AD76 0051AD76 D657C4   8  5  cmp:al  EQ 0051AD8B 0051AD7E
0208 007749D0 007749D0 007749D0 D62E30   8  6  cmp:0   EQ 007749DE 007749D9
0208 00775E40 00775E49 00775E49 D62E30   8  6  cmp:0   NE 00775E55 00775E52
0209 00779460 00779460 00779460 D70B80   8  6  cmp:0   EQ 0077946C 00779469
0209 00779480 00779480 00779480 D70B80   8  6  cmp:0   NE 00779492 00779489
0209 007794B0 007794B0 007794B0 D70B80   8  6  cmp:0   NE 007794C3 007794B9
0209 007796F0 007796F0 00779724 D70B80   8  6  cmp:0   NE 00779C4B 00779731
0209 0077ABB0 0077ABE5 0077ABEA D62EE4   8  0  cmp:bl  EQ 0077ABF8 0077ABF2
0209 0077AF70 0077B09F 0077B09F D62EE4   8  0  cmp:0   EQ 0077B0AF 0077B0A8
0263 008722F0 00872435 00872435 D62EE4   8  6  cmp:0   NE 00872449 0087243E
"""
SITES = tuple(Site(int(u), o, b, p, a, int(w), int(k), *role)
              for u, o, b, p, a, w, k, *role in
              (line.split() for line in _ROWS.strip().splitlines()))
_PROGRESS = {208: ('00773F10', '00774EA0', '00775160', '007751F0'),
             209: ('00779C70', '0077A980', '0077AC40', '0077ABB0', '0077AF70')}
# Other direct uses in this revision. Address pushes register parameters.
_STORES = ('D62B80', 'D62E30', 'D62EE4')
_PUSHES = {574: ('D62B80',), 575: ('D62E30', 'D62EE4'),
           576: ('D0D0A0', 'D0D0A8', 'D64498', 'D644A0'),
           580: ('D657C4',), 590: ('D70B80',)}
_PCS = frozenset(s.pc.encode() for s in SITES)
_ADDRESSES = frozenset(s.address.encode() for s in SITES)
_OWNERS = frozenset(s.owner.encode() for s in SITES) | {
    o.encode() for names in _PROGRESS.values() for o in names}


@dataclass(frozen=True, slots=True)
class Read:
    site: Site
    span: tuple[int, int]  # half-open byte offsets, including MEM and parentheses


@dataclass(frozen=True, slots=True)
class Observation:
    module: str
    destination: str
    sha256: str
    reads: tuple[Read, ...]
    progress: tuple[str, ...]


@dataclass(frozen=True, slots=True)
class Projection:
    raw: Observation
    before: Observation  # after optional fold
    output: bytes
    sha256: str
    call_spans: tuple[tuple[int, int], ...]  # corresponding order in output


def _require(ok, message):
    if not ok:
        raise QAError(message)


def _unit(module, destination):
    _require(module == 'splitsecond', f'wrong QA module {module!r}')
    m = re.fullmatch(r'functions_([0-9]{4})\.c', destination)
    _require(m and int(m[1]) < 725, f'unlisted QA destination {destination!r}')
    return int(m[1])


# C comments and literals cannot supply executable evidence. Preserve byte
# offsets and newlines, even with UTF-8 prose. Reject line splices before
# tokenization. A generated PC annotation starts with the address and colon.
_TOKEN = re.compile(rb'/\*.*?(?:\*/|\Z)|//[^\r\n]*|"(?:\\.|[^"\\\r\n])*"|'
                    rb"'(?:\\.|[^'\\\r\n])*'|[\"']", re.S)
_PC = re.compile(rb'0[xX]([0-9a-fA-F]{8})\s*:')
_LITERAL = re.compile(rb'0[xX]0*(' + b'|'.join(sorted(_ADDRESSES)) +
                      rb')(?![0-9a-fA-F])|' +
                      rb'\b(?:' + b'|'.join(str(int(a, 16)).encode() for a in sorted(_ADDRESSES))
                      + rb')(?!\d)', re.I)
_HEAD = re.compile(rb'^void sub_([0-9A-F]{8})\(void\) \{[ \t]*\r?$', re.M)
_ENTER = re.compile(rb'RECOMP_ENTER\s*\(\s*0x([0-9A-Fa-f]{8})', re.I)
_DEF = re.compile(rb'\bvoid\s+sub_([0-9A-Fa-f]{8})\b')
_LABEL = re.compile(rb'^L_([0-9A-F]{8}):', re.M)
_INCLUDE = re.compile(rb'^#include "functions.h"(\r?\n)', re.M)


def _mask(data, where):
    marks, compares = [], []

    def hide(m):
        token = m[0]
        if token.startswith(b'/*'):
            _require(token.endswith(b'*/'), where + 'unfinished comment')
            content = token[2:-2].strip()
            pc = _PC.match(content)
            if pc:
                marks.append((m.start(), m.end(), pc[1].upper(), content))
            elif content.startswith(b'cmp MEM') and _LITERAL.search(content):
                compares.append((m.start(), m.end(), content))
        elif not token.startswith(b'//'):
            _require(len(token) > 1, where + 'unfinished literal')
            return b'@' * len(token)
        if b'\n' not in token:
            return b' ' * len(token)
        return re.sub(rb'[^\r\n]+', lambda part: b' ' * len(part[0]), token)

    return _TOKEN.sub(hide, data), marks, compares


def _normal(code):
    return b' '.join(code.split())


# Additional structural check against nonlocal rerouting or dead copies.
# SHA-256 of _normal(masked raw definition through its closing brace).
# These pin the 20 raw owners including all control flow and both zero
# consumers. No output or transformed owner is pinned.
_OWNER_SHA = {
    '004735C0': '897f5b51c1fe7ac1fb1957242915283c7949ef81173ef824c1e40a813dafea7b',
    '00479790': '53f0b6719e70bf7f276adc085ea93058aaa4165e34d528a1999ccce361a8462b',
    '004852F0': '7c5317556200567b5a3e0d196a12db1c084f545338c721ff44b24d495b11761a',
    '004867D0': 'f673c9158493da0aed94d32b7019553e7bfe21e5e884d3c8b001c9726b947b3c',
    '00486800': '1cdb0685d61600f4cb875fdbcab7e96b7033fa1a3b588b610b6c3bd55822119c',
    '004868E0': '58e0cd2463af6afe3346daead8714043548ee6657564d16f50d12b7942213bbe',
    '00486DC0': 'b94b46ce4adcc53828fb2765f900c4ce3ca17a0b9792436e5ae8821e5abdb0aa',
    '00486EC0': '587ee8f5868c11bfaefd651ac175385abd171959bce428b8014957e616805116',
    '00487070': '3e8caf606bdfd20224135b4d8061f7b735fb0f6c1d0ff569955e3402da9027e6',
    '004AF900': '24fb5e6b556b5dd1c1615e8dfef3bfae8f81dfeb1dab6560ddeac5c7eaac58c5',
    '0051AA10': 'f5a987f726b32182d22792a314497d1286cafc3805ffca45e7e5c75a038923f3',
    '007749D0': '2c08a834013de9e439471da1414bd7cd5e16022d81afb1e2b36aff2d2e8dcb75',
    '00775E40': '5d63db3b94223bb709f3e24d52c9af6af049dc26feb59ab0b37e807e74888cf0',
    '00779460': '50baec8e68908222e64673ab15ac46a3a6d376266eafe364c3e38890f3eff2fe',
    '00779480': 'd0af603d736b88e17d7b99ad548e78c20bb2a924094e163738363a392c9b6dad',
    '007794B0': 'b40c23da8dcafc1292ad47e9fb77a0a2af8a9d7a3a6e340f712865bea6b4a200',
    '007796F0': 'd6bd24fd68e340a2a17071534df081035bca8b04377a3d984cf361ded9cbbecc',
    '0077ABB0': '75acda793b2a0a5c84fc049769fc1f25a1adadce5e1848ba45e6d35bb8d54a33',
    '0077AF70': 'af6ec04df9d6f1c5f3507255aeddc6a850f74443264bbcf81e6954a0456b5f8c',
    '008722F0': 'a749637922e965e0db188930ca023247e66f4b873204ed81227cabfa29423314',
}


def _zero_context(site, left, after_edge, folded, at):
    # Validate both lock-list builders through their joins and consumers,
    # including call targets that guest_address can redirect via facts.
    if site.pc == '0077ABEA':
        offset, join, call, rhs = 16, '0077ABFF', '00773870', 'LO8(ebx)'
        source = 'MEM8_D(eax, 8)' if folded else 'MEM8(eax + 0x8)'
        _require(b'ebx = 0;' in left, at + 'missing BL initialization')
    else:
        offset, join, call, rhs = 20, '0077B0B7', '007736C0', '0'
        source = 'MEM8_D(ebx + ebp * 8, 4)' if folded else 'MEM8(ebx + ebp * 8 + 0x4)'
    take = '_sp = RECOMP_PTR(esp); ' if folded else ''
    slot = f'_S({offset})' if folded else f'(esp + 0x{offset:X})'
    branch = (f' {take}MEM8{slot} = (uint8_t)({rhs}); goto L_{join}; '
              f'L_{site.target}: SET_LO8(ecx, {source}); '
              f'{take}MEM8{slot} = (uint8_t)(LO8(ecx)); L_{join}: ')
    consume = (f'{take}edx = MEM32{slot}; ecx = MEM32(0xD584E0); ' +
               ('PUSH32_S(-4, edx); PUSH32_S(-8, eax); ' if folded else
                'PUSH32(esp, edx); PUSH32(esp, eax); '))
    calls = ('RECOMP_CALL_S(-12, ', 'RECOMP_CALL_SN(-12, ') if folded else ('RECOMP_CALL(',)
    _require(after_edge.startswith(branch.encode()) and
             any((consume + c + f'sub_{call});').encode() in after_edge for c in calls),
             at + 'invalid progress join or consumer')


def _check_role(site, code, bounds, hit, marker, compare, folded, where):
    """Match the executable use, then cross-check its attached annotations."""
    start, end = bounds
    operand = site.operand
    pos = hit.start() - operand.index(b'0x')
    stop = pos + len(operand)
    at = f'{where}sub_{site.owner} PC {site.pc} '
    _require(start <= pos < stop <= end and code[pos:stop] == operand,
             at + f'expected {operand.decode()} in this owner')
    labels = _LABEL.findall(code, start, pos)
    _require(labels and labels[-1] == site.block.encode(), at + 'wrong block')
    left, right = _normal(code[start:pos]), _normal(code[stop:end])
    mpos, mend, _, content = marker
    addr = site.address.lower()
    if site.width == 32:
        asm = f'movss xmm0, dword ptr [0x{addr}]'
        lead, tail = b'_xmm[0].u64[0] =', b'; _xmm[0].u64[1] = 0;'
        _require(stop <= mpos < end and _normal(code[stop:mpos]) == tail,
                 at + 'detached MOVSS annotation')
        use = tail + f' goto L_{site.target};'.encode()
    else:
        rhs = site.role.split(':')[1]
        reg = {'al': 'LO8(eax)', 'bl': 'LO8(ebx)', '0': '0'}[rhs]
        asm = f'cmp byte ptr [0x{addr}], {rhs}'
        lead = b'_flag_a = (uint32_t)('
        cpos, cend, comment = compare
        _require(start <= cpos < cend <= mpos < mend <= pos
                 and not code[cend:mpos].strip() and _normal(code[mend:pos]) == lead
                 and comment == b'cmp ' + operand + b', ' + reg.encode(),
                 at + 'stale or detached CMP annotation')
        between = {
            '0047360E': ('_sp = RECOMP_PTR(esp); MEM32_S(28) = ebx; ' if folded
                         else 'MEM32(esp + 0x1C) = ebx; '),
            '00485348': 'RECOMP_BACKEDGE(); ',
            '004869FF': ('ecx = MEM32_D(eax, 12); ' if folded
                         else 'ecx = MEM32(eax + 0xC); '),
        }.get(site.pc, '')
        use = (f') << 24; _flag_b = (uint32_t)({reg}) << 24; '
               '_cf = (uint32_t)CMP_B(_flag_a, _flag_b); '
               '_flag_k = FK_NARROW(FK_CMP, 24); '
               f'{between}if (CMP_{site.edge}(_flag_a, _flag_b)) '
               f'goto L_{site.target}; L_{site.fallthrough}:').encode()
    _require(left.endswith(lead) and right.startswith(use), at + 'wrong role or edge')
    if site.key == 0:
        _zero_context(site, left, right[len(use):], folded, at)
    _require(content == f'0x{site.pc}: {asm}'.encode(), at + 'instruction annotation mismatch')
    return Read(site, (pos, stop))


def _owners(code, expected, progress, where):
    wanted = {s.owner.encode() for s in expected} | {o.encode() for o in progress}
    for pattern in (_HEAD, _DEF, _ENTER):
        found = [name.upper() for name in pattern.findall(code) if name.upper() in _OWNERS]
        _require(found == sorted(wanted),
                 where + 'missing, duplicate or misplaced QA/progress owner or entry')
    bounds = {}
    for head in _HEAD.finditer(code):
        if head[1] not in wanted:
            continue
        owner = head[1].decode()
        end = code.find(b'\n}', head.end())
        body = code[head.start():end + 2]
        _require(end >= 0 and _ENTER.findall(body) == [head[1]]
                 and _HEAD.findall(body) == [head[1]], where + 'invalid owner ' + owner)
        prefix = code[:head.start()]
        _require(prefix.count(b'{') == prefix.count(b'}'), where + 'nested owner ' + owner)
        bounds[owner] = (head.start(), end + 2)
    return bounds


# hook_ai_fps legitimately edits this one owner between emission and build.
# Pin the pre-hook executable separately. Never strip host code from a candidate.
_EMITTED_AI = '08e0fd60ad4f2b015e07172eb605b95e67225d0f141b899c088a89fe8bc4de67'


def _scan(module, dest, data, folded=False, *, emitted=False):
    unit = _unit(module, dest)
    where = f'{module}/{dest} ' + ('folded ' if folded else 'raw ')
    _require(type(data) is bytes, where + 'pass bytes or explicitly encode text as UTF-8')
    data.decode('utf-8')
    _require(b'\0' not in data and not re.search(rb'(?:\\|\?\?/)[ \t\v\f]*[\r\n]|\r(?!\n)', data),
             where + 'unsupported line splice, NUL or line ending')
    expected = tuple(s for s in SITES if s.unit == unit)
    progress = _PROGRESS.get(unit, ())
    code, marks, compares = _mask(data, where)
    _require(not re.search(rb'\bss_port_(?:qa_value|progress_begin|progress_end)\b|'
                           rb'\bsub_[0-9A-F]{8}_progress\b', code),
             where + 'adapted or mixed input; regenerate with QA deferred to scoped build')
    includes = []
    for directive in re.finditer(rb'^[ \t\v\f]*#.*$', code, re.M):
        line = data[directive.start():directive.end()].rstrip()
        _require(line in (b'#define RECOMP_GENERATED_CODE', b'#include "functions.h"',
                          b'#include "ss_livery.h"'), where + 'unexpected directive')
        if line == b'#include "functions.h"':
            includes.append(_INCLUDE.match(data, directive.start()))
    _require(len(includes) == 1 and includes[0], where + 'expected one functions.h include')
    bounds = _owners(code, expected, progress, where)
    _require(all(start >= includes[0].end() for start, _ in bounds.values()),
             where + 'functions.h must precede all QA/progress definitions')
    hits = list(_LITERAL.finditer(code))
    nonreads = _STORES if unit == 213 else _PUSHES.get(unit, ())
    _require(len(hits) == len(expected) + len(nonreads),
             where + 'wrong absolute QA reference count or unexpected operand')
    for address, hit in zip(nonreads, hits):
        if unit == 213:
            form = f'MEM8(0x{address}) = (uint8_t)(LO8(eax));'
        elif folded:
            form = rf'PUSH32_S\(-?\d+, 0x00{address}u\);'
        else:
            form = f'PUSH32(esp, 0x00{address}u);'
        end = code.find(b'\n', hit.end())
        line = code[code.rfind(b'\n', 0, hit.start()) + 1:end if end >= 0 else None].strip()
        if folded and unit != 213:
            valid = re.fullmatch(form.encode(), line.removeprefix(b'_sp = RECOMP_PTR(esp); '))
        else:
            valid = line == form.encode()
        _require(valid, where + f'unexpected use of {address}')
    pcs = [m for m in marks if m[2] in _PCS]
    _require([m[2] for m in pcs] == [s.pc.encode() for s in expected]
             and len(compares) == sum(s.width == 8 for s in expected),
             where + 'missing, duplicate, stale or detached QA annotation')
    cmp_iter = iter(compares)
    reads = []
    for site, hit, mark in zip(expected, hits, pcs):
        cmp = next(cmp_iter) if site.width == 8 else None
        read = _check_role(site, code, bounds[site.owner], hit, mark, cmp, folded, where)
        lo, hi = (cmp[0], read.span[0]) if cmp else (read.span[1], mark[1])
        _require(sum(lo <= m[0] < hi for m in marks) == 1,
                 where + 'interrupted annotation at ' + site.pc)
        reads.append(read)
    if not folded:
        for owner in dict.fromkeys(s.owner for s in expected):
            body = code[slice(*bounds[owner])]
            pin = _EMITTED_AI if emitted and owner == '0051AA10' else _OWNER_SHA[owner]
            _require(sha256(_normal(body)).hexdigest() == pin,
                     where + f'sub_{owner} executable changed; review raw owner and consumers')
    record = Observation(module, dest, sha256(data).hexdigest(), tuple(reads), progress)
    return record, includes[0], bounds


def observe(module, destination, source, *, emitted=False):
    """Validate raw bytes, without erasing any address or introducing scopes."""
    return _scan(module, destination, source, emitted=emitted)[0]


def observe_all(module, sources):
    """Validate (basename, raw bytes) pairs before aggregation. No dict collapse.

    May be used with a QA fixture subset. The caller separately requires its
    complete planned roster, path containment and distinct physical files.
    """
    units = {}
    for name, data in sources:
        _require(name not in units, f'duplicate physical QA input {name}')
        units[name] = observe(module, name, data)
    seen = tuple(r.site for name in sorted(units) for r in units[name].reads)
    _require(seen == SITES, 'incomplete physical QA inventory; expected all 23 slots')
    return tuple(units.values())


def _render(raw, before, data, include, bounds):
    if not before.reads:
        return Projection(raw, before, data, before.sha256, ())
    decl = b'extern uint32_t ss_port_qa_value(int);' + include[1]
    if before.progress:
        decl = (b'extern void ss_port_progress_begin(void);\n'
                b'extern void ss_port_progress_end(void);\n' + decl)
    edits = [(include.end(), include.end(), decl, False)]
    for owner in before.progress:
        name = f'sub_{owner}'
        head = f'void {name}(void) {{'
        start = bounds[owner][0]
        wrapper = (f'static void {name}_progress(void);\n{head}\n'
                   f'    ss_port_progress_begin(); {name}_progress(); ss_port_progress_end();\n'
                   f'}}\nstatic void {name}_progress(void) {{')
        edits.append((start, start + len(head), wrapper.encode(), False))
    for read in before.reads:
        edits.append((*read.span, f'ss_port_qa_value({read.site.key})'.encode(), True))
    out, spans, at = bytearray(), [], 0
    for start, stop, replacement, call in sorted(edits):
        _require(at <= start, before.destination + ' overlapping edits')
        out.extend(data[at:start])
        if call:
            spans.append((len(out), len(out) + len(replacement)))
        out.extend(replacement)
        at = stop
    out.extend(data[at:])
    return Projection(raw, before, bytes(out), sha256(out).hexdigest(), tuple(spans))


def project(module, destination, source, *, fold=False, facts=None):
    """Derive exactly the allowed QA+scopes output, always starting from raw.

    If requested invoke the project's trusted guest_address.fold here once.
    The caller must supply validated facts for this module and input set.
    No pre-folded or already-scoped argument is accepted as origin evidence.
    """
    return project_stage(module, destination, source, fold=fold, facts=facts)[1]


def project_stage(module, destination, source, *, fold=False, facts=None):
    """Also return the exact bytes before settings for PGO and job accounting."""
    raw, include, bounds = _scan(module, destination, source)
    _require(fold or facts is None, 'fold facts provided with fold disabled')
    if not fold:
        return source, _render(raw, raw, source, include, bounds)
    import guest_address
    data = guest_address.fold(source, facts)
    before, include, bounds = _scan(module, destination, data, folded=True)
    return data, _render(raw, before, data, include, bounds)


def validate_output(module, destination, source, output, *, fold=False, facts=None):
    """Compare every byte, including declarations, scopes and untouched text."""
    plan = project(module, destination, source, fold=fold, facts=facts)
    _require(type(output) is bytes and output == plan.output,
             f'{destination} QA output differs from validated operands, scopes or preserved bytes')
    return plan
