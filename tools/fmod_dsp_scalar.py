"""Native scalar arithmetic blocks for the five pinned FMOD hot functions.

Remove x87 stack shuffles, retaining exact operation/spill order. A whole-call
domain guard sends exceptional/unbounded inputs to a pristine lifted function.
SS_FMOD_DSP_CHECK_FINITE additionally validates every temporary in host tests.
No control flow, guest call, comparison, conversion or backedge is bypassed.
"""
import re

TARGETS = (0x10055C82, 0x100573D7, 0x1004F180, 0x1006C4AC, 0x10081C3F)
SCALAR_TARGETS = TARGETS[:4]


def check_generated(sources):
    """Reject a stale or partially applied adapter before even a cached build."""
    expected = {0x1004F180: 52, 0x10055C82: 6, 0x100573D7: 17, 0x1006C4AC: 1}
    sources = list(sources)
    if not sources:
        return
    found = {}
    for source in sources:
        for match in re.finditer(r'^void sub_([0-9A-F]{8})\(void\) \{.*?^\}', source.read_text(), re.M | re.S):
            address = int(match[1], 16)
            if address in expected:
                serials = re.findall(r'/\* SS_DSP_REGION serial=(\d+) branch=0x[0-9A-F]+ \*/', match[0])
                if address in found or serials != [str(i) for i in range(expected[address])]:
                    raise ValueError(f'FMOD {address:08X}: missing/duplicate native DSP regions; regenerate with the current scalar adapter')
                found[address] = len(serials)
    if found != expected:
        raise ValueError(f'FMOD native DSP coverage differs: {found}, expected {expected}; regenerate FMOD')


def scalar_region(lines, function, serial):
    stack = [f'_ss_s{i}' for i in range(8)]
    shadows = [f'_ss_i{i}' for i in range(8)]
    initial = [f'double {stack[i]} = _st[{i}]; int64_t {shadows[i]} = g_st_i64[{i}];' for i in range(8)]
    native, fallback = [], []
    delta, counter, operations = 0, 0, 0
    min_delta = max_delta = 0
    tag_ops = []
    before_flush = ''
    prefix = f'SS_DSP_{function:08X}_{serial}'

    def rewrite(expr):
        return re.sub(r'_st\[(\d)\]', lambda m: stack[int(m[1])], expr)

    def flush():
        # A balanced region can still empty a caller slot after a masked overflow.
        tags, corrections, depth = {}, [], 0
        for push in tag_ops:
            if push:
                depth += 1
            slot = -depth & 7
            old = tags.get(slot)
            if old is None:
                empty = f'((g_fpu_tw >> (2 * ((_ss_top + {slot}) & 7))) & 3) == 3'
                corrections.append(f'-!({empty})' if push else f'+({empty})')
            elif (push and old != 3) or (not push and old == 3):
                corrections.append('-1' if push else '+1')
            tags[slot] = 0 if push else 3
            if not push:
                depth -= 1
        mask = sum(3 << (2 * slot) for slot in tags)
        bits = sum(tag << (2 * slot) for slot, tag in tags.items())
        move = ''
        if tag_ops:
            move = ('{ unsigned _ss_top = (g_fpu_top_bias - (unsigned)_fp_top) & 7;\n'
                    'int _ss_adjust = 0' + ''.join(corrections) + ';\n'
                    f'unsigned _ss_mask = {mask}u, _ss_bits = {bits}u;\n'
                    '_ss_mask = ((_ss_mask << (2 * _ss_top)) | (_ss_mask >> (16 - 2 * _ss_top))) & 65535u;\n'
                    '_ss_bits = ((_ss_bits << (2 * _ss_top)) | (_ss_bits >> (16 - 2 * _ss_top))) & 65535u;\n'
                    'g_fpu_tw = (g_fpu_tw & ~_ss_mask) | _ss_bits;\n'
                    f'_fp_top += {delta} + _ss_adjust; g_fpu_top_bias = (g_fpu_top_bias + _ss_adjust) & 7;\n'
                    + ('lift32_clear_c1();\n' if any(tag_ops) else '') + '    }\n'
                    f'#ifdef RECOMP_X87_WINDOW\ng_fp_sp -= {delta};\n#endif\n')
        writes=[]
        for i in range(8):
            if delta or stack[i]!=f'_ss_s{i}':writes.append(f'_st[{i}] = {stack[i]};')
            if delta or shadows[i]!=f'_ss_i{i}':writes.append(f'g_st_i64[{i}] = {shadows[i]};')
        return '\n' + move + ' '.join(writes)

    def temp(expr, label, ctype='double'):
        nonlocal counter
        name = f'_ss_v{counter}'
        counter += 1
        native.append(f'{ctype} {name} = {expr};')
        native.append(f'\n#ifdef SS_FMOD_DSP_CHECK_FINITE\nif (!isfinite({name})) {{ {before_flush} if (_ss_dsp_stats) ss_fmod_dsp_note(0x{function:08X}u, 0x{label[1]:08X}u, 2, 1); goto {label[0]}; }}\n#endif\n')
        return name

    def pop():
        nonlocal stack, shadows, delta
        value = stack[0]
        stack = stack[1:] + [value]
        shadows = shadows[1:] + [shadows[0]]
        tag_ops.append(False)
        delta -= 1
        return value

    for line in lines:
        before_flush = flush()
        code = re.sub(r'/\*.*?\*/', '', line).strip()
        match = re.search(r'/\* 0x([0-9A-F]{8}):', line)
        address = int(match[1], 16) if match else function
        label = (f'{prefix}_F{len(fallback)}', address)
        # Native memory writes occur at their original instruction. A bailout
        # flushes current virtual state and continues at THIS original line.
        fallback.append(label[0] + ':;\n' + line)
        invalidation = re.fullmatch(r'\{ g_st_i64\[(\d)\] = 0;\s*(.*?)\s*\}', code)
        if invalidation:
            shadows[int(invalidation[1])] = '0'
            code = invalidation[2]
        if m := re.fullmatch(r'\{ double _v = _st\[(\d)\]; int64_t _s = g_st_i64\[\d\]; fp_push\(_v\); g_st_i64\[0\] = _s; \}', code):
            i = int(m[1])
            value, shadow = temp(stack[i], label), shadows[i]
            stack = [value] + stack[:7]
            shadows = [shadow] + shadows[:7]
            delta += 1
            tag_ops.append(True)
        elif m := re.fullmatch(r'fp_push\((.*)\);', code):
            value = temp(rewrite(m[1]), label)
            stack = [value] + stack[:7]
            shadows = ['0'] + shadows[:7]
            delta += 1
            tag_ops.append(True)
        elif m := re.fullmatch(r'fp_xch\((\d)\);', code):
            i = int(m[1]); stack[0], stack[i] = stack[i], stack[0]
            shadows[0], shadows[i] = shadows[i], shadows[0]
        elif m := re.fullmatch(r'\{ double _v = fp_pop\(\); _st\[(\d)\] ([+*\-/])= _v; \}', code):
            value = pop()
            i = int(m[1]); stack[i] = temp(f'{stack[i]} {m[2]} {value}', label)
            # Checked builds use the snapshot from BEFORE this pop on bailout.
        elif function==0x1006C4AC and (m := re.fullmatch(r'\{ double _v = fp_pop\(\); _st\[(\d)\] = _v ([+*\-/]) _st\[\d\]; \}', code)):
            value = pop()
            i = int(m[1]); stack[i] = temp(f'{value} {m[2]} {stack[i]}', label)
        elif m := re.fullmatch(r'_st\[(\d)\] ([+*\-/])= (.*);', code):
            i = int(m[1]); stack[i] = temp(f'{stack[i]} {m[2]} ({rewrite(m[3])})', label)
        elif m := re.fullmatch(r'_st\[(\d)\] = -_st\[\d\];', code):
            i = int(m[1]); stack[i] = temp(f'-{stack[i]}', label)
        elif m := re.fullmatch(r'\{ lift32_shadow_sign\(&g_st_i64\[(\d)\], 0\); _st\[\d\] = -_st\[\d\]; \}', code):
            i = int(m[1])
            value = temp(f'-{stack[i]}', label)
            shadow = f'_ss_shadow{counter}'
            counter += 1
            native.append(f'int64_t {shadow} = {shadows[i]}; lift32_shadow_sign(&{shadow}, 0);')
            stack[i], shadows[i] = value, shadow
        elif m := re.fullmatch(r'\{ (float|double) _v = (\(float\))?(fp_pop\(\)|_st\[0\]); (\*\((?:float|double)\*\)ADDR\(.*\)) = _v; \}', code):
            value = stack[0]
            result = temp(f'({m[1]})({value})', label, m[1])
            native.append(f'{m[4]} = {result};')
            if m[3] == 'fp_pop()': pop()
        elif code == 'fp_pop();':
            pop()
        elif any(t in code for t in ('fp_', '_st[', 'g_st_i64', 'goto ', 'return;', 'RECOMP_CALL', 'RECOMP_BACKEDGE')):
            return None
        else:
            native.append(line)
        if any(t in code for t in ('fp_', '_st[')):
            operations += 1
        min_delta = min(min_delta, delta)
        max_delta = max(max_delta, delta)
    if operations < 2:
        return None
    guard = f'\n#ifdef RECOMP_X87_WINDOW\n && g_fp_sp > {8+max_delta} && g_fp_sp < {247+min_delta}\n#endif\n'
    return initial, native, fallback, flush(), operations, prefix, guard


def adapt_function(body, address):
    """Specialize supported straight-line regions, leaving boundaries intact."""
    # Split at labels and at unsupported FP operations/control boundaries.
    # Mono custom kernels remain unchanged (their whole block is excluded).
    parts = re.split(r'(?=^L_[0-9A-F]{8}:)', body, flags=re.M)
    if address==0x1006C4AC:
        separated=[]
        for part in parts:
            pending=[]
            for line in part.splitlines(keepends=True):
                if 'FPU_CMP(' in line or 'fp_pop(); fp_pop();' in line:
                    separated.extend((''.join(pending),line));pending=[]
                else:pending.append(line)
            separated.append(''.join(pending))
        parts=separated
    serial = 0
    for pi, part in enumerate(parts):
        if '    if (_ss_native_dsp)' in part:
            continue
        lines = part.splitlines(keepends=True)
        indices = [i for i,l in enumerate(lines) if 'fp_to_int' not in l and any(x in l for x in ('fp_push(', 'fp_xch(', '_st[', 'fp_pop()'))]
        if not indices:
            continue
        # Long native blocks are intentional: aliasing guest writes are retained
        # in sequence, while x87 values become independent scalar temporaries.
        lo, hi = indices[0], indices[-1] + 1
        region = lines[lo:hi]
        result = scalar_region(region, address, serial)
        if result is None:
            continue
        initial, native, fallback, flush, operations, prefix, guard = result
        branch=re.search(r'^L_([0-9A-F]{8}):',part)
        branch=branch[1] if branch else f'{address:08X}'
        wrapped = f'\n    /* SS_DSP_REGION serial={serial} branch=0x{branch} */\n    /* SS_DSP_SCALAR_BEGIN */\n    if (_ss_native_dsp' + guard + ') {\n' + '\n'.join('        '+l for l in initial+native)
        wrapped += '\n        ' + flush + f'\n        if (_ss_dsp_stats) ss_fmod_dsp_note(0x{address:08X}u, {serial}u, 3, 1);\n        goto {prefix}_END;\n    }}\n'
        wrapped += f'    if (_ss_dsp_stats) ss_fmod_dsp_note(0x{address:08X}u, {serial}u, 4, 1);\n'
        wrapped += '    /* SS_DSP_ORIGINAL_BEGIN */\n' + ''.join(fallback) + '    /* SS_DSP_ORIGINAL_END */\n' + f'\n{prefix}_END:;\n    /* SS_DSP_SCALAR_END */\n'
        parts[pi] = ''.join(lines[:lo]) + wrapped + ''.join(lines[hi:])
        serial += 1
    return ''.join(parts), serial


def adapt(text):
    for address in TARGETS:
        pattern = rf'(^void sub_{address:08X}\(void\) \{{.*?)(?=^void sub_|\Z)'
        def replace(m):
            body = m[0]
            marker = f'    RECOMP_ENTER(0x{address:08X}u);'
            if 'const int _ss_native_dsp' not in body:
                body = body.replace(marker, marker + f'\n    extern int ss_fmod_native_dsp_enabled(uint32_t);\n    const int _ss_native_dsp = ss_fmod_native_dsp_enabled(0x{address:08X}u);')
            body = body.replace(marker, marker + '\n    extern int ss_fmod_dsp_stats_enabled(void);\n    extern void ss_fmod_dsp_note(uint32_t, uint32_t, unsigned, uint32_t);\n    const int _ss_dsp_stats = ss_fmod_dsp_stats_enabled();')
            if address in SCALAR_TARGETS and address != 0x1006C4AC:
                body, count = adapt_function(body, address)
            samples = 'MEM32(esp + 12)' if address in (0x10055C82,0x100573D7) else 'MEM32(esp + 20)' if address==0x1004F180 else 'MEM32(esp + 16)' if address==0x1006C4AC else '32u'
            channels = 'MEM32(esp + 16)' if address in (0x10055C82,0x100573D7) else 'MEM32(esp + 12)'
            marker_stats = '    const int _ss_dsp_stats = ss_fmod_dsp_stats_enabled();'
            body = body.replace(marker_stats,marker_stats+f'\n    if (_ss_dsp_stats) ss_fmod_dsp_note(0x{address:08X}u, 0x80000000u | ({channels}), 0, {samples});')
            if address not in SCALAR_TARGETS and address != 0x10081C3F:
                body = body.replace(marker_stats,marker_stats+f'\n    if (_ss_dsp_stats) ss_fmod_dsp_note(0x{address:08X}u, 0xFFFFFFFFu, 4, {samples});')
            return body
        text = re.sub(pattern, replace, text, flags=re.S | re.M)
    return text
