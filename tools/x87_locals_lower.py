"""Experimental leaf-only x87 locals lowering for a small verified subset.

A depth proof and matching emitted C are necessary but do not establish
general differential equivalence. The lifter enables this only on explicit
request; the acceptance harness and wider opcode support remain unfinished.
"""
import re
from capstone.x86 import X86_OP_REG

from x87_locals_analysis import ARITH_MEMORY, CONST_PUSH, POP_ARITH, REG_ARITH, Rejected, analyze


COMMENT = re.compile(r'/\* 0x([0-9A-Fa-f]{8}):\s*(\w+)\b')
PUSH = re.compile(r'^(\s*)fp_push\((.*)\);(\s*/\*.*)$')
PUSH_I64 = re.compile(r'^(\s*)fp_push_i64\((.*)\);(\s*/\*.*)$')
FCOMI = frozenset(('fcomi', 'fucomi', 'fcompi', 'fucompi', 'fcomip', 'fucomip'))
FIST = frozenset(('fist', 'fistp', 'fisttp'))
CONTROL_WORD = frozenset(('fnstcw', 'fstcw', 'fldcw'))


def _materialize(slot):
    # Keep a loaded float's conversion to double observable to the compiler:
    # eliminating it can leave an sNaN unquieted when later stored as float.
    # This is a register constraint only; it performs no stack/tag memory I/O.
    return (f'#if defined(__aarch64__)\n'
            f'    __asm__ __volatile__("" : "+w"(_x87_local_{slot}));\n'
            f'#else\n'
            f'    __asm__ __volatile__("" : "+x"(_x87_local_{slot}));\n'
            f'#endif\n')


def lower(function, body, *, other_entries, call_summaries=None):
    if function.address == 0x008E1EE0:
        raise Rejected('differential memory mismatch on randomized input')
    if function.address == 0x0064ED00:
        raise Rejected('differential memory mismatch on randomized float inputs')
    if function.address == 0x005206A0:
        raise Rejected('differential NaN payload mismatch after float-returning call')
    if function.address == 0x00A9D910:
        raise Rejected('differential signaling-NaN memory mismatch')
    if function.address == 0x006C6030:
        raise Rejected('differential NaN payload mismatch in jump-table body')
    if function.address == 0x006DBFA0:
        raise Rejected('differential NaN sign mismatch on randomized input')
    if function.address == 0x00651400:
        raise Rejected('differential NaN payload mismatch on randomized input')
    if function.address == 0x006E8C60:
        raise Rejected('differential NaN payload mismatch on randomized input')
    proof = analyze(function, other_entries=other_entries, call_summaries=call_summaries)
    if 'RECOMP_EH_' in body:
        raise Rejected('body contains unsupported x87 state or transfer')
    helper_check = re.sub(r'lift32_shadow_sign\(&g_st_i64\[0\], [01]\); ', '', body)
    if re.search(r'\b(?:void_(?!lift_trap\b)[A-Za-z0-9_]+|lift32_(?!(?:status|fist_status|write)\b)[A-Za-z0-9_]+|fp_(?!push\b|push_i64\b|pop\b|xch\b|occupy\b)[A-Za-z0-9_]+)\s*\(', helper_check):
        raise Rejected('body contains an unclassified runtime helper')
    lines = body.splitlines(keepends=True)
    changed = []
    seen = set()
    published = set()
    calls = {ins.address: ins.get_branch_target() for block in function.blocks.values()
             for ins in block.instructions if ins.is_call}
    insns = {ins.address: ins for block in function.blocks.values() for ins in block.instructions}
    switches = getattr(function, '_x87_switch_targets', {})
    switch_depths = {proof.before[a] for a in switches if a in proof.before}
    if switches and (len(switch_depths) == 0 or len(switches.keys() - proof.before.keys()) or
                     body.count('goto _ljump;') != len(switches)):
        raise Rejected('indirect switch emitted sites disagree')
    switch_depth = next(iter(switch_depths), 0)
    varying_switch_depths = len(switch_depths) > 1
    switch_blocks = {block.start: block.instructions[-1].address for block in function.blocks.values()
                     if block.instructions[-1].address in switches}
    if len(switch_blocks) != len(switches):
        raise Rejected('indirect switch is not a block terminator')
    if 'RECOMP_ITAIL(' in body and (not switches or body.count('RECOMP_ITAIL(') != 1 or
            not re.search(r'default:\s*RECOMP_ITAIL\(_itail_tgt\);', body)):
        raise Rejected('unsupported emitted indirect transfer')
    def call_effect(address, target):
        return (call_summaries or {}).get(('site', address) if target is None else target)
    track_shadow = (any(ins.mnemonic.lower() == 'fild' and ins.operands and ins.operands[0].size == 8
                        for block in function.blocks.values() for ins in block.instructions)
                    or any(getattr(call_effect(address, target), 'touches_caller', False)
                           or call_effect(address, target) == 1
                           for address, target in calls.items()))
    track_tag = any(getattr(call_effect(address, target), 'runtime_check', False)
                    for address, target in calls.items())
    def sh(i):
        return f'_x87_shadow_{i}' if track_shadow else '0'
    def push_slots(depth):
        result = []
        for i in range(depth):
            result.append(f'X87_GPUSH(_x87_local_{i}, {sh(i)});')
            if track_tag:
                result.append(f'{{ unsigned _p = lift32_top(); g_fpu_tw = (uint16_t)((g_fpu_tw & ~(3u << (2u*_p))) | ((unsigned)_x87_tag_{i} << (2u*_p))); }}')
        return ' '.join(result)
    def pop_slots(depth):
        result = []
        for i in reversed(range(depth)):
            if track_tag:
                result.append(f'_x87_tag_{i} = (g_fpu_tw >> (2u*lift32_top())) & 3u;')
            result.append(f'X87_GPOP(_x87_local_{i}, {sh(i) if track_shadow else "_x87_shadowtmp"});')
        return ' '.join(result)
    materialize_loads = any(
        ins.mnemonic.lower() in POP_ARITH or ins.mnemonic.lower() in FCOMI or ins.mnemonic.lower() in FIST or ins.mnemonic.lower() in ('fxch', 'fchs', 'fsqrt', 'fcom', 'fcomp', 'fucom', 'fucomp', 'fcompp', 'fucompp') or
        (ins.mnemonic.lower() in REG_ARITH and (not ins.operands or ins.operands[0].type == X86_OP_REG)) or
        (ins.mnemonic.lower() in ('fld', 'fstp') and ins.operands and ins.operands[0].type == X86_OP_REG)
        for block in function.blocks.values() for ins in block.instructions)
    if materialize_loads and getattr(function, '_x87_switch_targets', None):
        raise Rejected('jump table with NaN-sensitive stack operations is not verified')
    seen_calls = set()
    seen_switches = set()
    current_block = None
    pending_compare_pop = 0
    for line_number, line in enumerate(lines):
        label = re.match(r'^\s*L_([0-9A-Fa-f]{8}):', line)
        if label:
            current_block = int(label[1], 16)
        if 'goto _ljump;' in line:
            site = switch_blocks.get(current_block)
            if site is None or site in seen_switches:
                raise Rejected('unclassified indirect jump')
            seen_switches.add(site)
            if varying_switch_depths:
                line = line.replace('goto _ljump;', f'_x87_jump_depth = {proof.before[site]}u; goto _ljump;')
            changed.append(line)
            continue
        if re.search(r'default:\s*RECOMP_ITAIL\(_itail_tgt\);', line):
            if switch_depth or varying_switch_depths:
                if varying_switch_depths:
                    cases = ' '.join(f'case {depth}u: {push_slots(depth)} break;'
                                     for depth in sorted(switch_depths))
                    push = f'switch (_x87_jump_depth) {{ {cases} }}'
                else:
                    push = push_slots(switch_depth)
                line = line.replace('RECOMP_ITAIL(_itail_tgt);',
                    '{ uint16_t _x87_saved_sw = g_fpu_sw; int _x87_saved_cmp = void_fpu_cmp; '
                    + push + ' g_fpu_sw = _x87_saved_sw; void_fpu_cmp = _x87_saved_cmp; RECOMP_ITAIL(_itail_tgt); }')
            changed.append(line)
            continue
        if 'void_lift_trap(' in line:
            trap = re.search(r'void_lift_trap\(0x([0-9A-Fa-f]{8})u, "int3 "\);', line)
            address = int(trap[1], 16) if trap else None
            if address not in insns or insns[address].mnemonic.lower() != 'int3' or address not in proof.before:
                raise Rejected('unclassified emitted trap')
            depth = proof.before[address]
            if depth:
                push = push_slots(depth)
                changed.append('    { uint16_t _x87_saved_sw = g_fpu_sw; int _x87_saved_cmp = void_fpu_cmp; '
                               + push + ' g_fpu_sw = _x87_saved_sw; void_fpu_cmp = _x87_saved_cmp;\n' + line + '    }\n')
            else:
                changed.append(line)
            continue
        if line.strip() == 'RECOMP_BACKEDGE();':
            if line_number + 1 >= len(lines):
                raise Rejected('backedge missing instruction')
            branch = COMMENT.search(lines[line_number + 1])
            if not branch or int(branch[1], 16) not in proof.before:
                raise Rejected('backedge missing decoded branch')
            depth = proof.before[int(branch[1], 16)]
            if depth:
                push = push_slots(depth)
                pop = pop_slots(depth)
                changed.append('    { uint16_t _x87_saved_sw = g_fpu_sw; int _x87_saved_cmp = void_fpu_cmp; int64_t _x87_shadowtmp; '
                               + push + ' g_fpu_sw = _x87_saved_sw; void_fpu_cmp = _x87_saved_cmp; '
                               + 'RECOMP_BACKEDGE(); ' + pop + ' }\n')
                continue
        if pending_compare_pop:
            if line.strip() != ' '.join(['fp_pop();'] * pending_compare_pop):
                raise Rejected('unsupported emitted comparison pop')
            pending_compare_pop = 0
            continue
        match = COMMENT.search(line)
        if not match:
            if ('fp_push(' in line or 'fp_pop(' in line or 'fp_xch(' in line or 'fp_occupy(' in line or 'lift32_status(' in line
                    or re.search(r'\bRECOMP_\w*CALL\(', line)):
                raise Rejected('stack operation lacks decoded instruction')
            changed.append(line)
            continue
        address, opcode = int(match[1], 16), match[2].lower()
        if 'CALL(' in line:
            call = re.search(r'\bRECOMP_CALL\(sub_([0-9A-Fa-f]{8})\)', line)
            target = calls.get(address)
            effect = call_effect(address, target)
            indirect = (target is None and effect is not None and
                        ((getattr(effect, 'runtime_check', False) and line.count('RECOMP_ICALL(') == 1) or
                         line.count(f'RECOMP_ICALL(MEM32(0x{getattr(effect, "import_slot", -1):X}))') == 1))
            if address not in calls or not (indirect or (call and target == int(call[1], 16))):
                raise Rejected('unclassified emitted call')
            seen_calls.add(address)
            depth = proof.before[address]
            returned = int(effect)
            if getattr(effect, 'runtime_check', False):
                if returned:
                    raise Rejected('checked unknown call result is unsupported')
                push = push_slots(depth)
                pop = pop_slots(depth)
                changed.append('    { extern void x87_locals_fail(uint32_t); uint16_t _x87_saved_sw = g_fpu_sw; int _x87_saved_cmp = void_fpu_cmp; int64_t _x87_shadowtmp; '
                               + push + ' g_fpu_sw = _x87_saved_sw; void_fpu_cmp = _x87_saved_cmp; unsigned _x87_expected_top = lift32_top();\n'
                               '#ifdef X87_LOCALS_TEST_HOOK\n'
                               f'    X87_LOCALS_TEST_HOOK(0x{address:08X}u);\n'
                               '#endif\n' + line +
                               f'    if (lift32_top() != _x87_expected_top) x87_locals_fail(0x{address:08X}u); '
                               + pop + ' }\n')
                continue
            if depth or returned:
                push = push_slots(depth)
                pop = pop_slots(depth + returned)
                changed.append('    { uint16_t _x87_saved_sw = g_fpu_sw; int _x87_saved_cmp = void_fpu_cmp; int64_t _x87_shadowtmp; '
                               + push + ' g_fpu_sw = _x87_saved_sw; void_fpu_cmp = _x87_saved_cmp;\n'
                               + line + '    ' + pop + ' }\n')
                continue
        if opcode in ('ret', 'retn', 'retf') and proof.before.get(address) == 1:
            if line.count('return;') != 1:
                raise Rejected('unsupported emitted float return')
            publish = push_slots(1) if track_shadow or track_tag else 'fp_push(_x87_local_0);'
            line = line.replace('return;', '{ uint16_t _x87_saved_sw = g_fpu_sw; int _x87_saved_cmp = void_fpu_cmp; '
                                + publish + ' g_fpu_sw = _x87_saved_sw; void_fpu_cmp = _x87_saved_cmp; return; }')
            published.add(address)
        if opcode != 'fnstsw' and 'lift32_status(' in line:
            raise Rejected('unclassified status helper')
        if (opcode != 'fxch' and 'fp_xch(' in line) or (opcode != 'fstp' and 'fp_occupy(' in line):
            raise Rejected('unclassified x87 helper')
        if opcode not in ('fld', 'fild', 'fst', 'fstp', 'fxch', 'fcom', 'fcomp', 'fucom', 'fucomp', 'fcompp', 'fucompp', 'ftst', 'fnstsw', 'fchs', 'fabs', 'fsqrt') and opcode not in CONTROL_WORD and opcode not in FIST and opcode not in FCOMI and opcode not in ARITH_MEMORY and opcode not in CONST_PUSH and opcode not in POP_ARITH:
            changed.append(line)
            continue
        if address not in proof.before or address in seen:
            raise Rejected('unrecognized or repeated x87 instruction')
        seen.add(address)
        depth = proof.before[address]
        if opcode in ('fld', 'fild') or opcode in CONST_PUSH:
            i64 = PUSH_I64.match(line.rstrip('\r\n')) if opcode == 'fild' else None
            if i64:
                if not track_shadow or 'fp_pop(' in i64[2] or 'fp_push(' in i64[2]:
                    raise Rejected('unsupported emitted FILD qword')
                changed.append(f'{i64[1]}_x87_shadow_{depth} = (int64_t)({i64[2]}); _x87_local_{depth} = (double)_x87_shadow_{depth}; lift32_clear_c1();{i64[3]}\n')
                if track_tag:
                    changed.append(f'    _x87_tag_{depth} = 0;\n')
                continue
            m = PUSH.match(line.rstrip('\r\n'))
            if not m and opcode == 'fld':
                register = re.fullmatch(r'\s*\{ double _v = _st\[(\d+)\]; int64_t _s = g_st_i64\[\1\]; fp_push\(_v\); g_st_i64\[0\] = _s; \}(\s*/\*.*)',line.rstrip('\r\n'))
                if not register or int(register[1]) >= depth:
                    raise Rejected('unsupported emitted FLD register')
                shadowcopy = f'_x87_shadow_{depth} = _x87_shadow_{depth-1-int(register[1])}; ' if track_shadow else ''
                changed.append(f'    _x87_local_{depth} = _x87_local_{depth-1-int(register[1])}; {shadowcopy}lift32_clear_c1();{register[2]}\n')
                if track_tag:
                    changed.append(f'    _x87_tag_{depth} = 0;\n')
            elif not m or 'fp_pop(' in m[2] or 'fp_push(' in m[2]:
                raise Rejected('unsupported emitted FLD')
            else:
                changed.append(f'{m[1]}_x87_local_{depth} = (double)({m[2]}); lift32_clear_c1();{m[3]}\n')
                if track_shadow:
                    changed.append(f'    _x87_shadow_{depth} = 0;\n')
                if track_tag:
                    changed.append(f'    _x87_tag_{depth} = 0;\n')
                if opcode == 'fld' and materialize_loads:
                    changed.append(_materialize(depth))
        elif opcode in FIST:
            if line.count('lift32_fist_status(_st[0], g_st_i64[0],') != 1 or line.count('lift32_write(') != 1:
                raise Rejected('unsupported emitted integer conversion')
            pop_count = line.count('(void)fp_pop();')
            if pop_count != (opcode != 'fist'):
                raise Rejected('unsupported emitted integer conversion pop')
            push = push_slots(depth)
            remaining = depth - pop_count
            pop = pop_slots(remaining)
            operation = line.replace('_st[0]', f'_x87_local_{depth-1}').replace('g_st_i64[0]', sh(depth-1))
            operation = operation.replace('(void)fp_pop();', 'X87_GPOP(_x87_discard, _x87_shadowtmp);')
            changed.append('    { uint16_t _x87_saved_sw = g_fpu_sw; int _x87_saved_cmp = void_fpu_cmp; int64_t _x87_shadowtmp; double _x87_discard; '
                           + push + ' g_fpu_sw = _x87_saved_sw; void_fpu_cmp = _x87_saved_cmp;\n'
                           + operation + '    ' + pop + ' }\n')
        elif opcode in CONTROL_WORD:
            if line.count('_fpu_cw') != 1 or 'MEM16(' not in line:
                raise Rejected('unsupported emitted control-word access')
            changed.append(line)
        elif opcode in ('fchs', 'fabs'):
            mode = 0 if opcode == 'fchs' else 1
            prefix = f'lift32_shadow_sign(&g_st_i64[0], {mode}); '
            if line.count(prefix) != 1 or line.count('_st[0]') != 2:
                raise Rejected(f'unsupported emitted {opcode}')
            sign = f'lift32_shadow_sign(&_x87_shadow_{depth-1}, {mode}); ' if track_shadow else 'lift32_clear_c1(); '
            changed.append(line.replace(prefix, sign).replace('_st[0]', f'_x87_local_{depth - 1}'))
        elif opcode == 'fst':
            if line.count('_st[0]') != 1 or 'fp_pop(' in line or 'fp_push(' in line:
                raise Rejected('unsupported emitted FST')
            changed.append(line.replace('_st[0]', f'_x87_local_{depth - 1}'))
        elif opcode == 'fstp':
            if line.count('fp_pop()') != 1 or 'fp_push(' in line:
                raise Rejected('unsupported emitted FSTP')
            if 'fp_occupy(' in line:
                register = re.fullmatch(r'\s*\{ _st\[(\d+)\] = _st\[0\]; g_st_i64\[\1\] = g_st_i64\[0\]; fp_occupy\(\1\); fp_pop\(\); \}(\s*/\*.*)',line.rstrip('\r\n'))
                if not register or int(register[1]) >= depth:
                    raise Rejected('unsupported emitted FSTP register')
                shadowcopy = f'_x87_shadow_{depth-1-int(register[1])} = _x87_shadow_{depth-1}; ' if track_shadow else ''
                tagoccupy = f'_x87_tag_{depth-1-int(register[1])} = 0; ' if track_tag else ''
                changed.append(f'    {{ _x87_local_{depth-1-int(register[1])} = _x87_local_{depth-1}; {shadowcopy}{tagoccupy}lift32_clear_c1(); }}{register[2]}\n')
            else:
                changed.append(line.replace('fp_pop()', f'_x87_local_{depth - 1}'))
        elif opcode == 'fxch':
            exchange = re.fullmatch(r'\s*fp_xch\((\d+)\);(\s*/\*.*)',line.rstrip('\r\n'))
            if not exchange or int(exchange[1]) >= depth:
                raise Rejected('unsupported emitted FXCH')
            other = depth-1-int(exchange[1])
            shadowswap = f'int64_t _x87_stmp = _x87_shadow_{depth-1}; _x87_shadow_{depth-1} = _x87_shadow_{other}; _x87_shadow_{other} = _x87_stmp; ' if track_shadow else ''
            changed.append(f'    {{ double _x87_tmp = _x87_local_{depth-1}; _x87_local_{depth-1} = _x87_local_{other}; _x87_local_{other} = _x87_tmp; {shadowswap}lift32_clear_c1(); }}{exchange[2]}\n')
        elif opcode in ('fcom', 'fcomp', 'fucom', 'fucomp', 'fcompp', 'fucompp', 'ftst') or opcode in FCOMI:
            expected_cmp = '_flag_a = SSE_COMI(' if opcode in FCOMI else '_fpu_cmp = FPU_CMP('
            if expected_cmp not in line or not re.search(r'_st\[\d+\]', line):
                raise Rejected('unsupported emitted comparison')
            if any(int(i) >= depth for i in re.findall(r'_st\[(\d+)\]', line)):
                raise Rejected('comparison references dead stack slot')
            changed.append(re.sub(r'_st\[(\d+)\]', lambda m: f'_x87_local_{depth - 1 - int(m[1])}', line))
            pending_compare_pop = 2 if opcode in ('fcompp', 'fucompp') else 1 if opcode in ('fcomp', 'fucomp', 'fcompi', 'fucompi', 'fcomip', 'fucomip') else 0
        elif opcode == 'fnstsw':
            if line.count('lift32_status()') != 1:
                raise Rejected('unsupported emitted fnstsw')
            status = f'((lift32_status() & ~0x3800u) | (((lift32_top() - {depth}u) & 7u) << 11))'
            changed.append(line.replace('lift32_status()', status))
        elif opcode in POP_ARITH:
            shadow = re.search(r'g_st_i64\[(\d+)\] = 0; /\* invalidate FILD shadow \*/ ',line)
            if not shadow or int(shadow[1])<1 or int(shadow[1])>=depth or line.count('fp_pop()')!=1:
                raise Rejected('unsupported emitted pop arithmetic')
            text = line.replace(shadow[0], '', 1).replace('fp_pop()', f'_x87_local_{depth-1}')
            if any(int(i)>=depth-1 for i in re.findall(r'_st\[(\d+)\]',text)):
                raise Rejected('pop arithmetic references dead stack slot')
            changed.append(re.sub(r'_st\[(\d+)\]',lambda m:f'_x87_local_{depth-2-int(m[1])}',text))
            if track_shadow:
                changed.append(f'    _x87_shadow_{depth-1-int(shadow[1])} = 0;\n')
        else:
            shadow = re.search(r'g_st_i64\[(\d+)\] = 0; /\* invalidate FILD shadow \*/ ',line)
            if not shadow or int(shadow[1])>=depth or not re.search(r'_st\[\d+\]',line) or 'fp_pop(' in line or 'fp_push(' in line:
                raise Rejected('unsupported emitted arithmetic')
            text=line.replace(shadow[0],'',1)
            if any(int(i)>=depth for i in re.findall(r'_st\[(\d+)\]',text)):
                raise Rejected('arithmetic references dead stack slot')
            changed.append(re.sub(r'_st\[(\d+)\]',lambda m:f'_x87_local_{depth-1-int(m[1])}',text))
            if track_shadow:
                changed.append(f'    _x87_shadow_{depth-1-int(shadow[1])} = 0;\n')
    expected = {ins.address for block in function.blocks.values() for ins in block.instructions
                if ins.mnemonic.lower() in ('fld', 'fild', 'fst', 'fstp', 'fxch', 'fcom', 'fcomp', 'fucom', 'fucomp', 'fcompp', 'fucompp', 'ftst', 'fnstsw', 'fchs', 'fabs', 'fsqrt') or ins.mnemonic.lower() in CONTROL_WORD or ins.mnemonic.lower() in FIST or ins.mnemonic.lower() in FCOMI or ins.mnemonic.lower() in ARITH_MEMORY or ins.mnemonic.lower() in CONST_PUSH or ins.mnemonic.lower() in POP_ARITH}
    if pending_compare_pop:
        raise Rejected('missing emitted comparison pop')
    if seen != expected or (not seen and not any(call_effect(a, t) == 1 for a, t in calls.items())):
        raise Rejected('decoded and emitted x87 instructions disagree')
    if seen_calls != calls.keys():
        raise Rejected('decoded and emitted calls disagree')
    output = ''.join(changed)
    expected_returns = {ins.address for block in function.blocks.values() for ins in block.instructions
                        if ins.is_ret and proof.before.get(ins.address) == 1}
    if published != expected_returns:
        raise Rejected('decoded and emitted float returns disagree')
    remaining = output.replace('fp_push(_x87_local_0);', '')
    if re.search(r'\b(?:fp_push|fp_push_i64|fp_pop|fp_xch|fp_occupy)\s*\(', remaining):
        raise Rejected('unconverted stack operation')
    if '_st[' in output or 'g_st_i64[' in output:
        raise Rejected('unconverted x87 state access')
    marker = '    RECOMP_REGS_LOCALS\n'
    if output.count(marker) != 1:
        raise Rejected('register declaration marker missing')
    if seen_switches != set(switches):
        raise Rejected('decoded and emitted switch sites disagree')
    declarations = ('    unsigned _x87_jump_depth = 0;\n' if varying_switch_depths else '') + ''.join(f'    double _x87_local_{i};\n' + (f'    int64_t _x87_shadow_{i};\n' if track_shadow else '') + (f'    uint8_t _x87_tag_{i};\n' if track_tag else '') for i in range(proof.max_depth))
    return output.replace(marker, declarations + marker, 1), proof
