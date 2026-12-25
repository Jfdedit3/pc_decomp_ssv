"""Standalone simulated-guest tests for the phase-2 inflate bridge."""
import ctypes
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[1]
BIN = Path.home() / 'AppData/Local/Android/Sdk/ndk/30.0.16248370/toolchains/llvm/prebuilt/windows-x86_64/bin'
PF = Path(os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)'))
GIT_BIN = Path(os.environ.get('GIT_BIN', 'C:/Program Files/Git/ucrt64/bin'))
HEADER = r'''
#include <stdint.h>
#include <stddef.h>
typedef unsigned char Bytef;
typedef uint32_t uInt;
typedef uint32_t uLong;
typedef struct z_stream_s {
 Bytef *next_in; uInt avail_in; uLong total_in;
 Bytef *next_out; uInt avail_out; uLong total_out;
 char *msg; void *state;
 void *zalloc; void *zfree; void *opaque;
 int data_type; uLong adler; uLong reserved;
} z_stream;
#define Z_NULL 0
#define Z_OK 0
#define Z_STREAM_END 1
#define Z_BUF_ERROR (-5)
__declspec(dllimport) int inflateInit2_(z_stream *, int, const char *, int);
__declspec(dllimport) const char *zlibVersion(void);
__declspec(dllimport) int inflate(z_stream *, int);
__declspec(dllimport) int inflateReset(z_stream *);
__declspec(dllimport) int inflateEnd(z_stream *);
#define inflateInit2(s,b) inflateInit2_(s,b,zlibVersion(),sizeof(z_stream))
extern uint8_t *ss_test_memory;
extern uint32_t g_eax, g_esp;
#define GPTR(a) ((void *)(ss_test_memory+(uint32_t)(a)))
#define MEM32(a) (*(uint32_t *)GPTR(a))
#define ARG(i) MEM32(g_esp+4u+4u*(i))
extern void *malloc(size_t); extern void *realloc(void *,size_t); extern void free(void *);
extern void *memcpy(void *,const void *,size_t); extern void *memmove(void *,const void *,size_t);
extern void *memset(void *,int,size_t); extern int memcmp(const void *,const void *,size_t);
extern int strcmp(const char *,const char *);
extern size_t strlen(const char *);
extern uint32_t void_galloc(uint32_t);
static int void_vm_readable(uint32_t p, uint32_t n) {return p < 0x400000 && n <= 0x400000-p;}
typedef int pthread_mutex_t;
#define PTHREAD_MUTEX_INITIALIZER 0
static int pthread_mutex_lock(pthread_mutex_t *p) {(void)p;return 0;}
static int pthread_mutex_unlock(pthread_mutex_t *p) {(void)p;return 0;}
extern void void_log(const char *, ...);
'''
SHIM = r'''
#include <stdint.h>
uint8_t *ss_test_memory;
uint32_t g_eax, g_esp, mismatch_count;
uint32_t void_galloc(uint32_t n) {static uint32_t next=0x300000;uint32_t p=next;next+=(n+7)&~7u;return p;}
void void_log(const char *s, ...) {
 const char *p=s; const char *m="MISMATCH";
 for (;*p;p++) {const char *a=p,*b=m;while (*a && *b && *a==*b) {a++;b++;} if (!*b) {mismatch_count++;return;}}
}
'''


def build(d):
    (d / 'ss_native_inflate_test.h').write_text(HEADER)
    (d / 'shim.c').write_text(SHIM)
    (d / 'zlib.def').write_text('LIBRARY zlib1.dll\nEXPORTS\ninflate\ninflateInit2_\ninflateReset\ninflateEnd\nzlibVersion\n')
    subprocess.run([str(BIN / 'llvm-dlltool.exe'), '-m', 'i386:x86-64', '-d', str(d/'zlib.def'), '-l', str(d/'zlib.lib')], check=True)
    common = [str(BIN/'clang.exe'), '--target=x86_64-pc-windows-msvc', '-ffreestanding', '-O2', '-I'+str(d), '-c']
    subprocess.run(common + ['-DSS_NATIVE_INFLATE_TEST', str(ROOT/'android/host/ss_native_inflate.c'), '-o', str(d/'inflate.obj')], check=True)
    subprocess.run(common + [str(d/'shim.c'), '-o', str(d/'shim.obj')], check=True)
    ucrt = sorted((PF/'Windows Kits/10/Lib').glob('*/ucrt/x64/ucrt.lib'))[-1]
    runtime = sorted((PF/'Microsoft Visual Studio/2022/BuildTools/VC/Tools/MSVC').glob('*/lib/x64/vcruntime.lib'))[-1]
    subprocess.run([str(BIN/'ld.lld.exe'), '-flavor', 'link', '/dll', '/noentry', '/nodefaultlib',
                    *('/export:'+x for x in ('ss_native_inflate_dispatch','ss_test_memory','g_eax','g_esp','mismatch_count')),
                    '/out:'+str(d/'inflate.dll'), str(d/'inflate.obj'), str(d/'shim.obj'), str(d/'zlib.lib'), str(ucrt), str(runtime)], check=True)
    return ctypes.CDLL(str(d/'inflate.dll'))


def run(lib):
    mem = ctypes.create_string_buffer(4*1024*1024)
    ctypes.c_void_p.in_dll(lib, 'ss_test_memory').value = ctypes.addressof(mem)
    eax = ctypes.c_uint32.in_dll(lib, 'g_eax'); esp = ctypes.c_uint32.in_dll(lib, 'g_esp')
    mismatch = ctypes.c_uint32.in_dll(lib, 'mismatch_count')
    callback = ctypes.CFUNCTYPE(None)
    dispatch = lib.ss_native_inflate_dispatch
    dispatch.argtypes = [ctypes.c_uint32, callback, ctypes.c_int]
    stream, stack, input_base, output_base = 0x1000, 0x2000, 0x10000, 0x100000

    def put(addr, v): struct.pack_into('<I', mem, addr, v & 0xffffffff)
    def get(addr): return struct.unpack_from('<I', mem, addr)[0]
    def invoke(va, cb, mode, *args):
        esp.value = stack
        for i, v in enumerate(args): put(stack+4+4*i, v)
        dispatch(va, cb, mode)
        assert esp.value == stack+4
        return ctypes.c_int32(eax.value).value

    @callback
    def reset_lifted(): eax.value = 0; esp.value += 4
    state_id = [0x5000]
    calls = []
    @callback
    def init_lifted():
        put(stream+28, state_id[0]); eax.value = 0
        # A nested guest reset must not reset an older stream at this address.
        old = esp.value
        put(stack+4,stream)
        dispatch(reset_va, reset_lifted, current_mode[0])
        esp.value = old + 4
        calls.append('init')
    @callback
    def end_lifted(): put(stream+28, 0); eax.value = 0; esp.value += 4
    @callback
    def forbidden(): raise AssertionError('unexpected lifted inflate')

    payload = (bytes(range(256))*430) + b'native-stream-test'
    cases = 0
    current_mode = [1]
    for version in (123, 122):
        init_va, reset_va, inflate_va, end_va = ((0x5de380,0x5de320,0x5de560,0x5dfb60) if version == 123 else
                                                  (0x197591e,0x19758d0,0x1975ad5,0x1976bf9))
        for bits, encoder_bits in ((-15,-15), (15,15), (31,31), (47,15), (47,31)):
            compressor = zlib.compressobj(6, zlib.DEFLATED, encoder_bits)
            encoded = compressor.compress(payload) + compressor.flush()
            for output_size, flush in ((1,0), (127,2), (65536,4), (65536,0), (127,4)):
                mem[stream:stream+56] = bytes(56)
                assert invoke(init_va, init_lifted, 1, stream, bits & 0xffffffff, 0, 56) == 0
                cursor, got, rc = 0, bytearray(), 0
                while rc != 1:
                    size = min(23, len(encoded)-cursor)
                    mem[input_base:input_base+size] = encoded[cursor:cursor+size]
                    put(stream, input_base); put(stream+4, size)
                    while True:
                        put(stream+12,output_base); put(stream+16,output_size)
                        rc = invoke(inflate_va, forbidden, 1, stream, flush)
                        produced = output_size - get(stream+16)
                        got += mem[output_base:output_base+produced]
                        assert rc in (0, 1, -5), (version,bits,rc)
                        if rc == 1 or get(stream+4) == 0: break
                    cursor += size - get(stream+4)
                    assert cursor <= len(encoded) and (size or rc == 1), (cursor,len(encoded),rc)
                assert bytes(got) == payload and get(stream+8) == len(encoded) and get(stream+20) == len(payload)
                assert invoke(end_va,end_lifted,1,stream) == 0
                cases += 1
        # Reinitializing an abandoned stack stream must replace the old native state.
        assert invoke(init_va,init_lifted,1,stream,15,0,56) == 0
        assert invoke(init_va,init_lifted,1,stream,15,0,56) == 0
        mem[input_base:input_base+2] = b'\x78\x00'
        put(stream,input_base); put(stream+4,2); put(stream+12,output_base); put(stream+16,16)
        assert invoke(inflate_va,forbidden,1,stream,0) == -3
        assert get(stream+24) == (0xd21c04 if version == 123 else 0x1c9eb80)
        assert invoke(end_va,end_lifted,1,stream) == 0
        # A standalone reset rewinds both the guest and native stream.
        encoded = zlib.compress(payload)
        assert invoke(init_va,init_lifted,1,stream,15,0,56) == 0
        mem[input_base:input_base+len(encoded)] = encoded
        put(stream,input_base); put(stream+4,len(encoded)); put(stream+12,output_base); put(stream+16,31)
        assert invoke(inflate_va,forbidden,1,stream,0) == 0

        @callback
        def real_reset():
            put(stream+8,0); put(stream+20,0); put(stream+24,0)
            eax.value = 0; esp.value += 4

        assert invoke(reset_va,real_reset,1,stream) == 0
        put(stream,input_base); put(stream+4,len(encoded)); put(stream+12,output_base); put(stream+16,len(payload))
        assert invoke(inflate_va,forbidden,1,stream,0) == 1
        assert bytes(mem[output_base:output_base+len(payload)]) == payload
        assert invoke(end_va,end_lifted,1,stream) == 0
    # Shadow mode uses the lifted output as authoritative and compares a
    # cumulative stream even if the native decompressor runs ahead.
    current_mode[0] = 2
    init_va, reset_va, inflate_va, end_va = 0x5de380, 0x5de320, 0x5de560, 0x5dfb60
    for bits in (-15, 15, 31):
        compressor = zlib.compressobj(6, zlib.DEFLATED, bits)
        encoded = compressor.compress(payload) + compressor.flush()
        decoder = zlib.decompressobj(bits)
        mem[stream:stream+56] = bytes(56)
        assert invoke(init_va,init_lifted,2,stream,bits & 0xffffffff,0,56) == 0
        cursor = 0; got = bytearray()

        @callback
        def oracle():
            available, addr = get(stream+4), get(stream)
            capacity, dest = get(stream+16), get(stream+12)
            chunk = bytes(mem[addr:addr+available])
            result = decoder.decompress(chunk, capacity)
            used = available - len(decoder.unconsumed_tail) - len(decoder.unused_data)
            mem[dest:dest+len(result)] = result
            put(stream,addr+used); put(stream+4,available-used)
            put(stream+12,dest+len(result)); put(stream+16,capacity-len(result))
            eax.value = 1 if decoder.eof else 0; esp.value += 4

        rc = 0
        while rc != 1:
            size = min(23, len(encoded)-cursor)
            mem[input_base:input_base+size] = encoded[cursor:cursor+size]
            put(stream,input_base); put(stream+4,size)
            while True:
                put(stream+12,output_base); put(stream+16,127)
                rc = invoke(inflate_va,oracle,2,stream,0)
                got += mem[output_base:output_base+127-get(stream+16)]
                if rc == 1 or get(stream+4) == 0: break
            cursor += size-get(stream+4)
            assert size or rc == 1
        assert bytes(got) == payload and mismatch.value == 0, (bits,mismatch.value)
        assert invoke(end_va,end_lifted,2,stream) == 0
    mem[stream:stream+56] = bytes(56)
    assert invoke(init_va,init_lifted,2,stream,15,0,56) == 0
    encoded = zlib.compress(b'abc')
    mem[input_base:input_base+len(encoded)] = encoded
    put(stream,input_base); put(stream+4,len(encoded)); put(stream+12,output_base); put(stream+16,3)

    @callback
    def bad_oracle():
        mem[output_base:output_base+3] = b'abd'
        put(stream,input_base+len(encoded)); put(stream+4,0)
        put(stream+12,output_base+3); put(stream+16,0)
        eax.value = 1; esp.value += 4

    assert invoke(inflate_va,bad_oracle,2,stream,0) == 1
    assert mismatch.value == 1
    put(stream,input_base); put(stream+4,len(encoded)); put(stream+12,output_base); put(stream+16,3)
    assert invoke(inflate_va,bad_oracle,2,stream,0) == 1
    assert mismatch.value == 1
    assert invoke(end_va,end_lifted,2,stream) == 0
    print(f'PASS: {cases} raw/zlib/gzip cases, flush modes, nested reset, reinit, errors and shadow mode')


if __name__ == '__main__':
    with os.add_dll_directory(str(GIT_BIN)), tempfile.TemporaryDirectory(prefix='ss-native-inflate-') as name:
        library = build(Path(name))
        try: run(library)
        finally: ctypes.windll.kernel32.FreeLibrary(ctypes.c_void_p(library._handle))
