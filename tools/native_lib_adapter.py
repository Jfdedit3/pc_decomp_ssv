"""Bind guest entries while retaining the generated bodies as oracles."""

ADDRESSES = (
    0x00531770, 0x00508680, 0x00ACC0F0, 0x005317C0, 0x00412520,
    0x00412620, 0x00A37B20, 0x00670DA0, 0x00670E10, 0x005E7730,
    0x0197770F, 0x019774C2, 0x005E5770, 0x019773A9, 0x00530610,
    0x007577B0, 0x00758AA0, 0x0153E120, 0x0153EE50,
    0x005DE380, 0x005DE320, 0x005DE560, 0x005DFB60,
    0x0197591E, 0x019758D0, 0x01975AD5, 0x01976BF9,
)


def adapt(address, text):
    del address
    changed = False
    for va in ADDRESSES:
        name = f"sub_{va:08X}"
        declaration = f"void {name}(void) {{"
        if declaration not in text or f"void {name}_lifted(void) {{" in text:
            continue
        wrapper = (f"static void {name}_lifted(void);\n"
                   f"void {name}(void) {{ ss_native_lib_dispatch(0x{va:08X}u, {name}_lifted); }}\n"
                   f"static void {name}_lifted(void) {{")
        text = text.replace(declaration, wrapper, 1)
        changed = True
    if changed:
        anchor = '#include "functions.h"\n'
        if anchor not in text:
            raise ValueError("native library adapter: functions.h missing")
        text = text.replace(anchor, anchor +
                            'extern void ss_native_lib_dispatch(uint32_t, void (*)(void));\n', 1)
    return text
