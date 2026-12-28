"""Literal lifted double Reverb transcription, up to 1024 frames.

Arithmetic stays in double, with exactly the lifted float stores.
FMOD allocations must be valid. Constructor-owned embedded banks and exactly
in-place input/output are allowed; all other accessed ranges remain disjoint.
"""
import re


promote_helper = r'''
/* A double register barrier retains the lifted float->double conversion even
 * for a subsequent float store. Empty assembly emits no extra instruction;
 * it stops clang folding float->double->float into a bit copy under DAZ/FZ. */
static inline double ss_fmod_reverb_promote(float value) {
    double extended=(double)value;
#if defined(__aarch64__)
    __asm__("" : "+w"(extended));
#elif defined(__x86_64__) || defined(_M_X64)
    __asm__("" : "+x"(extended));
#else
    volatile double rounded=extended;
    extended=rounded;
#endif
    return extended;
}
'''


strict_fp_helper = r'''
static inline int ss_fmod_reverb_strict_fp(void) {
#if defined(__aarch64__)
    unsigned long long control;
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(control));
    return control!=0;
#elif defined(__x86_64__) || defined(_M_X64)
    unsigned control;
    __asm__ __volatile__("stmxcsr %0" : "=m"(control));
    return (control&0xE040u)!=0; /* FTZ, DAZ or non-nearest rounding */
#else
    return 1;
#endif
}
'''


def preserve_float_loads(text):
    """Keep every lifted promotion, including load/store-only round trips."""
    pattern = re.compile(r'\*\((?:volatile )?float\*\)&MEM32\(|\(double\)\*\((?:volatile )?float\*\)ADDR\(')
    result, start = [], 0
    for m in pattern.finditer(text):
        if m.start() < start:
            continue
        end, balance = m.end(), 1
        while balance:
            balance += (text[end] == '(') - (text[end] == ')')
            end += 1
        result.append(text[start:m.start()])
        result.append('ss_fmod_reverb_promote(*(float*)ADDR('+text[m.end():end-1]+'))')
        start = end
    return ''.join(result)+text[start:]


def local_stack(body, strict=True):
    """Pinned whole-function stack allocation, with a checked C-line CFG.

    Every join must have one relative x87 depth. Each physical stack slot gets
    a double local and an integer-shadow local; arithmetic and all guest stores
    stay in their original order. Publish/reload the complete visible stack at
    calls and actual scheduler handovers. Window-edge entries stay lifted.
    """
    lines = body.splitlines(keepends=True)
    code = [re.sub(r'/\*.*?\*/', '', line).strip() for line in lines]
    labels = {m[1]: i for i, line in enumerate(code)
              if (m := re.match(r'(L_[0-9A-F]{8}):', line))}
    depth, pending = {0: 0}, [0]
    while pending:
        i = pending.pop()
        after = depth[i] + code[i].count('fp_push(') - code[i].count('fp_pop()')
        if not 0 <= after <= 8:
            raise ValueError(f'Reverb x87 depth outside 0..8 at line {i}: {after}')
        jump = re.search(r'goto (L_[0-9A-F]{8});', code[i])
        successors = []
        if jump:
            successors.append(labels[jump[1]])
        if 'return;' not in code[i] and not code[i].startswith('goto ') and i+1 < len(lines):
            successors.append(i+1)
        for j in successors:
            if j in depth:
                if depth[j] != after:
                    raise ValueError(f'Reverb inconsistent x87 depth at line {j}: {depth[j]} vs {after}')
            else:
                depth[j] = after
                pending.append(j)
    maximum = max(depth.values())
    def value(slot):
        return f'_ss_rf{slot+8}'
    def shadow(slot):
        return f'_ss_ri{slot+8}'
    registers=('eax','ebx','ecx','edx','esp','ebp','esi','edi')
    register_pattern=re.compile(r'\b('+ '|'.join(registers) +r')\b')
    def publish_gp():
        return '\n'.join(f'    {r}=_ss_r_{r};' for r in registers)+'\n'
    def reload_gp():
        return '\n'.join(f'    _ss_r_{r}={r};' for r in registers)+'\n'
    def publish(d):
        return (f'\n#ifdef RECOMP_X87_WINDOW\n    g_fp_sp=_ss_rsp-{d};\n#endif\n'
                f'    _fp_top=_ss_rtop+{d}; g_fpu_tw=_ss_rtags & ~({tag_mask(d)});\n' +
                '\n'.join(f'    _st[{i}]={value(d-1-i)}; g_st_i64[{i}]={shadow(d-1-i)};' for i in range(8))+'\n')
    def tag_mask(d):
        return ' | '.join(f'(3u << (2*((g_fpu_top_bias-(unsigned)(_ss_rtop+{j}))&7)))' for j in range(1,d+1)) or '0u'
    def reload(d):
        return ('\n#ifdef RECOMP_X87_WINDOW\n    _ss_rsp=g_fp_sp+'+str(d)+';\n#endif\n'
                f'    _ss_rtop=_fp_top-{d}; _ss_rtags=g_fpu_tw | ({tag_mask(d)});\n' +
                '\n'.join(f'    {value(d-1-i)}=_st[{i}]; {shadow(d-1-i)}=g_st_i64[{i}];' for i in range(8))+'\n')
    declarations = ('\n    /* SS_DSP_REGION serial=0 branch=0x1006C4AC */\n'
                    '    /* SS_DSP_SCALAR_BEGIN */ /* whole-function x87 locals */\n'
                    '    int _ss_rtop=_fp_top; uint16_t _ss_rtags=g_fpu_tw;\n#ifdef RECOMP_X87_WINDOW\n    int _ss_rsp=g_fp_sp;\n#endif\n')
    for slot in range(-8, maximum):
        init = f'_st[{-1-slot}]' if slot < 0 else '0.0'
        ish = f'g_st_i64[{-1-slot}]' if slot < 0 else '0'
        declarations += f'    double {value(slot)}={init}; int64_t {shadow(slot)}={ish};\n'
    declarations+=''.join(f'    uint32_t _ss_r_{r}={r};\n' for r in registers)
    token = re.compile(r'fp_pop\(\)|_st\[(\d+)\]|g_st_i64\[(\d+)\]')
    result = []
    for i, line in enumerate(lines):
        if i not in depth:
            result.append(line)
            continue
        d = depth[i]
        current = d
        def rewrite(m):
            nonlocal current
            if m[0] == 'fp_pop()':
                current -= 1
                # Pop rotates the stale payload into the visible bottom slot.
                return f'({value(current-8)}={value(current)}, {shadow(current-8)}={shadow(current)}, {value(current)})'
            return (value if m[1] is not None else shadow)(current-1-int(m[1] or m[2]))
        plain = re.sub(r'/\*.*?\*/', '', line)
        comment = re.search(r'/\* 0x[0-9A-F]{8}:.*?\*/', line)
        for occupy in re.finditer(r'fp_occupy\((\d+)\);', plain):
            if int(occupy[1]) >= d:
                raise ValueError('Reverb FST touches an unoccupied local slot')
        plain = re.sub(r'fp_occupy\(\d+\);', '', plain)
        parity='RECOMP_PF((_flag_a & _flag_b), 24)'
        if parity in plain:
            prior=next((j for j in range(i-1,max(-1,i-7),-1) if '_flag_a =' in code[j]),None)
            if prior is None or 'HI8(eax)' not in code[prior] or '(0x44u)' not in code[prior] or any('_fpu_cmp =' in c for c in code[prior+1:i]):
                raise ValueError('Reverb FPU parity idiom changed')
            # fnstsw/test ah,44 has odd parity only for equality. Keep all
            # status/GP/flag writes, but expose the equivalent branch directly.
            plain=plain.replace('!'+parity,'(_fpu_cmp == 0)').replace(parity,'(_fpu_cmp != 0)')
        # Retain promotion even when clang forwards a float memory round trip:
        # float->double->float is not an identity in a DAZ/FZ environment.
        if strict:
            plain = preserve_float_loads(plain)
        # FNSTSW observes the local depth even before a scheduler handover.
        plain = plain.replace('lift32_status()', f'((lift32_status() & ~0x3800u) | (((g_fpu_top_bias-(unsigned)(_ss_rtop+{d}))&7u)<<11))')
        if m := re.fullmatch(r'\s*\{ double _v = _st\[(\d+)\]; int64_t _s = g_st_i64\[\d+\]; fp_push\(_v\); g_st_i64\[0\] = _s; \}\s*', plain):
            slot=d-1-int(m[1])
            replacement=f'    {value(d)}={value(slot)}; {shadow(d)}={shadow(slot)}; lift32_clear_c1();'
        elif m := re.fullmatch(r'\s*fp_push\((.*)\);\s*', plain):
            expr = token.sub(rewrite, m[1])
            assert current == d
            replacement = f'    {value(d)}=(double)({expr}); {shadow(d)}=0; lift32_clear_c1();'
        elif m := re.fullmatch(r'\s*fp_xch\((\d+)\);\s*', plain):
            a, b = d-1, d-1-int(m[1])
            replacement = (f'    {{ double t={value(a)}; {value(a)}={value(b)}; {value(b)}=t; '
                           f'int64_t ti={shadow(a)}; {shadow(a)}={shadow(b)}; {shadow(b)}=ti; }}')
        else:
            replacement = token.sub(rewrite, plain).rstrip('\n')
        if any(t in replacement for t in ('fp_push(', 'fp_pop()', 'fp_xch(', '_st[', 'g_st_i64[')):
            raise ValueError(f'Unsupported Reverb FP form: {line}')
        replacement=register_pattern.sub(lambda m:'_ss_r_'+m[0],replacement)
        if 'RECOMP_CALL(' in plain:
            if d != 0:
                raise ValueError('Reverb downmix call unexpectedly carries x87 values')
            replacement = publish(d) + publish_gp() + replacement + '\n' + reload_gp() + reload(d)
        elif 'RECOMP_BACKEDGE();' in plain:
            replacement = '''
#if defined(SS_FMOD_DSP_TEST) && !defined(SS_DSP_TEST_YIELD)
    RECOMP_BACKEDGE();
#else
    if (__builtin_expect(
#ifdef RECOMP_YIELD_ON_WAITERS
        g_mach_waiters != 0 &&
#endif
        ++RECOMP_BACKEDGE_COUNTER>=RECOMP_YIELD_EVERY && recomp_yield_hook,0)) {
        RECOMP_BACKEDGE_COUNTER=0;
''' + publish(d) + publish_gp() + '    RECOMP_REGS_OUT(); recomp_yield_hook(); RECOMP_REGS_IN();\n' + reload_gp() + reload(d) + '''
    }
#endif
'''
        elif 'return;' in plain:
            if d != 0:
                raise ValueError('Reverb return unexpectedly changes x87 depth')
            replacement = publish(d) + replacement.replace('RECOMP_REGS_OUT();',publish_gp()+'    RECOMP_REGS_OUT();')
        if comment:
            replacement += ' ' + comment[0]
        result.append(replacement+'\n')
    transformed = ''.join(result)
    marker = '    RECOMP_ENTER(0x1006C4ACu);'
    if transformed.count(marker) != 1:
        raise ValueError('Reverb entry marker changed')
    return transformed.replace(marker, marker+declarations), 1


entry_guard = r'''
    extern int ss_fmod_reverb_buffer(const void *,size_t,float);
    extern int ss_fmod_reverb_parameters(const void *,uint32_t);
    uint32_t _ss_frames=MEM32(esp+16),_ss_channels=MEM32(esp+12);
    int _ss_ok=_ss_native_dsp && ecx && MEM32(esp+4) && MEM32(esp+8) &&
        _ss_frames>0 && _ss_frames<=1024 && (_ss_channels==1 || _ss_channels==2 || _ss_channels==6);
    /* The local body needs seven empty slots above the caller's ST(0). */
    _ss_ok=_ss_ok && (g_fpu_tw | (3u << (2*((g_fpu_top_bias-(unsigned)_fp_top)&7))))==65535u;
#ifdef RECOMP_X87_WINDOW
    /* No recenter can occur in the local body or its one-level downmix helper. */
    _ss_ok=_ss_ok && g_fp_sp>16 && g_fp_sp<240;
#endif
    if(_ss_ok) {
        double _ss_bias=*(double*)ADDR(0x100CEC18);
        uint64_t _ss_bias_bits;memcpy(&_ss_bias_bits,(void*)ADDR(0x100CEC18),8);
        uint64_t _ss_bias_abs=_ss_bias_bits&UINT64_C(0x7FFFFFFFFFFFFFFF);
        _ss_ok=isfinite(_ss_bias) &&
            (!_ss_bias_abs || _ss_bias_abs>=UINT64_C(0x0010000000000000)) &&
            /* 1006496F passes the sample rate as float(int32), not a gain.
             * BF70 retains this argument/spill although it does not use it. */
            ss_fmod_reverb_buffer((void*)ADDR(esp+20),1,0x1.fffffep127f) &&
            ss_fmod_reverb_buffer((void*)ADDR(esp+24),1,0x1.fffffep127f) && MEM32(ecx+0x2D0)<=8;
    }
    /* object, guest scratch, input, output, downmix, two channel-state banks,
     * eight per-path rings, shared early ring, late predelay and two allpasses. */
    uintptr_t _ss_ptr[27]; size_t _ss_len[27]; unsigned _ss_nr=0;
    if(_ss_ok) {
        _ss_ptr[0]=(uintptr_t)ADDR(ecx);_ss_len[0]=0x5AC;
        _ss_ptr[1]=(uintptr_t)ADDR(esp-0x100);_ss_len[1]=0x140;
        _ss_ptr[2]=(uintptr_t)ADDR(MEM32(esp+4));_ss_len[2]=4*_ss_frames*_ss_channels;
        _ss_ptr[3]=(uintptr_t)ADDR(MEM32(esp+8));_ss_len[3]=_ss_len[2];
        _ss_ptr[4]=(uintptr_t)ADDR(MEM32(ecx+4));_ss_len[4]=4*_ss_frames;
        /* 1006BF3D/1006BF4D clear 0x20/0x60 bytes: eight damping states,
         * twenty-four butterfly scratch states. Do not scan past either. */
        _ss_ptr[5]=(uintptr_t)ADDR(MEM32(ecx+0x1F4));_ss_len[5]=8*4;
        _ss_ptr[6]=(uintptr_t)ADDR(MEM32(ecx+0x1F8));_ss_len[6]=24*4;
        _ss_nr=7;
        for(unsigned _ss_j=0;_ss_ok && _ss_j<12;++_ss_j) {
            uint32_t _ss_mask=MEM32(ecx+(_ss_j<8?0x39C+4*_ss_j:_ss_j==8?0x4C0:_ss_j==9?0x550:0x594+4*(_ss_j-10)));
            if(_ss_mask>65535 || (_ss_mask&(_ss_mask+1))) {_ss_ok=0;break;}
            /* 0x2F4..0x313 stores float delay parameters, NOT ring pointers.
             * 1006C2C9 allocates the eight rings at 0x2D4..0x2F3. */
            unsigned _ss_paths=1;
            for(unsigned _ss_k=0;_ss_k<_ss_paths;++_ss_k) {
                uint32_t _ss_p=MEM32(ecx+(_ss_j<8?0x2D4+4*_ss_j+32*_ss_k:_ss_j==8?0x43C:_ss_j==9?0x510:0x574+4*(_ss_j-10)));
                if(!_ss_p){_ss_ok=0;break;}
                _ss_ptr[_ss_nr]=(uintptr_t)ADDR(_ss_p);_ss_len[_ss_nr++]=4*(_ss_mask+1);
            }
        }
        for(unsigned _ss_i=0;_ss_ok && _ss_i<_ss_nr;++_ss_i)
            for(unsigned _ss_j=0;_ss_j<_ss_i;++_ss_j)
                if(_ss_ptr[_ss_i]<_ss_ptr[_ss_j]+_ss_len[_ss_j] &&
                   _ss_ptr[_ss_j]<_ss_ptr[_ss_i]+_ss_len[_ss_i]) {
                    /* 1006D312/1006D321 put the two aligned state banks
                     * INSIDE the object's reserved 0xF4..0x1F3 storage.
                     * They must remain disjoint from each other and parameters. */
                    int _ss_inplace=_ss_i==3 && _ss_j==2 && _ss_ptr[3]==_ss_ptr[2];
                    if(!(_ss_inplace || (_ss_j==0 && (_ss_i==5 || _ss_i==6) &&
                         _ss_ptr[_ss_i]>=_ss_ptr[0]+0xF4 &&
                         _ss_ptr[_ss_i]+_ss_len[_ss_i]<=_ss_ptr[0]+0x1F4)))_ss_ok=0;
                }
        for(unsigned _ss_i=2;_ss_ok && _ss_i<_ss_nr;++_ss_i)
            _ss_ok=ss_fmod_reverb_buffer((void*)_ss_ptr[_ss_i],_ss_len[_ss_i]/4,0x1.fffffep127f);
        if(_ss_ok)_ss_ok=ss_fmod_reverb_parameters((void*)ADDR(ecx),_ss_frames);
    }
    if(!_ss_ok) {
        if(_ss_dsp_stats)ss_fmod_dsp_note(0x1006C4ACu,0xFFFFFFFFu,4,_ss_frames);
        RECOMP_REGS_OUT();ss_fmod_lifted_1006C4AC();return;
    }
#ifdef __ANDROID__
    extern void ss_fmod_reverb_capture(const void *,uint32_t,uint32_t);
    ss_fmod_reverb_capture((void*)ADDR(0),ecx,esp);
#endif
'''
