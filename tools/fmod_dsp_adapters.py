# Pinned FMOD native adapters, called only by apply_host_adapter.
from fmod_dsp_scalar import adapt as adapt_fmod_scalar, adapt_function


def adapt(text):
    if text:
        import re
        pristine = {}
        for va in (0x10055C82, 0x100573D7, 0x1004F180, 0x1006C4AC, 0x10081C3F):
            match = re.search(rf'^void sub_{va:08X}\(void\) \{{.*?(?=^void sub_|\Z)', text, re.S | re.M)
            if match:
                pristine[va] = match[0].replace(f'void sub_{va:08X}(void)', f'static __attribute__((noinline)) void ss_fmod_lifted_{va:08X}(void)', 1)
        if '    RECOMP_ENTER(0x100573D7u);' in text:
            marker = '    RECOMP_ENTER(0x100573D7u);'
            text = text.replace(marker, marker + '''
    extern int ss_fmod_native_dsp_enabled(uint32_t);
    extern int ss_fmod_recursive_mono_finite(const void *, double);
    extern void ss_fmod_recursive_mono_sample(void *, double, float, void *, void *, void *, void *, void *);
    const int _ss_native_dsp = ss_fmod_native_dsp_enabled(0x100573D7u);''')
            start = text.rfind('\n', 0, text.index('/* 0x1005741F:')) + 1
            end = text.index('    RECOMP_BACKEDGE();', text.index('/* 0x100574D8:', start))
            original = text[start:end]
            text = text[:start] + '''    if (_ss_native_dsp) {
        double input = _st[2];
        float bias = (float)_st[0];
        fp_pop(); fp_pop(); fp_pop();
        ss_fmod_recursive_mono_sample((void*)ADDR(eax), input, bias, (void*)ADDR(ecx),
            (void*)ADDR(ebp + 0xC), (void*)ADDR(ebp + 0x8), (void*)ADDR(ebp + 0x14), (void*)ADDR(0x100EEEB4));
        if(_ss_dsp_stats)ss_fmod_dsp_note(0x100573D7u,0x10057408u,3,1);
    } else {
''' + original + '    }\n' + text[end:]
        if '    RECOMP_ENTER(0x10055C82u);' in text:
            marker = '    RECOMP_ENTER(0x10055C82u);'
            text = text.replace(marker, marker + '''
    extern int ss_fmod_native_dsp_enabled(uint32_t);
    extern void ss_fmod_biquad_mono_sample(void *, const void *, void *, float, void *, void *);
    extern int ss_fmod_biquad_mono_finite(const void *, const void *, float);
    const int _ss_native_dsp = ss_fmod_native_dsp_enabled(0x10055C82u);''')
            start = text.index('    fp_push(', text.index('L_10055CB5:'))
            end = text.index('    _flag_a =', text.index('/* 0x10055D3E:', start))
            original = text[start:end]
            text = text[:start] + '''    if (_ss_native_dsp) {
        float bias = *(float*)ADDR(0x100EEC18);
        ss_fmod_biquad_mono_sample((void*)ADDR(eax), (void*)ADDR(edx + ecx), (void*)ADDR(ecx),
                                  bias, (void*)ADDR(ebp + 0x10), (void*)ADDR(ebp + 0x14));
        fp_push(bias);
        _st[6]=0.0;_st[7]=0.0;g_st_i64[6]=0;g_st_i64[7]=0;
        if(_ss_dsp_stats)ss_fmod_dsp_note(0x10055C82u,0x10055CB5u,3,1);
    } else {
''' + original + '    }\n' + text[end:]
        if '    RECOMP_ENTER(0x10081C3Fu);' in text:
            for label, conversion, scratch, mode in (('10081C73','10081D5B','0x14',0),('10081D92','10081E08','0x10',1),('10081E3B','10081F25','0x10',2)):
                start=text.index('    fp_push(',text.index(f'L_{label}:'))
                end=text.rfind('\n',start,text.index(f'/* 0x{conversion}:',start))+1
                original=text[start:end]
                replacement=f'''    if (_ss_native_dsp) {{
        float result=_ss_mpeg_scaled[_ss_mpeg_index];
        *(float*)ADDR(ebp+{scratch})=_ss_mpeg_sum[_ss_mpeg_index++];
        *(float*)ADDR(ebp+{"0x14" if mode==1 else scratch})=result;
        fp_push(0.0);fp_push(0.0);fp_pop();fp_pop();fp_push(result);
        if(_ss_dsp_stats)ss_fmod_dsp_note(0x10081C3Fu,0x{label}u,3,1);
    }} else {{
{original}    }}
'''
                text=text[:start]+replacement+text[end:]
        text = adapt_fmod_scalar(text)
        if 0x1004F180 in pristine:
            ramp=re.search(r'^void sub_1004E503\(void\) \{.*?(?=^void sub_|\Z)',text,re.S|re.M)
            if not ramp:
                raise ValueError('FMOD matrix TU lacks its pinned ramp helper')
            ramp=ramp[0].replace('void sub_1004E503(void)','static __attribute__((noinline)) void ss_fmod_ramp_1004E503(void)',1)
            marker='    RECOMP_ENTER(0x1004E503u);'
            ramp=ramp.replace(marker,marker+'''
    extern int ss_fmod_dsp_stats_enabled(void);
    extern void ss_fmod_dsp_note(uint32_t,uint32_t,unsigned,uint32_t);
    const int _ss_native_dsp=1;
    const int _ss_dsp_stats=ss_fmod_dsp_stats_enabled();
    if(_ss_dsp_stats) {
        ss_fmod_dsp_note(0x1004E503u,0x80000000u|MEM32(esp+12),0,MEM32(esp+20));
        ss_fmod_dsp_note(0x1004E503u,0x80000000u|MEM32(esp+12),1,MEM32(esp+20));
    }
''')
            ramp,_=adapt_function(ramp,0x1004E503)
            def use_native_ramp(m):
                return m[0].replace('RECOMP_CALL(sub_1004E503)','RECOMP_CALL(ss_fmod_ramp_1004E503)')
            text=re.sub(r'^void sub_1004F180\(void\) \{.*?(?=^void sub_|\Z)',use_native_ramp,text,flags=re.S|re.M)
            text='static void ss_fmod_ramp_1004E503(void);\n'+text+'\n'+ramp
        if 0x1006C4AC in pristine:
            from fmod_reverb import preserve_float_loads, promote_helper
            downmix = re.search(r'^void sub_1006BF70\(void\) \{.*?(?=^void sub_|\Z)', text, re.S | re.M)
            if not downmix:
                raise ValueError('FMOD Reverb TU lacks its downmix helper')
            downmix = downmix[0].replace('void sub_1006BF70(void)', 'static __attribute__((noinline)) void ss_fmod_downmix_1006BF70(void)', 1)
            downmix_strict = preserve_float_loads(downmix).replace('ss_fmod_downmix_1006BF70','ss_fmod_downmix_strict_1006BF70')
            marker_downmix = '    RECOMP_ENTER(0x1006BF70u);'
            downmix = downmix.replace(marker_downmix, marker_downmix + '''
    extern void ss_fmod_dsp_note(uint32_t,uint32_t,unsigned,uint32_t);
    const int _ss_native_dsp=1;
    const int _ss_dsp_stats=0;
''')
            downmix, _ = adapt_function(downmix, 0x1006BF70)
            downmix_strict = downmix_strict.replace(marker_downmix, marker_downmix + '''
    extern void ss_fmod_dsp_note(uint32_t,uint32_t,unsigned,uint32_t);
    const int _ss_native_dsp=1;
    const int _ss_dsp_stats=0;
''')
            downmix_strict, _ = adapt_function(downmix_strict, 0x1006BF70)
            text = re.sub(r'^void sub_1006C4AC\(void\) \{.*?(?=^void sub_|\Z)',
                          lambda m: m[0].replace('RECOMP_CALL(sub_1006BF70)', 'RECOMP_CALL(ss_fmod_downmix_1006BF70)'),
                          text, flags=re.S | re.M)
            text = 'static void ss_fmod_downmix_1006BF70(void);\nstatic void ss_fmod_downmix_strict_1006BF70(void);\n' + promote_helper + text + '\n' + downmix + '\n' + downmix_strict
        for va, original in pristine.items():
            marker = f'    const int _ss_native_dsp = ss_fmod_native_dsp_enabled(0x{va:08X}u);'
            if va == 0x10081C3F:
                guard = '''
    extern int ss_fmod_mpeg_domain(const void *, const void *, const void *, const void *, uint32_t, uint32_t, double, const void *);
    extern void ss_fmod_mpeg_batch(const void *, const void *, uint32_t, double, float *, float *);
    float _ss_mpeg_sum[32],_ss_mpeg_scaled[32];
    unsigned _ss_mpeg_index=0;
    if(!_ss_native_dsp || !ss_fmod_mpeg_domain((void*)ADDR(MEM32(0x101C00F8)), (void*)ADDR(MEM32(esp+4)),
          (void*)ADDR(MEM32(esp+16)), (void*)ADDR(esp-0x30), MEM32(esp+8), MEM32(esp+12), *(double*)ADDR(0x100CD0B0),(void*)ADDR(0x100CD0B0))) {
        if(_ss_dsp_stats)ss_fmod_dsp_note(0x10081C3Fu,0xFFFFFFFFu,4,32);
        RECOMP_REGS_OUT();ss_fmod_lifted_10081C3F();return;
    }
    ss_fmod_mpeg_batch((void*)ADDR(MEM32(0x101C00F8)),(void*)ADDR(MEM32(esp+4)),
        MEM32(esp+8),*(double*)ADDR(0x100CD0B0),_ss_mpeg_sum,_ss_mpeg_scaled);
'''
            elif va == 0x1006C4AC:
                from fmod_reverb import entry_guard
                guard = entry_guard
            elif va == 0x1004F180:
                guard = '''
    extern int ss_fmod_finite_buffer(const void *, size_t, float);
    uint32_t _ss_ni=MEM32(esp+12), _ss_no=MEM32(esp+16), _ss_n=MEM32(esp+20);
    int _ss_domain=_ss_native_dsp && _ss_ni>0 && _ss_ni<=16 && _ss_no>0 && _ss_no<=16 && _ss_n<=16384;
    uint32_t _ss_src=MEM32(esp+8),_ss_dst=MEM32(esp+4);
    if(!_ss_native_dsp || !_ss_src || !_ss_dst || !ecx) {
        if(_ss_dsp_stats)ss_fmod_dsp_note(0x1004F180u,0xFFFFFFFFu,4,_ss_n);
        RECOMP_REGS_OUT();ss_fmod_lifted_1004F180();return;
    }
    uint64_t _ss_isz=(uint64_t)_ss_n*_ss_no*4,_ss_osz=(uint64_t)_ss_n*_ss_ni*4;
    if((uint64_t)_ss_dst<(uint64_t)_ss_src+_ss_isz && (uint64_t)_ss_src<(uint64_t)_ss_dst+_ss_osz &&
       (_ss_src!=_ss_dst || _ss_ni!=_ss_no || MEM16(ecx+0xF0)))_ss_domain=0;
    if(_ss_domain) _ss_domain=ss_fmod_finite_buffer((void*)ADDR(_ss_src),_ss_isz/4,1e10f) &&
        ss_fmod_finite_buffer((void*)ADDR(_ss_dst),_ss_osz/4,1e10f) && ss_fmod_finite_buffer((void*)ADDR(ecx+0xF4),1,8.0f);
    uint32_t _ss_rows=MEM16(ecx+0x24),_ss_cols=MEM16(ecx+0x26);
    if(_ss_rows>16 || _ss_cols>16)_ss_domain=0;
    uint32_t _ss_scan_rows=_ss_rows>_ss_ni?_ss_rows:_ss_ni,_ss_scan_cols=_ss_cols>_ss_no?_ss_cols:_ss_no;
    for(uint32_t _ss_r=0;_ss_domain && _ss_r<_ss_scan_rows;++_ss_r) {
        uint32_t _ss_cur=MEM32(ecx+0x68+4*_ss_r),_ss_target=MEM32(ecx+0x28+4*_ss_r);
        if(_ss_cur && !ss_fmod_finite_buffer((void*)ADDR(_ss_cur),_ss_scan_cols,8.0f))_ss_domain=0;
        if(_ss_target && !ss_fmod_finite_buffer((void*)ADDR(_ss_target),_ss_scan_cols,8.0f))_ss_domain=0;
        uint32_t _ss_delta=MEM32(ecx+0xA8+4*_ss_r);
        if(_ss_delta && !ss_fmod_finite_buffer((void*)ADDR(_ss_delta),_ss_scan_cols,8.0f))_ss_domain=0;
        if(MEM16(ecx+0xF0) && (!_ss_cur || !_ss_target || !_ss_delta))_ss_domain=0;
    }
    if(!_ss_domain) {
        if(_ss_dsp_stats)ss_fmod_dsp_note(0x1004F180u,0xFFFFFFFFu,4,_ss_n);
        RECOMP_REGS_OUT();ss_fmod_lifted_1004F180();return;
    }
'''
            else:
                guard = f'''
    extern int ss_fmod_filter_domain(uint32_t, const void *, const void *, const void *, uint32_t, uint32_t, float);
    if (!_ss_native_dsp || !ss_fmod_filter_domain(0x{va:08X}u, (void*)ADDR(ecx),
            (void*)ADDR(MEM32(esp+4)), (void*)ADDR(MEM32(esp+8)), MEM32(esp+12), MEM32(esp+16),
            *(float*)ADDR({"0x100EEC18" if va == 0x10055C82 else "0x100EEEB4"}))) {{
        if (_ss_dsp_stats) ss_fmod_dsp_note(0x{va:08X}u, 0xFFFFFFFFu, 4, MEM32(esp+12));
        RECOMP_REGS_OUT(); ss_fmod_lifted_{va:08X}(); return;
    }}'''
            samples = 'MEM32(esp+12)' if va in (0x10055C82,0x100573D7) else 'MEM32(esp+20)' if va==0x1004F180 else 'MEM32(esp+16)' if va==0x1006C4AC else '32u'
            channels = 'MEM32(esp+16)' if va in (0x10055C82,0x100573D7) else 'MEM32(esp+12)'
            guard += f'\n    if(_ss_dsp_stats)ss_fmod_dsp_note(0x{va:08X}u,0x80000000u|({channels}),1,{samples});\n'
            if va == 0x1006C4AC:
                from fmod_reverb import local_stack, strict_fp_helper
                variants=[]
                for strict in (False,True):
                    variant,_=local_stack(original,strict)
                    name='ss_fmod_reverb_'+('strict' if strict else 'ieee')+'_1006C4AC'
                    variant=variant.replace('ss_fmod_lifted_1006C4AC',name)
                    variant=variant.replace('    RECOMP_ENTER(0x1006C4ACu);','    RECOMP_FLAGS_IN(); /* Entry traced by dispatcher. */')
                    variant=variant.replace('RECOMP_CALL(sub_1006BF70)', 'RECOMP_CALL('+('ss_fmod_downmix_strict_1006BF70' if strict else 'ss_fmod_downmix_1006BF70')+')')
                    variants.append(variant)
                wrapper='''void sub_1006C4AC(void) {
    uint32_t _cf=0,_flag_k=FK_NONE,_flag_a=0,_flag_b=0;
    RECOMP_REGS_LOCALS
    RECOMP_ENTER(0x1006C4ACu);
    extern int ss_fmod_reverb_bypass(void *,const void *,uint32_t,uint32_t);
    /* Internal thiscall: in, out, channels, frames, rate, dry, mask; ret 0x1c.
     * The outer read callback returns FMOD_OK and preserves its channel count. */
    if (ss_fmod_reverb_bypass((void*)ADDR(MEM32(esp+8)),
            (const void*)ADDR(MEM32(esp+4)), MEM32(esp+16), MEM32(esp+12))) {
        esp += 32;
        RECOMP_REGS_OUT(); return;
    }

    extern int ss_fmod_native_dsp_enabled(uint32_t);
    extern int ss_fmod_dsp_stats_enabled(void);
    extern void ss_fmod_dsp_note(uint32_t,uint32_t,unsigned,uint32_t);
    const int _ss_native_dsp=ss_fmod_native_dsp_enabled(0x1006C4ACu);
    const int _ss_dsp_stats=ss_fmod_dsp_stats_enabled();
    /* SS_DSP_REGION serial=0 branch=0x1006C4AC */
    /* SS_DSP_SCALAR_BEGIN */
    if(_ss_dsp_stats)ss_fmod_dsp_note(0x1006C4ACu,0x80000000u|MEM32(esp+12),0,MEM32(esp+16));
'''+guard+'''
    if(_ss_dsp_stats)ss_fmod_dsp_note(0x1006C4ACu,0u,3,1);
    int _ss_strict=ss_fmod_reverb_strict_fp();
    RECOMP_REGS_OUT();
    if(_ss_strict)ss_fmod_reverb_strict_1006C4AC();else ss_fmod_reverb_ieee_1006C4AC();
}
'''
                text=re.sub(r'^void sub_1006C4AC\(void\) \{.*?(?=^void sub_|\Z)',lambda m:wrapper+'\n',text,flags=re.S|re.M)
                text='static void ss_fmod_reverb_ieee_1006C4AC(void);\nstatic void ss_fmod_reverb_strict_1006C4AC(void);\n'+strict_fp_helper+text+'\n'+'\n'.join(variants)
            else:
                text = text.replace(marker, marker + guard)
            text = f'static void ss_fmod_lifted_{va:08X}(void);\n' + text + '\n' + original
        text = adapt_blocks(adapt_mpeg(text))
    return text


MPEG_PROLOGUE = """void sub_{va:08X}(void) {{
    uint32_t _cf = 0, _flag_k = FK_NONE, _flag_a = 0, _flag_b = 0;
    RECOMP_REGS_LOCALS
    RECOMP_ENTER(0x{va:08X}u);
    extern int ss_fmod_native_dsp_enabled(uint32_t);
    extern int ss_fmod_dsp_stats_enabled(void);
    extern void ss_fmod_dsp_note(uint32_t, uint32_t, unsigned, uint32_t);
    const int _ss_dsp_stats = ss_fmod_dsp_stats_enabled();
    if (_ss_dsp_stats) ss_fmod_dsp_note(0x{va:08X}u, 0u, 0, 1);
    /* The kernels round to nearest, like the lifted code under this control word. */
    if (ss_fmod_native_dsp_enabled(0x{va:08X}u) && !(_fpu_cw & 0x0C00)) {{
{body}    }}
    RECOMP_REGS_OUT(); ss_fmod_lifted_{va:08X}();
}}
"""
# xor eax, eax sets the flags every one of these functions returns with.
MPEG_RETURN = "if (_ss_dsp_stats) ss_fmod_dsp_note(0x{va:08X}u, 0u, 1, 1); _flag_k = FK_TEST; _flag_a = 0; _flag_b = 0; _cf = 0; RECOMP_FLAGS_OUT(); RECOMP_REGS_OUT(); return;"

MPEG_BODIES = {
    # cdecl(pcm16, floats, samples, destination stride, source stride, scale).
    0x10051CD0: """        extern int ss_fmod_pcm16_block(void *, const void *);
        if (ss_fmod_pcm16_block((void *)ADDR(0), (const void *)ADDR(esp))) {
            esp += 4; %(ret)s
        }
""",
    # thiscall(out, bands, channels, stride), ret 0x10: one slot of every channel.
    0x10081F65: """        extern int ss_fmod_mpeg_slot(const void *, const void *const *, void *, void *, const void *, const void *, uint32_t, uint32_t, void *);
        uint32_t _st_ = MEM32(ecx + 0x104), _out = MEM32(esp + 4), _bands = MEM32(esp + 8);
        uint32_t _nch = MEM32(esp + 12), _stride = MEM32(esp + 16), _layer = MEM32(_st_ + 0x4868);
        uint32_t _window = MEM32(0x101C00F8);
        /* The stock 32767.0 scale is part of the kernel. */
        if (_out && _nch - 1u < 8u && _stride - 1u < 16u && (_layer == 2 || _layer == 3) && _window &&
            MEM64(0x100CD0B0) == 0x40DFFFC000000000ull) {
            uint32_t _bo = (MEM32(_st_ + 0x48A4) - 1) & 15, _odd = _bo & 1, _phase = _bo + (_odd ^ 1);
            uint32_t _buffers = MEM32(_st_ + 0x2440), _step = _layer == 2 ? 0x200u : 0x900u, _i;
            const void *_cos[5] = { (void *)ADDR(MEM32(0x100F13DC)), (void *)ADDR(MEM32(0x100F13E0)), (void *)ADDR(MEM32(0x100F13E4)),
                                    (void *)ADDR(MEM32(0x100F13E8)), (void *)ADDR(MEM32(0x100F13EC)) };
            for (_i = 0; _i < _nch; ++_i) {
                uint32_t _base = _buffers + 0x900u * _i, _rows = _base + 0x480u * (_odd ^ 1);
                if (!ss_fmod_mpeg_slot((void *)ADDR(_window), _cos, (void *)ADDR(_base + 4 * (288 * _odd + ((_odd + _bo) & 15))),
                                       (void *)ADDR(_rows + 4 * _phase), (void *)ADDR(_bands + _step * _i),
                                       (void *)ADDR(_rows), _phase, _stride, (void *)ADDR(_out + 2 * _i)))
                    break;      /* only possible before the first output */
            }
            if (_i == _nch) {
                MEM32(_st_ + 0x48A4) = _bo;
                eax = 0; esp += 20; %(ret)s
            }
        }
""",
    # thiscall(in, out, channel, granule info), ret 0x10: long blocks only.
    0x100865A4: """        extern int ss_fmod_mpeg_hybrid_long(void *, const void *, void *, const void *, const void *, void *, uint32_t, const void *const *);
        uint32_t _st_ = MEM32(ecx + 0x104), _ch = MEM32(esp + 12), _gr = MEM32(esp + 16);
        uint32_t _type = MEM32(_gr + 0x10), _limit = MEM32(_gr + 0x40), _blc = _st_ + 0x48B0 + 4 * _ch, _b = MEM32(_blc);
        if (_ch < 2 && !MEM32(_gr + 0x14) && _type != 2 && _type < 4 && _limit <= 32 && _b < 2) {
            static const uint32_t _va[17] = { 0x101C438C, 0x101C46CC, 0x101C46D0, 0x101C46D4, 0x101CFE74, 0x101CFE78, 0x101C46E4, 0x101CFE7C,
                0x101CDBCC, 0x101CDBD0, 0x101CDBD4, 0x101CDBD8, 0x101CDBDC, 0x101CDBE0, 0x101CDBE4, 0x101CDBE8, 0x101CDBEC };
            const void *_cst[17];
            for (unsigned _i = 0; _i < 17; ++_i) _cst[_i] = (void *)ADDR(_va[_i]);
            if (ss_fmod_mpeg_hybrid_long((void *)ADDR(MEM32(esp + 4)), (void *)ADDR(_st_ + 0x2444 + 0x900 * (_ch + 2 * _b)),
                    (void *)ADDR(_st_ + 0x2444 + 0x900 * (_ch + 2 * (1 - _b))), (void *)ADDR(0x101CDF88 + 0x90 * _type),
                    (void *)ADDR(0x101C5950 + 0x90 * _type), (void *)ADDR(MEM32(esp + 8)), (_limit + 1) & ~1u, _cst)) {
                MEM32(_blc) = 1 - _b;
                eax = 0; esp += 20; %(ret)s
            }
        }
""",
    # stdcall(samples, granule info), ret 8: alias reduction.
    0x10085997: """        extern int ss_fmod_mpeg_antialias(void *, uint32_t, const void *, const void *);
        uint32_t _gr = MEM32(esp + 8), _count = MEM32(_gr + 0x10) == 2 ? (MEM32(_gr + 0x14) ? 1u : ~0u) : MEM32(_gr + 0x40) - 1;
        if (_count < 32 && ss_fmod_mpeg_antialias((void *)ADDR(MEM32(esp + 4)), _count, (void *)ADDR(0x101CF7B8), (void *)ADDR(0x101CDF68))) {
            eax = 0; esp += 12; %(ret)s
        }
""",
    # thiscall(bit_alloc, bands, scales, part), ret 0x10: layer II samples.
    0x100824F8: """        extern int ss_fmod_mpeg_layer2(const void *, uint32_t, const void *, const void *, const void *, const void *, const void *const *,
                                       uint32_t, uint32_t, uint32_t, uint32_t, void *);
        uint32_t _st_ = MEM32(ecx + 0x104), _bit = MEM32(_st_ + 0x48A8);
        const void *_groups[3] = { (void *)ADDR(0x101C3500), (void *)ADDR(0x101C3560), (void *)ADDR(0x101C36E0) };
        int _used = ss_fmod_mpeg_layer2((void *)ADDR(MEM32(_st_ + 0x48AC)), _bit, (void *)ADDR(MEM32(_st_ + 0x484C)), (void *)ADDR(MEM32(esp + 4)),
            (void *)ADDR(MEM32(esp + 12)), (void *)ADDR(0x101C1A00), _groups, MEM32(_st_ + 0x4850), MEM32(_st_ + 0x4854), MEM32(_st_ + 0x4858),
            MEM32(esp + 16), (void *)ADDR(MEM32(esp + 8)));
        if (_used >= 0) {
            _bit += (uint32_t)_used;
            MEM32(_st_ + 0x48AC) += _bit >> 3; MEM32(_st_ + 0x48A8) = _bit & 7;
            eax = 0; esp += 20; %(ret)s
        }
""",
    # thiscall(xr, scale factors, granule info, rate index, part2 bits), ret 0x14: long blocks only.
    0x10083E8E: """        extern int ss_fmod_mpeg_dequantize(float *, const uint8_t *, uint32_t *, int, const uint32_t *, uint32_t, const void *const *, const uint32_t *,
                                           const uint32_t *, const float *, const float *, const int32_t *, const int32_t *, const int32_t *, unsigned, int *);
        uint32_t _st_ = MEM32(ecx + 0x104), _gr = MEM32(esp + 12), _sf = MEM32(esp + 16);
        uint32_t _pairs = MEM32(_gr + 8), _r1 = MEM32(_gr + 0x44), _r2 = MEM32(_gr + 0x48), _bits = MEM32(_st_ + 0x48A8);
        uint32_t _id[4] = { MEM32(_gr + 0x18), MEM32(_gr + 0x1C), MEM32(_gr + 0x20), MEM32(_gr + 0x54) + 32 };
        if (MEM32(_gr + 0x10) != 2 && _pairs <= 288 && _r1 <= _r2 && _r2 <= 576 && _id[0] < 32 && _id[1] < 32 && _id[2] < 32 &&
            _id[3] - 32 < 2 && _sf < 9 && _bits < 8 && MEM32(_gr + 0x50) < 2) {
            uint32_t _region[3] = { _pairs < _r1 ? _pairs : _r1, _pairs <= _r1 ? 0 : (_pairs < _r2 ? _pairs : _r2) - _r1, _pairs > _r2 ? _pairs - _r2 : 0 };
            uint32_t _lin[3];
            const void *_tree[4];
            int _band;
            for (unsigned _i = 0; _i < 3; ++_i) {
                _lin[_i] = MEM32(0x100F49A8 + 8 * _id[_i]);
                _tree[_i] = (void *)ADDR(MEM32(0x100F49AC + 8 * _id[_i]));
            }
            _tree[3] = (void *)ADDR(MEM32(0x100F4AAC + 8 * (_id[3] - 32)));
            eax = ss_fmod_mpeg_dequantize((float *)ADDR(MEM32(esp + 4)), (const uint8_t *)ADDR(MEM32(_st_ + 0x48AC)), &_bits,
                (int)(MEM32(_gr + 4) - MEM32(esp + 20)), _region, (288 - _pairs) >> 1, _tree, _id, _lin, (const float *)ADDR(MEM32(_gr + 0x64)),
                (const float *)ADDR(0x101C5B90), (const int32_t *)ADDR(MEM32(0x101C4328 + 12 * _sf)),
                (const int32_t *)ADDR(MEM32(_gr + 0x4C) ? 0x100F4AB8 : 0x101D14A8), (const int32_t *)ADDR(MEM32(esp + 8)), MEM32(_gr + 0x50) + 1, &_band);
            MEM32(_gr + 0x3C) = _band + 1;
            MEM32(_gr + 0x40) = MEM32(0x101C4390 + 4 * (_band + 1 + 23 * _sf));
            MEM32(_st_ + 0x48AC) += (uint32_t)((int32_t)_bits >> 3); MEM32(_st_ + 0x48A8) = _bits & 7;
            esp += 24; %(ret)s
        }
""",
    # thiscall(in, out, frames, channels, unused), ret 0x14: parametric EQ (not MPEG, same method).
    0x1005B108: """        extern int ss_fmod_eq6_block(void *, const float *, float *, uint32_t, uint32_t, float *);
        if (MEM32(esp + 4) && ss_fmod_eq6_block((void *)ADDR(ecx), (const float *)ADDR(MEM32(esp + 4)),
                (float *)ADDR(MEM32(esp + 8)), MEM32(esp + 12), MEM32(esp + 16), (float *)ADDR(0x100EF3F8))) {
            eax = 0; esp += 24; %(ret)s
        }
        extern int ss_fmod_param_eq(void *, const void *, void *, uint32_t, uint32_t, void *);
        if (MEM32(esp + 4) && ss_fmod_param_eq((void *)ADDR(ecx), (void *)ADDR(MEM32(esp + 4)), (void *)ADDR(MEM32(esp + 8)),
                                               MEM32(esp + 12), MEM32(esp + 16), (void *)ADDR(0x100EF3F8))) {
            eax = 0; esp += 24; %(ret)s
        }
""",
    # cdecl(source, destination, frames, left, right): mixer, stereo and mono source. All registers are preserved.
    0x1004DE9C: """        extern int ss_fmod_mix_block(void *, const void *, unsigned);
        if (ss_fmod_mix_block((void *)ADDR(0), (const void *)ADDR(esp), 2)) {
            esp += 4; %(ret)s
        }
""",
    0x1004DDE0: """        extern int ss_fmod_mix_block(void *, const void *, unsigned);
        if (ss_fmod_mix_block((void *)ADDR(0), (const void *)ADDR(esp), 1)) {
            esp += 4; %(ret)s
        }
""",
    # cdecl(output, frames, pcm16, position, step): linear resampler, stereo and mono. All registers are preserved.
    0x10062404: """        extern int ss_fmod_resample_block(void *, const void *, unsigned);
        if (ss_fmod_resample_block((void *)ADDR(0), (const void *)ADDR(esp), 2)) {
            esp += 4; %(ret)s
        }
""",
    0x10062220: """        extern int ss_fmod_resample_block(void *, const void *, unsigned);
        if (ss_fmod_resample_block((void *)ADDR(0), (const void *)ADDR(esp), 1)) {
            esp += 4; %(ret)s
        }
""",
}


def adapt_mpeg(text):
    """Replace whole MPEG decoder (and EQ) functions; the lifted body stays as the fallback."""
    import re
    for va, body in MPEG_BODIES.items():
        match = re.search(rf'^void sub_{va:08X}\(void\) \{{.*?(?=^(?:static .*)?void s\w+\(void\) \{{|\Z)', text, re.S | re.M)
        if not match:
            continue
        lifted = match[0].replace(f'void sub_{va:08X}(void)', f'static __attribute__((noinline)) void ss_fmod_lifted_{va:08X}(void)', 1)
        text = text[:match.start()] + lifted + MPEG_PROLOGUE.format(va=va, body=body % {'ret': MPEG_RETURN.format(va=va)}) + '\n' + text[match.end():]
    return text


# CRT memset: many callers with small sizes, so no register copies and no statistics.
MEMSET = """void sub_100A09A0(void) {
    extern int ss_fmod_memset(void *, uint32_t, uint32_t);
    uint32_t _sp = g_esp, _dst = MEM32(_sp + 4);
    if (ss_fmod_memset((void *)ADDR(_dst), MEM32(_sp + 8), MEM32(_sp + 12))) {
        g_eax = _dst; g_esp = _sp + 4;
        return;
    }
    ss_fmod_lifted_100A09A0();
}
"""

REVERB_NOTE = "    if(_ss_dsp_stats)ss_fmod_dsp_note(0x1006C4ACu,0x80000000u|MEM32(esp+12),0,MEM32(esp+16));\n"
REVERB_BLOCK = """    extern int ss_fmod_reverb_block(void *,uint32_t,const void *);
    if(_ss_native_dsp && ss_fmod_reverb_block((void*)ADDR(0),ecx,(const void*)ADDR(esp))) {
        if(_ss_dsp_stats)ss_fmod_dsp_note(0x1006C4ACu,0x80000000u|MEM32(esp+12),1,MEM32(esp+16));
        eax=MEM32(esp+16); esp+=32;
        RECOMP_REGS_OUT(); return;
    }
"""
BIQUAD_NOTE = "    if(_ss_dsp_stats)ss_fmod_dsp_note(0x10055C82u,0x80000000u|(MEM32(esp+16)),1,MEM32(esp+12));\n"
BIQUAD_BLOCK = """    extern int ss_fmod_biquad_stereo_block(void *, const float *, float *, uint32_t, uint32_t, float *);
    if (ss_fmod_biquad_stereo_block((void*)ADDR(ecx), (const float*)ADDR(MEM32(esp+4)), (float*)ADDR(MEM32(esp+8)),
            MEM32(esp+12), MEM32(esp+16), (float*)ADDR(0x100EEC18))) {
        eax = 0; esp += 20;
        RECOMP_REGS_OUT(); return;
    }
"""


MATRIX6_NOTE = '    if(_ss_dsp_stats)ss_fmod_dsp_note(0x1004F180u,0x80000000u|(MEM32(esp+12)),1,MEM32(esp+20));\n'
MATRIX6_BLOCK = """    extern int ss_fmod_matrix6_block(void *, uint32_t, const void *);
    if (ss_fmod_matrix6_block((void *)ADDR(0), ecx, (const void *)ADDR(esp))) {
        eax = 0; esp += 24;
        _flag_k = FK_TEST; _flag_a = 0; _flag_b = 0; _cf = 0;
        RECOMP_FLAGS_OUT(); RECOMP_REGS_OUT(); return;
    }
"""

RECURSIVE6_NOTE = '    if(_ss_dsp_stats)ss_fmod_dsp_note(0x100573D7u,0x80000000u|(MEM32(esp+16)),1,MEM32(esp+12));\n'
RECURSIVE6_BLOCK = """    extern int ss_fmod_recursive6_block(void *, const float *, float *, uint32_t, uint32_t, float *);
    if (ss_fmod_recursive6_block((void *)ADDR(ecx), (const float *)ADDR(MEM32(esp+4)), (float *)ADDR(MEM32(esp+8)),
            MEM32(esp+12), MEM32(esp+16), (float *)ADDR(0x100EEEB4))) {
        eax = 0; esp += 20; RECOMP_REGS_OUT(); return;
    }
"""

def adapt_blocks(text):
    """Whole-block kernels in front of the per-sample ones (reverb, stereo biquad), and the CRT memset."""
    import re
    for note, block in ((REVERB_NOTE, REVERB_BLOCK), (BIQUAD_NOTE, BIQUAD_BLOCK), (MATRIX6_NOTE, MATRIX6_BLOCK), (RECURSIVE6_NOTE, RECURSIVE6_BLOCK)):
        if note in text:
            text = text.replace(note, note + block, 1)
    match = re.search(r'^void sub_100A09A0\(void\) \{.*?(?=^(?:static .*)?void s\w+\(void\) \{|\Z)', text, re.S | re.M)
    if match:
        lifted = match[0].replace('void sub_100A09A0(void)', 'static __attribute__((noinline)) void ss_fmod_lifted_100A09A0(void)', 1)
        text = text[:match.start()] + lifted + MEMSET + '\n' + text[match.end():]
    return text
