"""Checked rewrites for the retail image's two rewind rings."""
# Source: back-on-air by xenophobentx (MIT).
import re

RINGS = (
    (0x7BB8F0, 0x7BB92C, '0x870u', '0x10E0u'),
    (0x7BB8F0, 0x7BB952, '0xB4u', '0x168u'),
    (0x7C7E30, 0x7C7E5E, '0x00043804u', '0x00087004u'),
    (0x7C7E30, 0x7C7E8C, '0xB4u', '0x168u'),
    (0x7C7E30, 0x7C7E9A, '0xB4u', '0x168u'),
    (0x7C7E30, 0x7C7EAC, '0xB4u', '0x168u'),
)


def check_fps_sites(folder):
    required = {owner for owner, *_ in RINGS} | {0x4B2760, 0x7C7B40, 0xAB2630, 0x8D2420}
    found = set()
    for path in folder.glob('functions_*.c'):
        text = path.read_bytes().decode('utf-8')
        owners = {a for a in required if f'void sub_{a:08X}(void)' in text}
        if owners:
            fps_hooks(text)
            found |= owners
    if found != required:
        raise ValueError('missing rewind/timing functions: ' + ', '.join(f'{a:08X}' for a in required - found))


# Missing prototypes make C callers read a float from w0 instead of s0 on
# arm64. Check the actual bytes sent to Clang, including cached CRLF sources.
_PROTOTYPES = {
    'ss_fps_counter_step': 'extern unsigned ss_fps_counter_step(unsigned);',
    'ss_fps_rewind_scale': 'extern float ss_fps_rewind_scale(void);',
    'ss_fps_rewind_limit': 'extern unsigned ss_fps_rewind_limit(unsigned);',
    'ss_fps_retention': 'extern float ss_fps_retention(float);',
}


def _declare_fps_hooks(text):
    for name, prototype in _PROTOTYPES.items():
        if name + '(' not in text:
            continue
        declarations = re.findall(rf'^extern [^\r\n]*\b{name}\([^\r\n]*', text, re.M)
        if declarations:
            if declarations != [prototype] or text.index(prototype) > text.index(name + '('):
                raise ValueError(f'{name}: misplaced or invalid prototype')
            continue
        headers = list(re.finditer(r'^#include "functions\.h"(\r?\n)', text, re.M))
        if len(headers) != 1 or headers[0].end() > text.index(name + '('):
            raise ValueError(f'{name}: expected one functions.h include before use')
        header = headers[0]
        text = text[:header.end()] + prototype + header[1] + text[header.end():]
    return text


def fps_hooks(text):
    binary = isinstance(text, bytes)
    if binary:
        text = text.decode('utf-8')
    for owner, site, old, new in RINGS:
        if f'void sub_{owner:08X}(void)' not in text:
            continue
        pattern = rf'^.*?/\* 0x{site:08X}:.*$'
        lines = re.findall(pattern, text, re.M)
        if len(lines) != 1:
            raise ValueError(f'rewind site {site:08X}: expected exactly one instruction')
        line = lines[0]
        code, comment = line.split('/*', 1)
        if old in code:
            text = text.replace(line, code.replace(old, new) + '/*' + comment, 1)
        elif new not in code:
            raise ValueError(f'rewind site {site:08X}: expected {old}')
    # This counter gates the debug "Phys frame every X frames (at 60Hz)".
    # The update serial and recording tick identifiers deliberately stay whole.
    if 'void sub_004B2760(void)' in text and 'ss_fps_counter_step(0)' not in text:
        old = '    eax = eax + 1; /* 0x004B2F27: add eax, 1 */'
        if text.count(old) != 1:
            raise ValueError('physics frame counter: missing 004B2F27')
        at = text.index(old)
        before = text.rfind('    _flag_a = (uint32_t)(eax); _flag_b = (uint32_t)(1);', 0, at)
        if before < 0 or at - before > 250:
            raise ValueError('physics frame counter: missing flag operands')
        text = text[:before] + text[before:].replace(
            '    _flag_a = (uint32_t)(eax); _flag_b = (uint32_t)(1);',
            '    unsigned _ss_phys_increment = ss_fps_counter_step(0);\n'
            '    _flag_a = (uint32_t)(eax); _flag_b = _ss_phys_increment;', 1)
        text = text.replace(old, '    eax += _ss_phys_increment; /* 0x004B2F27: fractional physics frame counter */', 1)
    if 'void sub_007C7B40(void)' in text and 'ss_fps_rewind_scale' not in text:
        pattern = r'^.*?/\* 0x007C7B58:.*$'
        lines = re.findall(pattern, text, re.M)
        if len(lines) != 1 or '0xBA0D54' not in lines[0]:
            raise ValueError('moving rewind: expected 007C7B58 tick conversion')
        text = text.replace(lines[0], lines[0] +
            '\n    if (ss_fps_rewind_scale() != 1.0f) _xmm[1].f32[0] *= ss_fps_rewind_scale();', 1)
    if 'void sub_00AB2630(void)' in text and 'ss_fps_rewind_limit' not in text:
        for site, old in ((0xAB284E, '0xB4u'), (0xAB2856, '0xB4u'), (0xAB285D, '0xAu')):
            # Comparisons have a separate flag-operand line; replace only this instruction's operands.
            if site == 0xAB2856:
                pattern = rf'^.*ebp = 0xB4u; /\* 0x00{site:06X}:.*$'
                lines = re.findall(pattern, text, re.M)
                if len(lines) != 1: raise ValueError('rewind cap: missing move')
                text = text.replace(lines[0], lines[0].replace(old, 'ss_fps_rewind_limit(180)'), 1)
            else:
                at = text.index(f'/* 0x00{site:06X}: cmp')
                end = text.index('\n', at)
                # _flag_b follows the disassembly comment.
                stop = text.index('\n', end + 1)
                line = text[end + 1:stop]
                if old not in line: raise ValueError('rewind cap: missing comparison operand')
                value = '180' if site == 0xAB284E else '10'
                text = text[:end + 1] + line.replace(old, 'ss_fps_rewind_limit(' + value + ')') + text[stop:]
    if 'void sub_008D2420(void)' in text and 'ss_fps_retention' not in text:
        lines = re.findall(r'^.*?/\* 0x008D247C:.*$', text, re.M)
        old = 'sse_f32(MEM32(0xBA1C68))'
        if len(lines) != 1 or old not in lines[0]:
            raise ValueError('boost retention: expected 008D247C fixed decay')
        text = text.replace(lines[0], lines[0].replace(old, 'ss_fps_retention(' + old + ')'), 1)
    text = _declare_fps_hooks(text)
    return text.encode('utf-8') if binary else text
