"""Conservative proof of a bogus catalog entry, shared by generator and audit."""
GARBAGE_OPS = frozenset(('int1', 'cli', 'sti', 'iretd', 'iret', 'iretw', 'hlt',
                         'aad', 'aam', 'ljmp', 'lcall', 'insb', 'insd', 'outsb', 'outsd'))


def bogus_reason(function, read=None):
    instructions = {i.address: i for b in function.blocks.values() for i in b.instructions}
    first = instructions.get(function.address)
    if first and first.mnemonic == 'int3':
        # A deliberate debugbreak;ret stub is real code and must keep its trap.
        if read and read(first.end_address, 1) in (b'\xc3', b'\xc2'):
            return None
        return 'entry starts in breakpoint padding'
    garbage = sorted({i.mnemonic for i in instructions.values()} & GARBAGE_OPS)
    if garbage:
        return 'non-user-mode/BCD decode: ' + ', '.join(garbage)
    return None
