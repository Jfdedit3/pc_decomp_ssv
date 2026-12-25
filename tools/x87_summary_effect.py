"""Conservative x87 stack effects for a callee at an actual entry depth.

This analysis describes the existing control lifter, independently of the
smaller set of instructions accepted by locals lowering. Unknown x87 state
operations, indirect transfers and unknown callees are rejected.
"""
from collections import deque
from capstone.x86 import X86_OP_MEM, X86_OP_REG, X86_REG_ST0, X86_REG_ST7
from x87_locals_analysis import Rejected

PUSH_CONSTANTS = frozenset('fld1 fldz fldpi fldl2e fldl2t fldln2 fldlg2'.split())
ARITH = frozenset('fadd fsub fsubr fmul fdiv fdivr fiadd fisub fisubr fimul fidiv fidivr'.split())
ARITH_POP = frozenset('faddp fsubp fsubrp fmulp fdivp fdivrp'.split())
UNARY = frozenset('fchs fabs fsqrt frndint f2xm1 fsin fcos ftst'.split())
NO_STACK = frozenset('fnstcw fstcw fldcw fnstsw fstsw fnclex fclex fnop'.split())
COMPARE = frozenset('fcom fcomp fucom fucomp ficom ficomp fcompp fucompp fcomi fucomi fcompi fucompi fcomip fucomip'.split())
COMPARE_POP1 = frozenset('fcomp fucomp ficomp fcompi fucompi fcomip fucomip'.split())
COMPARE_POP2 = frozenset(('fcompp', 'fucompp'))
STORES = frozenset(('fst', 'fstp', 'fist', 'fistp', 'fisttp', 'fbstp', 'fstpnce'))


def _x87_depth(ins, depth):
    m = ins.mnemonic.lower().split()[-1]
    operands = ins.operands or ()
    regs = [o.reg-X86_REG_ST0 for o in operands if o.type == X86_OP_REG
            and X86_REG_ST0 <= o.reg <= X86_REG_ST7]
    if any(i >= depth for i in regs):
        raise Rejected(f'dead x87 register at 0x{ins.address:08X}')
    if m in NO_STACK:
        return depth
    if m in PUSH_CONSTANTS:
        result = depth + 1
    elif m in ('fld', 'fild', 'fbld'):
        if len(operands) != 1 or operands[0].type not in (X86_OP_MEM, X86_OP_REG):
            raise Rejected(f'unsupported {m} operands')
        if m != 'fld' and operands[0].type != X86_OP_MEM:
            raise Rejected(f'unsupported {m} register')
        if operands[0].type == X86_OP_REG and not regs:
            raise Rejected(f'unsupported {m} register')
        result = depth + 1
    elif m in STORES:
        if depth < 1 or len(operands) != 1 or operands[0].type not in (X86_OP_MEM, X86_OP_REG):
            raise Rejected(f'unsupported {m} operands')
        if operands[0].type == X86_OP_REG and (not regs or m not in ('fstp', 'fstpnce')):
            raise Rejected(f'unsupported {m} register')
        result = depth - (m in ('fstp', 'fstpnce', 'fistp', 'fisttp', 'fbstp'))
    elif m in ARITH_POP:
        if depth < 2 or (regs and regs[0] == 0):
            raise Rejected(f'unsupported {m} stack')
        result = depth - 1
    elif m in ARITH or m in UNARY or m.startswith('fcmov'):
        if depth < 1:
            raise Rejected(f'unsupported {m} stack')
        result = depth
    elif m == 'fxch':
        if depth < (1 if regs else 2):
            raise Rejected('unsupported fxch stack')
        result = depth
    elif m in COMPARE:
        need = 2 if m in COMPARE_POP2 or (not operands and m in ('fcom', 'fcomp', 'fucom', 'fucomp')) else 1
        if depth < need:
            raise Rejected(f'unsupported {m} stack')
        result = depth - (2 if m in COMPARE_POP2 else 1 if m in COMPARE_POP1 else 0)
    elif m in ('fscale', 'fprem', 'fprem1', 'fpatan', 'fyl2x', 'fyl2xp1'):
        if depth < 2:
            raise Rejected(f'unsupported {m} stack')
        result = depth - (m in ('fpatan', 'fyl2x', 'fyl2xp1'))
    elif m == 'fptan':
        if depth < 1:
            raise Rejected('unsupported fptan stack')
        result = depth + 1
    else:
        raise Rejected(f'unknown x87 effect {m} at 0x{ins.address:08X}')
    if not 0 <= result <= 8:
        raise Rejected(f'x87 stack bounds at 0x{ins.address:08X}')
    return result


def preserves_depth(function, entry_depth, summaries, expected_delta=0):
    """Prove all decoded paths return with a fixed requested depth change."""
    blocks = function.blocks
    if getattr(function, 'entry_kind', 'start') != 'start' or getattr(function, 'eh_resume', None):
        raise Rejected('unsupported entry or EH')
    if function.address not in blocks:
        raise Rejected('entry block missing')
    if function.address == 0x006A3349:
        raise Rejected('entry is in the middle of another decoded instruction')
    seen = set()
    for block in blocks.values():
        for ins in block.instructions:
            if ins.address in seen:
                raise Rejected('overlapping basic blocks')
            seen.add(ins.address)
    entries = {function.address: entry_depth}
    todo = deque([function.address])
    returns = 0
    while todo:
        address = todo.popleft()
        block = blocks[address]
        if not block.instructions:
            raise Rejected('empty block')
        depth = entries[address]
        for n, ins in enumerate(block.instructions):
            if ins.is_call:
                target = ins.get_branch_target()
                allowed = summaries.get(target)
                if allowed is None or depth not in allowed:
                    raise Rejected('unknown or overflowing callee')
            mnemonic = ins.mnemonic.lower().split()[-1]
            if mnemonic.startswith('f'):
                depth = _x87_depth(ins, depth)
            if ins.is_terminator and n != len(block.instructions)-1:
                raise Rejected('terminator within block')
        last = block.instructions[-1]
        if last.is_ret:
            if block.successors or depth != entry_depth + expected_delta:
                raise Rejected('different return depth')
            returns += 1
            continue
        if last.mnemonic.lower() in ('int', 'int3', 'into', 'hlt', 'ud2', 'syscall', 'sysenter', 'sysexit', 'sysret', 'iret', 'iretd', 'iretq'):
            raise Rejected('trap or unknown transfer')
        target = last.get_branch_target() if last.is_jump else None
        if last.is_uncond_jump and target is None:
            raise Rejected('indirect transfer')
        if last.is_cond_jump:
            expected = {target, last.end_address}
        elif last.is_uncond_jump:
            expected = {target}
        else:
            expected = {last.end_address}
        if None in expected or set(block.successors) != expected:
            raise Rejected('incomplete CFG')
        for succ in expected:
            if succ not in blocks:
                raise Rejected('external successor')
            if succ in entries:
                if entries[succ] != depth:
                    raise Rejected('depth mismatch at join')
            else:
                entries[succ] = depth
                todo.append(succ)
    if not returns or set(entries) != set(blocks):
        raise Rejected('unreachable block or absent return')
    return True
