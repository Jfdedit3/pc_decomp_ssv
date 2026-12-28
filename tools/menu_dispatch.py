"""Instrument the three lifted menu dispatchers before guest-address folding."""

OWNERS = (b'00454DE0', b'00454E41', b'00454E49')
BEGIN = b'L_00454FCA:'
END = b'L_00454FDA:'
UPDATED = b'    ecx = MEM32(0xD584A4); /* 0x00454FED: mov ecx, dword ptr [0xd584a4] */'


def instrument_menu_dispatch(data):
    # Input is the uninstrumented build copy. Do not silently run with a
    # missing consumer, a partial set of clones or stale embedded callbacks.
    nl = b'\r\n' if b'\r\n' in data else b'\n'
    header = b'#include "functions.h"' + nl
    if (data.count(header) != 1 or b'ss_ui_dispatch_' in data
            or any(data.count(label) != 3 for label in (BEGIN, END, UPDATED, b'L_00454FD8:'))):
        raise ValueError('menu dispatch labels or declarations changed')
    for owner in OWNERS:
        start = b'void sub_' + owner + b'(void) {'
        if data.count(start) != 1:
            raise ValueError('missing or duplicate menu dispatcher ' + owner.decode())
        block = data.split(start, 1)[1].split(b'\n}', 1)[0].replace(b'\r\n', b'\n')
        # The layer path jumps straight to FD8. All skips join at FDA.
        points = (b'0x00454EC0: call 0x4d6150', b'0x00454F53: cmp', b'goto L_00454FD8;',
                  b'0x00454FB9: call 0x44ff40', b'0x00454FC8: jne 0x454fda',
                  b'\n' + BEGIN + b'\n    ecx = MEM32(0xD584A8);', b'edx = MEM32(edx + 0x2C); /* 0x00454FD2:',
                  b'0x00454FD6: mov ecx, eax', b'\nL_00454FD8:\n    RECOMP_ICALL',
                  b'(edx); /* 0x00454FD8: call edx */', b'\n' + END + b'\n',
                  b'RECOMP_CALL(sub_00451350); /* 0x00454FE8: call 0x451350 */\n    RECOMP_FLAGS_IN();\n' + UPDATED)
        for point in points:
            if point not in block:
                raise ValueError(f'menu dispatcher {owner!r} missing {point!r}')
            block = block.split(point, 1)[1]
    # Guest calls inside the touch hook can clobber eax, ecx and edx.
    # At FCA only eax (the actual receiver) is live. Both others reload below.
    before = (b'    { uint32_t ui_screen = eax; RECOMP_REGS_OUT(); ss_ui_dispatch_begin(ui_screen); '
              b'RECOMP_REGS_IN(); eax = ui_screen; }')
    after = b'    RECOMP_REGS_OUT(); ss_ui_dispatch_end(); RECOMP_REGS_IN();'
    updated = b'    RECOMP_REGS_OUT(); ss_ui_dispatch_updated(); RECOMP_REGS_IN();'
    decl = (b'extern void ss_ui_dispatch_begin(uint32_t);' + nl
            + b'extern void ss_ui_dispatch_end(void);' + nl
            + b'extern void ss_ui_dispatch_updated(void);' + nl)
    result = (data.replace(header, header + decl, 1)
              .replace(BEGIN + nl, BEGIN + nl + before + nl)
              .replace(END + nl, END + nl + after + nl)
              .replace(UPDATED, updated + nl + UPDATED))
    if any(result.count(hook) != 3 for hook in (before, after, updated)):
        raise ValueError('incomplete menu dispatch instrumentation')
    return result
