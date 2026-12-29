"""Original x86 rewind ring, extracted from the reviewer probes.

Adapted from reviewer emu_ring.py and emu_playback.py.
Requires unicorn and pefile plus the owner's local clean EXE. No game process
or recording is fetched. Only the two existing capacity patches are applied.
"""
from pathlib import Path
import struct
import pefile
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE
from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_ECX, UC_X86_REG_EIP, UC_X86_REG_ESP


class Ring:
    manager = 0x2000

    def __init__(self, path):
        pe = pefile.PE(str(path), fast_load=True)
        base = pe.OPTIONAL_HEADER.ImageBase
        self.mu = Uc(UC_ARCH_X86, UC_MODE_32)
        self.mu.mem_map(base, (pe.OPTIONAL_HEADER.SizeOfImage + 0xFFFF) & ~0xFFFF)
        for section in pe.sections:
            self.mu.mem_write(base + section.VirtualAddress, section.get_data()[:section.Misc_VirtualSize])
        self.mu.mem_map(0, 0x400000)
        self.mu.mem_map(0x30000000, 0x100000)
        self.heap = 0x100000
        self.mu.hook_add(UC_HOOK_CODE, self.allocate, begin=0x530450, end=0x530450)
        # Same checked constructor immediates as fps_hooks.RINGS, not new ring logic.
        for address, old, new in ((0x7BB92D, 0x870, 0x10E0), (0x7BB958, 180, 360)):
            actual = self.r32(address)
            if actual != old:
                raise AssertionError((hex(address), hex(actual), hex(old)))
            self.w32(address, new)
        self.reset()

    def r32(self, address):
        return struct.unpack('<I', self.mu.mem_read(address, 4))[0]

    def w32(self, address, value):
        self.mu.mem_write(address, struct.pack('<I', value))

    def allocate(self, mu, address, size, data):
        esp = mu.reg_read(UC_X86_REG_ESP)
        n = self.r32(esp + 4)
        mu.reg_write(UC_X86_REG_EAX, self.heap)
        self.heap += (n + 15) & ~15
        assert self.heap < 0x300000
        mu.reg_write(UC_X86_REG_EIP, self.r32(esp))
        mu.reg_write(UC_X86_REG_ESP, esp + 4)

    def call(self, address, *args):
        esp = 0x300F0000
        for arg in reversed(args):
            esp -= 4
            self.w32(esp, arg)
        esp -= 4
        self.w32(esp, 0x30000000)
        self.mu.reg_write(UC_X86_REG_ESP, esp)
        self.mu.reg_write(UC_X86_REG_ECX, self.manager)
        self.mu.emu_start(address, 0x30000000, count=100000)
        assert self.mu.reg_read(UC_X86_REG_EIP) == 0x30000000, 'ring execution budget exceeded'
        return self.mu.reg_read(UC_X86_REG_EAX)

    def reset(self):
        self.mu.mem_write(self.manager, bytes(0x200))
        self.heap = 0x100000
        self.call(0x7BB8F0)
        assert self.r32(self.manager + 0x120) == 360
        self.call(0x7BB8B0)


def run(path):
    ring = Ring(path)
    counts = []
    for i in range(5):
        if i == 3:
            ring.call(0x7BB8B0)
        ring.call(0x7BBF50, 1)
        counts.append(ring.r32(ring.manager + 0x128))
        ring.call(0x7BB8D0)
    assert counts == [1, 2, 3, 1, 2], counts
    for slow in (0, 1):
        for bad in (False, True):
            ring.reset()
            for i in range(60):
                ring.call(0x7BBF50, 1)
                ring.call(0x7BB8D0)
            ring.call(0x7BBEC0, 40)
            ring.call(0x7BB890, 1)
            ring.call(0x7BB8A0, slow)
            ended = None
            for i in range(401):
                n = ring.call(0x7BBF50, 2)
                if not ring.r32(ring.manager + 0x100):
                    ended = i
                    break
                for k in range(n):
                    ring.call(0x7BB8D0)
                    if bad:
                        at = ring.manager + 0x130
                        ring.w32(at, ring.r32(at) + 2 // n - 1)
            assert (ended == 40) if not bad else (ended is None), (slow, bad, ended)
    print('PASS: original x86 ring count at director 1,2,3,1,2; original playback ends; old consume adjustment hangs')


if __name__ == '__main__':
    import sys
    run(Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parents[1] / 'generated/input/SplitSecond.clean.exe')
