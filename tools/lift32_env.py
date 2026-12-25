"""x87 environment lowering against the existing fixed-window runtime state."""


def lift_environment(lifter, insn):
    m = insn.mnemonic
    if m not in ('fnstenv', 'fstenv', 'fldenv', 'fninit', 'finit'):
        return None
    # FPU environment registers are per-thread macros (recomp_types.h struct recomp_cpu, gen 22).
    declarations = ''
    if m in ('fninit', 'finit'):
        return ['{ ' + declarations + '_fpu_cw = 0x037F; _fp_top = 0; _fpu_cmp = 1; '
                'g_fpu_sw = 0; g_fpu_tw = 0xFFFF; g_fpu_cs = g_fpu_ds = g_fpu_opcode = 0; '
                'g_fpu_ip = g_fpu_op = 0; }']
    op = insn.operands[0]
    addr = lifter._fmt_mem_addr(op.mem)
    # Operand-size prefix selects the 14-byte rather than 28-byte protected-mode image.
    prefixes = []
    for byte in insn.bytes:
        if byte not in (0x66, 0x67, 0x26, 0x2E, 0x36, 0x3E, 0x64, 0x65, 0x9B):
            break
        prefixes.append(byte)
    short = 0x66 in prefixes
    sw, tw, ip, cs, dp, ds = (2, 4, 6, 8, 10, 12) if short else (4, 8, 12, 16, 20, 24)
    width = 16 if short else 32
    if m == 'fldenv':
        code = (f'uint16_t _sw = MEM16(_a + {sw}), _tw = MEM16(_a + {tw}); '
                'unsigned _old = (8 - _fp_top) & 7, _new = (_sw >> 11) & 7; '
                # FLDENV changes TOP without changing physical registers.
                'double _values[8]; int64_t _shadow[8]; '
                'for (unsigned _i = 0; _i < 8; ++_i) { _values[_i] = _st[_i]; _shadow[_i] = g_st_i64[_i]; } '
                'for (unsigned _i = 0; _i < 8; ++_i) { unsigned _j = (_i + _new - _old) & 7; '
                '_st[_i] = _values[_j]; g_st_i64[_i] = _shadow[_j]; } '
                '_fpu_cw = MEM16(_a); g_fpu_sw = _sw; g_fpu_tw = _tw; '
                '_fp_top = (8 - _new) & 7; if (!_fp_top && _tw != 0xFFFF) _fp_top = 8; '
                '_fpu_cmp = 0x10000 | (_sw & 0x4700); '
                f'g_fpu_ip = MEM{width}(_a + {ip}); g_fpu_cs = MEM16(_a + {cs}); '
                f'g_fpu_op = MEM{width}(_a + {dp}); g_fpu_ds = MEM16(_a + {ds}); ')
        if not short:
            code += 'g_fpu_opcode = MEM16(_a + 18) & 0x7FF; '
    else:
        code = ('unsigned _top = (8 - _fp_top) & 7; uint16_t _tw = 0xFFFF; '
                'unsigned _cc = _fpu_cmp >= 0x10000 ? (_fpu_cmp & 0x4700) : '
                '_fpu_cmp == 2 ? 0x4500 : _fpu_cmp < 0 ? 0x100 : _fpu_cmp == 0 ? 0x4000 : 0; '
                'for (unsigned _i = 0; _i < 8 && _i < (unsigned)_fp_top; ++_i) { '
                'unsigned _tag = _st[_i] == 0.0 ? 1 : !isfinite(_st[_i]) ? 2 : 0; '
                'unsigned _shift = 2 * ((_top + _i) & 7); '
                '_tw = (uint16_t)((_tw & ~(3u << _shift)) | (_tag << _shift)); } '
                f'MEM16(_a) = _fpu_cw; MEM16(_a + {sw}) = (g_fpu_sw & 0x807F) | (_top << 11) | _cc; '
                f'MEM16(_a + {tw}) = _tw; MEM{width}(_a + {ip}) = g_fpu_ip; '
                f'MEM16(_a + {cs}) = g_fpu_cs; MEM{width}(_a + {dp}) = g_fpu_op; MEM16(_a + {ds}) = g_fpu_ds; ')
        if not short:
            code += 'MEM16(_a + 2) = MEM16(_a + 6) = MEM16(_a + 10) = MEM16(_a + 26) = 0xFFFF; MEM16(_a + 18) = g_fpu_opcode & 0x7FF; '
        code += '_fpu_cw |= 0x3F; '
    return ['{ ' + declarations + f'uint32_t _a = (uint32_t)({addr}); ' + code + '}']
