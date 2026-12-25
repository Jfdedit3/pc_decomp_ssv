"""Exercise the native guest ABI on a simulated guest window on Windows."""
import ctypes
import os
from pathlib import Path
import random
import struct
import subprocess
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[1]
NDK = Path.home() / 'AppData/Local/Android/Sdk/ndk/30.0.16248370/toolchains/llvm/prebuilt/windows-x86_64/bin'
CLANG, LD = NDK / 'clang.exe', NDK / 'ld.lld.exe'
UCRT = Path(os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)')) / 'Windows Kits/10/Lib'
MSVC = Path(os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)')) / 'Microsoft Visual Studio/2022/BuildTools/VC/Tools/MSVC'
EXPORTS = ('ss_native_lib_dispatch', 'ss_native_test_mode', 'ss_native_crc32_portable',
           'ss_native_fold_byte', 'ss_native_adler123', 'ss_native_adler122',
           'ss_test_memory', 'g_eax', 'g_ecx', 'g_esp')


def build(directory):
    shim = directory / 'shim.c'
    shim.write_text('#include <stdint.h>\nuint8_t *ss_test_memory;\nuint32_t g_eax,g_ecx,g_esp;\n')
    obj, shimobj, dll = (directory / x for x in ('native.obj', 'shim.obj', 'native.dll'))
    common = [str(CLANG), '--target=x86_64-pc-windows-msvc', '-ffreestanding', '-O2', '-c']
    subprocess.run(common + ['-DSS_NATIVE_GUEST_TEST', str(ROOT / 'android/host/ss_native_lib.c'), '-o', str(obj)], check=True)
    subprocess.run(common + [str(shim), '-o', str(shimobj)], check=True)
    ucrt = sorted(UCRT.glob('*/ucrt/x64/ucrt.lib'))[-1]
    runtime = sorted(MSVC.glob('*/lib/x64/vcruntime.lib'))[-1]
    subprocess.run([str(LD), '-flavor', 'link', '/dll', '/noentry', '/nodefaultlib',
                    *('/export:' + x for x in EXPORTS), '/out:' + str(dll),
                    str(obj), str(shimobj), str(ucrt), str(runtime)], check=True)
    return ctypes.CDLL(str(dll))


def run(lib):
    memory = ctypes.create_string_buffer(0x1000000)
    ctypes.c_void_p.in_dll(lib, 'ss_test_memory').value = ctypes.addressof(memory)
    eax = ctypes.c_uint32.in_dll(lib, 'g_eax')
    ecx = ctypes.c_uint32.in_dll(lib, 'g_ecx')
    esp = ctypes.c_uint32.in_dll(lib, 'g_esp')
    dispatch = lib.ss_native_lib_dispatch
    callback_type = ctypes.CFUNCTYPE(None)
    dispatch.argtypes = [ctypes.c_uint32, callback_type]
    lib.ss_native_test_mode(1)
    unexpected = []

    @callback_type
    def lifted():
        unexpected.append(True)

    stack, src, dst, obj = 0x1000, 0x10001, 0x50001, 0x90001

    def put32(pos, value):
        struct.pack_into('<I', memory, pos, value & 0xffffffff)

    def get32(pos):
        return struct.unpack_from('<I', memory, pos)[0]

    def call(va, *args, this=0, initial=0x932776ab, pop=4):
        esp.value = stack
        eax.value, ecx.value = initial, this
        for i, v in enumerate(args): put32(stack + 4 + 4 * i, v)
        dispatch(va, lifted)
        assert not unexpected, f'unexpected fallback at {va:08x}'
        assert esp.value == stack + pop, f'stack at {va:08x}'
        return eax.value

    def raw(crc, data):
        return zlib.crc32(data, crc ^ 0xffffffff) ^ 0xffffffff

    def h31(data, fold):
        h = 0
        for x in data:
            if fold and 65 <= x <= 90: x += 32
            h = (h * 31 + (x if x < 128 else x - 256)) & 0xffffffff
        return h & 0x7fffffff

    rng = random.Random(13579)
    lengths = [0, 1, 7, 8, 9, 15, 16, 255, 5551, 5552, 5553, 65537, 131111]
    lengths += [rng.randrange(5000) for _ in range(90)]
    for n in lengths:
        data, seed = rng.randbytes(n), rng.getrandbits(32)
        memory[src:src+n] = data
        assert call(0x531770, src, n, 0, seed) == raw(seed, data)
        for va in (0x5e7730, 0x197770f):
            assert call(va, seed, src, n) == zlib.crc32(data, seed)
            assert call(va, seed, 0, n) == 0
        assert call(0x19774c2, n, this=src, initial=seed) == zlib.crc32(data, seed)
        for va in (0x5e5770, 0x19773a9):
            assert call(va, 1, src, n) == zlib.adler32(data, 1)
            assert call(va, 123, 0, 0) == 1
        put32(obj + 8, seed)
        assert call(0x670da0, src, n, this=obj, pop=12) == n
        assert get32(obj + 8) == raw(seed, data)
        text = data.replace(b'\0', b'\x01')
        memory[src:src+n+1] = text + b'\0'
        for va, pop in ((0x508680, 4), (0xacc0f0, 8)):
            assert call(va, src, pop=pop) == raw(0xffffffff, text)
        folded = bytes(x + 32 if 65 <= x <= 90 or 0xc0 <= x <= 0xd6 or 0xd8 <= x <= 0xde else x for x in text)
        assert call(0x5317c0, src, seed) == raw(seed, folded)
        for flag in (0, 1, 256, 257):
            assert call(0x530610, src, flag) == h31(text, flag & 255)
        put32(obj, src); put32(obj + 8, 0)
        expected = raw(0xdeafd00d, text)
        assert call(0x412620, this=obj) == expected and get32(obj + 8) == expected
        put32(obj + 8, 42)
        assert call(0x412620, this=obj, initial=77) == 77 and get32(obj + 8) == 42
        assert call(0xa37b20, src, this=obj, pop=8) == obj
        assert get32(obj) == raw(0xffffffff, text)
        memory[src:src+n+1] = text + b'\0'
        assert call(0x412520, src, 0, seed) == raw(seed, text)
        value = rng.getrandbits(32)
        step = value
        for _ in range(8): step = (step >> 1) ^ (0xedb88320 if step & 1 else 0)
        assert call(0x670e10, value) == step
    assert call(0x19773a9, 123, 0, 1) == 1
    for va in (0x7577b0, 0x758aa0, 0x153e120, 0x153ee50):
        for length, offset in ((0, 0), (1, 0), (31, 7), (31, -7), (65537, 13), (65537, -13)):
            original = rng.randbytes(length + 64)
            memory[dst:dst+len(original)] = original
            source, target = dst + 24, dst + 24 + offset
            expected = bytes(memory[source:source+length])
            assert call(va, target, source, length) == target
            assert bytes(memory[target:target+length]) == expected
    # Verify mode must call the oracle and leave its results authoritative.
    lib.ss_native_test_mode(2)
    memory[src:src+4] = b'AbC\0'
    esp.value, eax.value, ecx.value = stack, 123, 0
    put32(stack + 4, src); put32(stack + 8, 1)
    observed = []

    @callback_type
    def oracle():
        observed.append(True)
        eax.value = h31(b'AbC', 1)
        esp.value += 4

    dispatch(0x530610, oracle)
    assert observed == [True] and eax.value == h31(b'AbC', 1) and esp.value == stack + 4
    memory[dst:dst+9] = b'abcdefghi'
    put32(stack + 4, dst + 2); put32(stack + 8, dst); put32(stack + 12, 7)
    esp.value = stack

    @callback_type
    def copy_oracle():
        observed.append(True)
        memory[dst+2:dst+9] = bytes(memory[dst:dst+7])
        eax.value = dst + 2
        esp.value += 4

    dispatch(0x7577b0, copy_oracle)
    assert observed == [True, True] and bytes(memory[dst:dst+9]) == b'ababcdefg'
    # A sign-extended high-bit delimiter and 64-bit wrapping buffer fall back.
    lib.ss_native_test_mode(1)
    esp.value = stack
    put32(stack + 4, src); put32(stack + 8, 0xff); put32(stack + 12, 0)
    dispatch(0x412520, oracle)
    assert len(observed) == 3
    esp.value = stack
    put32(stack + 4, src); put32(stack + 8, 0); put32(stack + 12, 1); put32(stack + 16, 0)
    dispatch(0x531770, oracle)
    assert len(observed) == 4
    print(f'PASS: {len(lengths)} buffer sizes; all 19 guest entry adapters, checksums, hash and overlapping copies')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='ss-native-lib-') as tmp:
        library = build(Path(tmp))
        try:
            run(library)
        finally:
            ctypes.windll.kernel32.FreeLibrary(ctypes.c_void_p(library._handle))
