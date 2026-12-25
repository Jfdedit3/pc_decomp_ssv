"""Pinned entry/return probes; no guest registers or flags are modified."""
import re

def adapt(address, text):
    changed = False
    def callsite(m):
        nonlocal changed
        target, site = int(m[1],16), int(m[2],16)
        changed = True
        return f'    ss_livery_site(0x{target:08X}u, 0x{site:08X}u);\n' + m[0]
    pattern = r'    RECOMP_CALL\(sub_(004209A0|0041FDA0|00A1EEC0|00A1ECB0)\); /\* 0x([0-9A-F]{8}): call [^\n]+'
    lines=text.splitlines(keepends=True)
    output=[]
    for line in lines:
        m=re.match(pattern,line)
        if m and (not output or 'ss_livery_site(' not in output[-1]):
            output.append(callsite(m)+'\n')
        else:
            output.append(line)
    text=''.join(output)
    for pc in (0x004209A0, 0x0041FDA0, 0x00A1EEC0, 0x00A1ECB0):
        pattern = rf'(void sub_{pc:08X}\(void\) \{{.*?)(?=\nvoid |\Z)'
        def patch(m):
            nonlocal changed
            body = m[0]
            if 'ss_livery_enter(' in body:
                return body
            marker = f'L_{pc:08X}:\n'
            if marker not in body:
                raise ValueError(f'livery entry missing {pc:08X}')
            body = body.replace(marker, marker + f'    ss_livery_enter(0x{pc:08X}u, ecx, MEM32(esp));\n', 1)
            # Insert before every normal return. These functions have no tail calls.
            body, n = re.subn(r'(    RECOMP_FLAGS_OUT\(\); esp \+= \d+; \{ RECOMP_REGS_OUT\(\); return; \})',
                             f'    ss_livery_leave(0x{pc:08X}u);\n\\1', body)
            if not n:
                raise ValueError(f'livery return missing {pc:08X}')
            changed = True
            return body
        text = re.sub(pattern, patch, text, flags=re.S)
    if changed and '#include "ss_livery.h"' not in text:
        text = text.replace('#include "functions.h"\n', '#include "functions.h"\n#include "ss_livery.h"\n', 1)
    return text
