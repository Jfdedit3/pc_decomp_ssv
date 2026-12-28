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
    required = {owner for owner, *_ in RINGS} | {0x4B2760}
    found = set()
    for path in folder.glob('functions_*.c'):
        text = path.read_text(encoding='utf-8')
        owners = {a for a in required if f'void sub_{a:08X}(void)' in text}
        if owners:
            fps_hooks(text)
            found |= owners
    if found != required:
        raise ValueError('missing rewind/timing functions: ' + ', '.join(f'{a:08X}' for a in required - found))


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
        text = text.replace('#include "functions.h"\n',
                            '#include "functions.h"\nextern unsigned ss_fps_counter_step(unsigned);\n', 1)
    return text.encode('utf-8') if binary else text
