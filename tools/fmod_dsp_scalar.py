"""Native scalar arithmetic blocks for the five pinned FMOD hot functions.

Remove x87 stack shuffles, retaining exact operation/spill order. A whole-call
domain guard sends exceptional/unbounded inputs to a pristine lifted function.
SS_FMOD_DSP_CHECK_FINITE additionally validates every temporary in host tests.
No control flow, guest call, comparison, conversion or backedge is bypassed.
"""
import re

TARGETS = (0x10055C82, 0x100573D7, 0x1004F180, 0x1006C4AC, 0x10081C3F)
SCALAR_TARGETS = TARGETS[:4]


def scalar_region(lines, function, serial):
    stack = [f'_ss_s{i}' for i in range(8)]
    shadows = [f'_ss_i{i}' for i in range(8)]
    initial = [f'double {stack[i]} = _st[{i}]; int64_t {shadows[i]} = g_st_i64[{i}];' for i in range(8)]
    native, fallback = [], []
    delta, counter, operations = 0, 0, 0
    min_delta = max_delta = 0
    before_flush = ''
    prefix = f'SS_DSP_{function:08X}_{serial}'

    def rewrite(expr):
        return re.sub(r'_st\[(\d)\]', lambda m: stack[int(m[1])], expr)

    def flush():
        move = ('fp_push(0.0); ' * delta) if delta >= 0 else ('fp_pop(); ' * -delta)
        writes=[]
        for i in range(8):
            if delta or stack[i]!=f'_ss_s{i}':writes.append(f'_st[{i}] = {stack[i]};')
            if delta or shadows[i]!=f'_ss_i{i}':writes.append(f'g_st_i64[{i}] = {shadows[i]};')
        return f'\n#ifdef RECOMP_X87_WINDOW\n{move}\n#else\n_fp_top += {delta};\n#endif\n' + ' '.join(writes)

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
        stack = stack[1:] + ['0.0']
        shadows = shadows[1:] + ['0']
        delta -= 1
        return value

    for line in lines:
        before_flush = flush()
        code = line.split(' /*')[0].strip()
        match = re.search(r'/\* 0x([0-9A-F]{8}):', line)
        address = int(match[1], 16) if match else function
        label = (f'{prefix}_F{len(fallback)}', address)
        # Native memory writes occur at their original instruction. A bailout
        # flushes current virtual state and continues at THIS original line.
        fallback.append(label[0] + ':;\n' + line)
        if m := re.fullmatch(r'fp_push\((.*)\);', code):
            value = temp(rewrite(m[1]), label)
            stack = [value] + stack[:7]
            shadows = ['0'] + shadows[:7]
            delta += 1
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
