"""Conservative zero-effect summaries for direct, bounded call graphs.

Unknown callees and graph-budget exhaustion stay unknown. This is a partial
analysis: unsupported x87 instructions and indirect callees stay unknown.
"""
import re
from capstone.x86 import X86_OP_IMM, X86_OP_MEM, X86_OP_REG

from x87_locals_analysis import Rejected
from x87_summary_effect import preserves_depth

_INTERCEPTS = {0x100352C8, 0x1002B529, 0x10024C6C, 0x18011BE0, 0x1800CEA0}
_KNOWN_VOID = {0x00757737}  # Orchestrator: security check / non-returning failure path.
_NONFLOAT_DLLS = frozenset(('kernel32.dll', 'user32.dll', 'gdi32.dll', 'advapi32.dll',
                            'ole32.dll', 'oleaut32.dll', 'shell32.dll', 'shlwapi.dll',
                            'winmm.dll', 'ws2_32.dll', 'wsock32.dll', 'wininet.dll',
                            'iphlpapi.dll', 'version.dll', 'ntdll.dll'))
_FLOAT_CRT = frozenset(('sqrt', 'sqrtf', 'sin', 'sinf', 'cos', 'cosf', 'tan', 'tanf',
                        'asin', 'asinf', 'acos', 'acosf', 'atan', 'atanf', 'atan2', 'atan2f',
                        'pow', 'powf', 'exp', 'expf', 'log', 'logf', 'log10', 'log10f',
                        'floor', 'floorf', 'ceil', 'ceilf', 'fmod', 'fmodf', 'fabs', 'fabsf'))


class ZeroEffect(int):
    def __new__(cls, max_stack=0, allowed_depths=None):
        value = super().__new__(cls, 0)
        value.max_stack = max_stack
        value.allowed_depths = None if allowed_depths is None else frozenset(allowed_depths)
        value.touches_caller = allowed_depths is not None and 0 not in allowed_depths
        return value


class FloatEffect(int):
    def __new__(cls, allowed_depths):
        value = super().__new__(cls, 1)
        value.allowed_depths = frozenset(allowed_depths)
        value.touches_caller = True
        return value


class ImportEffect(ZeroEffect):
    def __new__(cls, slot, name):
        value = super().__new__(cls, allowed_depths=range(9))
        value.import_slot = slot
        value.import_name = name
        return value


class CheckedZeroEffect(ZeroEffect):
    def __new__(cls):
        value = super().__new__(cls, allowed_depths=range(9))
        value.runtime_check = True
        value.touches_caller = True
        return value


class FloatImportEffect(FloatEffect):
    def __new__(cls, slot, name):
        value = super().__new__(cls, range(8))
        value.import_slot = slot
        value.import_name = name
        return value


def _bounded_table_targets(function, block, instruction, decoder):
    """Trim heuristic tables only when a dominating unsigned guard proves the limit."""
    targets = decoder.jump_table_targets(instruction)
    operands = instruction.operands or ()
    if len(operands) != 1 or operands[0].type != X86_OP_MEM:
        return targets
    memory = operands[0].mem
    if memory.base or not memory.index or memory.scale != 4:
        return targets
    # Restrict this proof to a single predecessor whose final cmp/ja reaches
    # the dispatch by fallthrough, with no instruction between the two.
    predecessors = [b for b in function.blocks.values() if block.start in b.successors]
    if (len(predecessors) != 1 or len(predecessors[0].instructions) < 2
            or block.start in getattr(function, 'jump_targets', ())):
        return targets
    guard, branch = predecessors[0].instructions[-2:]
    if (len(block.instructions) != 1 or branch.mnemonic.lower() not in ('ja', 'jnbe')
            or branch.end_address != block.start or branch.get_branch_target() == block.start
            or guard.mnemonic.lower() != 'cmp'):
        return targets
    args = guard.operands or ()
    if (len(args) != 2 or args[0].type != X86_OP_REG or args[0].reg != memory.index
            or args[1].type != X86_OP_IMM or not 0 <= args[1].imm < len(targets)):
        return targets
    return targets[:args[1].imm + 1]


def summarize_calls(function, decoder, imports, entries):
    from lift_game import CheckedLifter, complete_eh_owner, lift_function_linear
    from lift_splitsecond import apply_host_adapter

    entries = set(entries)
    # Use the same decoder/table recovery that produced the control switch.
    switch_targets = {}
    for block in function.blocks.values():
        for ins in block.instructions:
            if getattr(ins, 'is_uncond_jump', False) and ins.get_branch_target() is None:
                targets = set(_bounded_table_targets(function, block, ins, decoder))
                if targets and targets <= function.blocks.keys() and targets <= getattr(function, 'jump_targets', set()):
                    switch_targets[ins.address] = targets
    function._x87_switch_targets = switch_targets
    roots = {ins.get_branch_target() for block in function.blocks.values()
             for ins in block.instructions if ins.is_call}
    sites = {}
    for block in function.blocks.values():
        for ins in block.instructions:
            if not ins.is_call or ins.get_branch_target() is not None:
                continue
            key = ('site', ins.address)
            sites[key] = CheckedZeroEffect()
            if len(ins.operands or ()) == 1:
                operand = ins.operands[0]
                if operand.type == X86_OP_MEM and not operand.mem.base and not operand.mem.index:
                    slot = operand.mem.disp & 0xffffffff
                    imported = imports.get(slot)
                    if imported:
                        dll, symbol = (str(x).lower() for x in imported)
                        if dll in _NONFLOAT_DLLS:
                            sites[key] = ImportEffect(slot, dll + '!' + str(imported[1]))
                        elif (dll.startswith(('msvcr', 'ucrtbase')) and symbol in _FLOAT_CRT):
                            sites[key] = FloatImportEffect(slot, dll + '!' + str(imported[1]))
    nodes = {}
    queue = list(roots)
    budget = 128
    while queue and len(nodes) < budget:
        target = queue.pop()
        if target in nodes:
            continue
        nodes[target] = None
        if target is None or target not in entries or target in _INTERCEPTS or target >= 0x10000000:
            continue
        if target in _KNOWN_VOID:
            nodes[target] = (set(), None)
            continue
        try:
            callee = decoder.disassemble_function(target, imports)
            complete_eh_owner(decoder, callee, imports)
            insns = sorted({i.address: i for b in callee.blocks.values() for i in b.instructions}.values(),
                           key=lambda ins: ins.address)
            deps = {ins.get_branch_target() for ins in insns if ins.is_call}
            if None in deps:
                continue
            body = lift_function_linear(CheckedLifter(iat_map=imports, lifted=entries,
                                                      precise_sbb=True, precise_carry=True),
                                        f'sub_{target:08X}', insns, set(callee.blocks), target,
                                        indirect_targets=callee.jump_targets, eh_resume=callee.eh_resume)
            if (re.search(r'\b(?:void_[A-Za-z0-9_]+|lift32_(?!(?:clear_c1|status|top|shadow_sign|fist_status|write|fscale|fnclex)\b)[A-Za-z0-9_]+|fp_(?!(?:push|push_i64|pop|xch|occupy|ld80|st80|round_cw)\b)[A-Za-z0-9_]+)\s*\(', body)
                    or any(s in body for s in ('RECOMP_ICALL(', 'RECOMP_ITAIL(', 'RECOMP_EH_'))):
                continue
            emitted = {int(x, 16) for x in re.findall(r'\bRECOMP_CALL\(sub_([0-9A-Fa-f]{8})\)', body)}
            if emitted != deps:
                continue
            tu = '#include "functions.h"\n' + body
            if apply_host_adapter({'name': 'splitsecond'}, 0, tu) != tu:
                continue
            nodes[target] = (deps, callee)
            queue.extend(d for d in deps if d not in nodes)
        except (Rejected, ValueError):
            continue

    # Greatest fixed point over (callee, entry-depth) pairs. Starting from all
    # depths and removing invalid pairs also rejects recursive paths that can
    # exceed eight slots or read slots the caller did not provide.
    masks = {target: frozenset(range(9)) for target, node in nodes.items() if node is not None}
    while True:
        updated = {}
        for target, old in masks.items():
            deps, callee = nodes[target]
            if not deps <= masks.keys():
                continue
            if callee is None:
                updated[target] = old
                continue
            accepted = set()
            for depth in old:
                try:
                    preserves_depth(callee, depth, masks)
                    accepted.add(depth)
                except Rejected:
                    pass
            if accepted:
                updated[target] = frozenset(accepted)
        if updated == masks:
            break
        masks = updated
    results = {target: ZeroEffect(allowed_depths=masks[target]) for target in roots if target in masks}
    # Float-returning leaf functions are independently provable without
    # assuming anything about the net effects of their own callees.
    for target in roots - results.keys():
        node = nodes.get(target)
        if node is None or node[0]:
            continue
        allowed = set()
        for depth in range(9):
            try:
                preserves_depth(node[1], depth, {}, expected_delta=1)
                allowed.add(depth)
            except Rejected:
                pass
        if allowed:
            results[target] = FloatEffect(allowed)
    # D5 authorizes a checked net-zero assumption for unproven direct guest
    # callees; lowering materializes and reloads values, tags and shadows.
    for target in roots - results.keys():
        if target is not None and target in entries and target < 0x10000000 and target not in _INTERCEPTS:
            results[target] = CheckedZeroEffect()
    results.update(sites)
    return results
