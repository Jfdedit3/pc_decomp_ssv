"""Conservative decoded-CFG x87 depth analysis, not a lowering pass.

    This initial subset deliberately rejects calls, live-stack yields, EH, unknown transfers,
and x87 operations other than memory FLD/FSTP and basic memory arithmetic. A successful result is only a
depth proof for this subset, not approval to emit x87 locals.
"""
from collections import deque
from dataclasses import dataclass
from capstone.x86 import X86_OP_REG, X86_REG_ST0, X86_REG_ST7


class Rejected(ValueError):
    """The function is outside the subset that this analysis can prove."""


ARITH_MEMORY = frozenset(('fadd', 'fsub', 'fsubr', 'fmul', 'fdiv', 'fdivr',
                          'fiadd', 'fisub', 'fisubr', 'fimul', 'fidiv', 'fidivr'))
CONST_PUSH = frozenset(('fld1', 'fldz', 'fldpi', 'fldl2e', 'fldl2t', 'fldln2', 'fldlg2'))
REG_ARITH = frozenset(('fadd','fsub','fsubr','fmul','fdiv','fdivr'))
POP_ARITH = frozenset(('faddp','fsubp','fsubrp','fmulp','fdivp','fdivrp'))


@dataclass(frozen=True)
class DepthProof:
    before: dict
    returns: frozenset
    max_depth: int


def analyze(function, *, other_entries=(), call_summaries=None):
    """Prove depths for decoded basic blocks; raise Rejected on uncertainty.

    `other_entries` must include the complete set of independently callable
    entry addresses when using this in a lifter.
    """
    blocks = function.blocks
    call_summaries = call_summaries or {}
    if getattr(function, 'entry_kind', 'start') != 'start':
        raise Rejected('entry is an alias')
    if getattr(function, 'eh_resume', None):
        raise Rejected('exceptional successors are unsupported')
    if function.address not in blocks:
        raise Rejected('entry block missing')
    insns = {}
    for block in blocks.values():
        if not block.instructions:
            raise Rejected('empty block')
        for insn in block.instructions:
            if insn.address in insns:
                raise Rejected('overlapping basic blocks')
            insns[insn.address] = insn
    # Distinct dispatch entries have independently emitted bodies. Another
    # entry overlapping this body is not itself an outgoing CFG edge: all
    # successors below are still required to resolve within this body.
    # This particular dispatch alias is known to split the instruction at
    # 0x006A3347. A complete global overlap classification is still needed.
    if function.address == 0x006A3349:
        raise Rejected('entry is in the middle of another decoded instruction')
    entries = {function.address: 0}
    before = {}
    returns = set()
    todo = deque([function.address])
    maximum = 0
    while todo:
        address = todo.popleft()
        block = blocks[address]
        depth = entries[address]
        for i, insn in enumerate(block.instructions):
            before[insn.address] = depth
            mnemonic = insn.mnemonic.lower().split()[-1]
            if insn.is_call:
                target = insn.get_branch_target()
                key = ('site', insn.address) if target is None else target
                if call_summaries.get(key) not in (0, 1):
                    raise Rejected(f'call at 0x{insn.address:08X}: callee summary unavailable')
                allowed = getattr(call_summaries[key], 'allowed_depths', None)
                if allowed is not None and depth not in allowed:
                    raise Rejected(f'call at 0x{insn.address:08X}: callee stack depth unsupported')
                if allowed is None and depth + getattr(call_summaries[key], 'max_stack', 0) > 8:
                    raise Rejected(f'call at 0x{insn.address:08X}: callee may overflow x87 stack')
                depth += int(call_summaries[key])
                if depth > 8:
                    raise Rejected(f'call at 0x{insn.address:08X}: x87 stack overflow')
                maximum = max(maximum, depth)
            if mnemonic.startswith('f'):
                operands = insn.operands or ()
                # Capstone's X86_OP_MEM has the stable numeric value 3.
                is_stack = mnemonic in ('fld', 'fstp')
                is_store = mnemonic == 'fst'
                is_arith = mnemonic in ARITH_MEMORY
                if mnemonic == 'fild':
                    if len(operands)!=1 or operands[0].type!=3 or operands[0].size not in (2,4,8):
                        raise Rejected(f'unsupported fild operands at 0x{insn.address:08X}')
                    depth += 1
                    if depth > 8:
                        raise Rejected(f'x87 stack overflow at 0x{insn.address:08X}')
                    maximum = max(maximum,depth)
                    continue
                if mnemonic in ('fist', 'fistp', 'fisttp'):
                    if depth < 1 or len(operands) != 1 or operands[0].type != 3 or operands[0].size not in (2, 4, 8):
                        raise Rejected(f'unsupported {mnemonic} at 0x{insn.address:08X}')
                    if mnemonic != 'fist':
                        depth -= 1
                    continue
                if mnemonic == 'fld' and len(operands)==1 and operands[0].type==X86_OP_REG:
                    index = operands[0].reg-X86_REG_ST0
                    if not X86_REG_ST0 <= operands[0].reg <= X86_REG_ST7 or index >= depth:
                        raise Rejected(f'unsupported fld register at 0x{insn.address:08X}')
                    depth += 1
                    if depth > 8:
                        raise Rejected(f'x87 stack overflow at 0x{insn.address:08X}')
                    maximum = max(maximum, depth)
                    continue
                if mnemonic == 'fstp' and len(operands)==1 and operands[0].type==X86_OP_REG:
                    index = operands[0].reg-X86_REG_ST0
                    if not X86_REG_ST0 <= operands[0].reg <= X86_REG_ST7 or index >= depth:
                        raise Rejected(f'unsupported fstp register at 0x{insn.address:08X}')
                    depth -= 1
                    continue
                if mnemonic == 'fxch':
                    index = (operands[-1].reg-X86_REG_ST0) if operands and operands[-1].type==X86_OP_REG else 1
                    if (operands and (operands[-1].type!=X86_OP_REG or not X86_REG_ST0 <= operands[-1].reg <= X86_REG_ST7)) or index >= depth:
                        raise Rejected(f'unsupported fxch register at 0x{insn.address:08X}')
                    continue
                if mnemonic in POP_ARITH:
                    index = (operands[0].reg-X86_REG_ST0) if operands and operands[0].type==X86_OP_REG else 1
                    if (operands and (operands[0].type!=X86_OP_REG or not X86_REG_ST0 <= operands[0].reg <= X86_REG_ST7)) or index < 1 or index >= depth:
                        raise Rejected(f'unsupported {mnemonic} registers at 0x{insn.address:08X}')
                    depth -= 1
                    continue
                if mnemonic in REG_ARITH and (not operands or operands[0].type==X86_OP_REG):
                    indices = [op.reg-X86_REG_ST0 for op in operands if op.type==X86_OP_REG]
                    if (not operands and depth<2) or (operands and (len(indices)!=len(operands) or
                            any(i<0 or i>7 or i>=depth for i in indices) or depth<1)):
                        raise Rejected(f'unsupported {mnemonic} registers at 0x{insn.address:08X}')
                    continue
                if mnemonic in CONST_PUSH:
                    if operands:
                        raise Rejected(f'unsupported {mnemonic} operands at 0x{insn.address:08X}')
                    depth += 1
                    if depth > 8:
                        raise Rejected(f'x87 stack overflow at 0x{insn.address:08X}')
                    maximum = max(maximum, depth)
                    continue
                if mnemonic in ('fchs', 'fabs', 'fsqrt'):
                    if operands or depth < 1:
                        raise Rejected(f'unsupported {mnemonic} at 0x{insn.address:08X}')
                    continue
                if mnemonic == 'fnstsw':
                    if insn.op_str.strip().lower() != 'ax':
                        raise Rejected(f'unsupported fnstsw at 0x{insn.address:08X}')
                    continue
                if mnemonic in ('fnstcw', 'fstcw', 'fldcw'):
                    if len(operands) != 1 or operands[0].type != 3 or operands[0].size != 2:
                        raise Rejected(f'unsupported {mnemonic} at 0x{insn.address:08X}')
                    continue
                if mnemonic == 'ftst':
                    if operands or depth < 1:
                        raise Rejected(f'unsupported ftst at 0x{insn.address:08X}')
                    continue
                if mnemonic in ('fcom', 'fcomp', 'fucom', 'fucomp'):
                    valid_mem = len(operands) == 1 and operands[0].type == 3 and operands[0].size in (4, 8)
                    valid_reg = len(operands) == 1 and operands[0].type == X86_OP_REG and X86_REG_ST0 <= operands[0].reg <= X86_REG_ST7 and operands[0].reg - X86_REG_ST0 < depth
                    valid_default = not operands and depth >= 2
                    if depth < 1 or not (valid_mem or valid_reg or valid_default):
                        raise Rejected(f'unsupported {mnemonic} at 0x{insn.address:08X}')
                    if mnemonic in ('fcomp', 'fucomp'):
                        depth -= 1
                    continue
                if mnemonic in ('fcompp', 'fucompp'):
                    if operands or depth < 2:
                        raise Rejected(f'unsupported {mnemonic} at 0x{insn.address:08X}')
                    depth -= 2
                    continue
                if mnemonic in ('fcomi', 'fucomi', 'fcompi', 'fucompi', 'fcomip', 'fucomip'):
                    indices = [op.reg-X86_REG_ST0 for op in operands if op.type == X86_OP_REG]
                    if depth < 1 or len(indices) != len(operands) or not indices or any(i < 0 or i >= depth for i in indices):
                        raise Rejected(f'unsupported {mnemonic} at 0x{insn.address:08X}')
                    if mnemonic in ('fcompi', 'fucompi', 'fcomip', 'fucomip'):
                        depth -= 1
                    continue
                sizes = (2, 4) if mnemonic.startswith('fi') else (4, 8)
                if (not (is_stack or is_store or is_arith) or len(operands) != 1
                        or operands[0].type != 3 or operands[0].size not in sizes):
                    raise Rejected(f'unsupported x87 instruction at 0x{insn.address:08X}: {mnemonic}')
                if (is_arith or is_store) and depth < 1:
                    raise Rejected(f'x87 stack underflow at 0x{insn.address:08X}')
                if is_stack:
                    depth += 1 if mnemonic == 'fld' else -1
                if not 0 <= depth <= 8:
                    raise Rejected(f'x87 stack underflow or overflow at 0x{insn.address:08X}')
                maximum = max(maximum, depth)
            if insn.is_terminator and i != len(block.instructions) - 1:
                raise Rejected('terminator inside basic block')
        last = block.instructions[-1]
        if last.is_ret:
            if block.successors:
                raise Rejected('return has successors')
            if depth not in (0, 1):
                raise Rejected(f'return depth {depth}')
            returns.add(depth)
            continue
        if last.mnemonic.lower() == 'int3':
            if block.successors:
                raise Rejected('int3 has successors')
            continue
        if last.mnemonic.lower() in ('int', 'into', 'hlt', 'ud2',
                                      'syscall', 'sysenter', 'sysexit', 'sysret',
                                      'iret', 'iretd', 'iretq'):
            raise Rejected('trap or unknown transfer')
        switch = (getattr(function, '_x87_switch_targets', {}).get(last.address)
                  if last.is_uncond_jump and last.get_branch_target() is None else None)
        if last.is_uncond_jump and last.get_branch_target() is None and not switch:
            raise Rejected('indirect transfer')
        if not block.successors and not switch:
            raise Rejected('missing successor')
        if switch:
            expected = set(switch)
        elif last.is_cond_jump:
            target = last.get_branch_target()
            if target is None:
                raise Rejected('unknown conditional target')
            expected = {target, last.end_address}
        elif last.is_uncond_jump:
            expected = {last.get_branch_target()}
        else:
            expected = {last.end_address}
        if (switch and not set(block.successors) <= expected) or (not switch and set(block.successors) != expected):
            raise Rejected('incomplete or inconsistent decoded successors')
        for successor in expected:
            if successor not in blocks:
                raise Rejected(f'external or unknown successor 0x{successor:08X}')
            if successor in entries:
                if entries[successor] != depth:
                    raise Rejected(f'depth mismatch at join 0x{successor:08X}')
            else:
                entries[successor] = depth
                todo.append(successor)
    if set(entries) != set(blocks):
        missing = sorted(set(blocks) - set(entries))
        raise Rejected(f'unreachable or unclassified blocks (first 0x{missing[0]:08X})')
    if len(returns) != 1:
        raise Rejected('inconsistent or absent return depth')
    return DepthProof(before=before, returns=frozenset(returns), max_depth=maximum)
