"""Headless IDAPython export; operates only on the analysis copy."""
import json
import os
import ida_auto
import ida_bytes
import ida_funcs
import ida_name
import ida_nalt
import ida_segment
import ida_xref
import idaapi
import idautils
import idc

print('P2a: waiting for auto-analysis')
ida_auto.auto_wait()
allowed = {'.text', 'Stext', 'Sitext'}
helpers = {0x19759D2, 0x1975AD5, 0x1976BF9, 0x197784F, 0x1977878}
def code(ea):
    s = ida_segment.getseg(ea)
    return bool(s and (ida_segment.get_segm_name(s) in {'.text', 'Stext'} or
                       0x19758D0 <= ea < 0x1977880 or ea in helpers))

# Data references include vtables, RTTI-associated method arrays, CRT and callbacks.
pointers = []
for seg in idautils.Segments():
    s = ida_segment.getseg(seg)
    # Resource/protection bytes contain accidental pointer-shaped integers.
    if ida_segment.get_segm_name(s) in {'.rdata', '.data', '.tls', 'Sidata'}:
        for ea in range(s.start_ea, s.end_ea - 3, 4):
            target = ida_bytes.get_dword(ea)
            if code(target):
                pointers.append({'slot': ea, 'target': target})
                if ida_bytes.is_code(ida_bytes.get_flags(target)):
                    ida_funcs.add_func(target)
for ea in helpers:
    ida_funcs.add_func(ea)
ida_auto.auto_wait()
functions = []
switches = []
for ea in idautils.Functions():
    if code(ea):
        f = ida_funcs.get_func(ea)
        functions.append(dict(address=ea, end=f.end_ea, flags=f.flags,
                              name=ida_name.get_name(ea), section=idc.get_segm_name(ea),
                              provenance='IDA auto-analysis'))
        for item in idautils.FuncItems(ea):
            si = ida_nalt.get_switch_info(item)
            if si:
                cases = ida_xref.calc_switch_cases(item, si)
                switches.append(dict(address=item, table=si.jumps, count=si.ncases,
                                     element_size=si.get_jtable_element_size(),
                                     targets=list(cases.targets) if cases else []))
names = [{'address': ea, 'name': name} for ea, name in idautils.Names()
         if any(part in name.lower() for part in ('??_7', '??_r', '__xi_', '__xc_', 'setjmp', 'longjmp'))]
crt_tables = []
for function in functions:
    if 'initterm' not in function['name'].lower():
        continue
    for callsite in idautils.CodeRefsTo(function['address'], False):
        item, pushes = callsite, []
        for _ in range(10):
            item = idc.prev_head(item)
            if idc.print_insn_mnem(item) == 'push' and idc.get_operand_type(item, 0) == idc.o_imm:
                pushes.append(idc.get_operand_value(item, 0))
                if len(pushes) == 2:
                    break
        if len(pushes) == 2:
            lo, hi = sorted(pushes)
            if 0 < hi - lo <= 0x100000 and (hi - lo) % 4 == 0:
                crt_tables.append(dict(callsite=callsite, begin=lo, end=hi,
                                       initterm=function['address']))
path = os.path.join(os.path.dirname(idc.get_input_file_path()), 'catalog.json')
print('P2a: exporting %d functions, %d pointer slots, %d switches' % (len(functions), len(pointers), len(switches)))
with open(path, 'w') as stream:
    json.dump(dict(functions=functions, data_pointers=pointers, switches=switches,
                   rtti_crt_setjmp_names=names, crt_tables=crt_tables), stream, indent=2)
idaapi.qexit(0)
