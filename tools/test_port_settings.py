"""Offline behavior checks for runtime cheats and selected-folder validation."""
import ctypes
import os
import re
from pathlib import Path
import struct
import subprocess
import tempfile

from port_settings_hooks import settings_hooks, PROGRESS_BUILDERS

ROOT = Path(__file__).resolve().parents[1]
BIN = Path(os.environ['LOCALAPPDATA']) / 'Android/Sdk/ndk/30.0.16248370/toolchains/llvm/prebuilt/windows-x86_64/bin'
JAVA = Path(os.environ.get('JAVA_HOME', 'C:/Portable/jdk-24.0.1')) / 'bin'


def run():
    with tempfile.TemporaryDirectory(prefix='port-settings-') as name:
        temp = Path(name)
        # Execute the production implementation without the game's VM or Android.
        text = (ROOT / 'android/host/port_cheats.c').read_text()
        header = r"""
#include <stdint.h>
static uint8_t test_vm[0x1000000];
struct recomp_cpu { uint32_t c_eax,c_ecx,c_edx,c_ebx,c_esp,c_ebp,c_esi,c_edi; };
static struct recomp_cpu test_cpu;
#define void_cpu() (&test_cpu)
#define g_ecx test_cpu.c_ecx
#define g_esp test_cpu.c_esp
#define MEM32(a) (*(uint32_t *)(test_vm + (uint32_t)(a)))
#define MEM8(a) test_vm[(uint32_t)(a)]
#define GUEST_USER_TOP 0x1000000u
static int void_vm_readable(uint32_t a, uint32_t n) { return a < GUEST_USER_TOP && n <= GUEST_USER_TOP-a; }
#define void_vm_writable void_vm_readable
void port_power_cheat_set_enabled(int);
float ss_fps_step_scale(void) { return 1.0f; }
"""
        text = text.replace('#include "host.h"', header)
        text = text.replace('#include "ss_online.h"', 'int ss_online_active(void);')
        text = text.replace('#include <string.h>', 'void *memcpy(void *, const void *, unsigned long long);')
        text = text.replace('_Thread_local', '')  # single-thread host harness; Android TLS is compiled separately
        text += r"""
static int lan, online, power;
int void_net_session_active(void) { return lan; }
int ss_online_active(void) { return online; }
void test_online(int v) { online = v; }
void port_power_cheat_set_enabled(int v) { power = v; }
void test_lan(int v) { lan = v; }
int test_power(void) { return power; }
void test_mode(int v) { MEM32(0xD584B8)=0x100; MEM32(0x100)=0xC2BF00; MEM32(0x108)=v; }
int _fltused;
void *memcpy(void *d, const void *s, unsigned long long n) { volatile unsigned char *a=d; const volatile unsigned char *b=s; for (unsigned long long i=0;i<n;++i) a[i]=b[i]; return d; }
#define eax test_cpu.c_eax
#define ecx test_cpu.c_ecx
#define edx test_cpu.c_edx
#define ebx test_cpu.c_ebx
#define esp test_cpu.c_esp
#define ebp test_cpu.c_ebp
#define esi test_cpu.c_esi
#define edi test_cpu.c_edi
#define RECOMP_REGS_LOCALS
#define RECOMP_REGS_OUT() ((void)0)
#define RECOMP_ENTER(a) ((void)0)
#define RECOMP_BACKEDGE() ((void)0)
#define RECOMP_FLAGS_OUT() ((void)0)
#define RECOMP_FLAGS_IN() ((void)0)
#define PUSH32(s,v) do { (s)-=4; MEM32(s)=(v); } while(0)
#define POP32_VAL(s) ((s)+=4, MEM32((s)-4))
#define RECOMP_CALL(f) do { PUSH32(esp,0); f(); } while(0)
#define FK_NONE 0
#define FK_TEST 1
#define FK_CMP 2
#define FK_ADD 3
#define FK_NARROW(a,b) (a)
#define LO8(a) ((a)&255)
#define CMP_B(a,b) ((uint32_t)(a)<(uint32_t)(b))
#define CMP_BE(a,b) ((uint32_t)(a)<=(uint32_t)(b))
#define CMP_A(a,b) ((uint32_t)(a)>(uint32_t)(b))
#define CMP_NE(a,b) ((a)!=(b))
#define CMP_G(a,b) ((int32_t)(a)>(int32_t)(b))
#define TEST_Z(a,b) (((a)&(b))==0)
void sub_00775E30(void); void sub_00775E40(void); void sub_00775E60(void);
"""
        # Execute the generated season update and its actual three callees.
        original = (ROOT / 'generated/splitsecond/functions_0208.c').read_text()
        for address in (0x774EA0, 0x775E30, 0x775E40, 0x775E60):
            body = re.search(r'^void sub_%08X\(void\) \{.*?(?=^void |\Z)' % address, original, re.M | re.S)[0]
            text += settings_hooks(body)
        stores = []
        for unit, pc in ((26, '0047AE82'), (27, '0047D39B'), (243, '0080E3AA')):
            generated = (ROOT / 'generated/splitsecond' / f'functions_{unit:04d}.c').read_text()
            patched = settings_hooks(generated)
            assert settings_hooks(patched) == patched
            stores.append(next(line.partition('/*')[0] for line in patched.splitlines()
                               if f'/* 0x{pc}:' in line))
        text += '''
int test_saved_stores(int locked, int episode) {
    ebp=0x10000; esi=0x10200; edi=0x10400;
    MEM8(ebp+0x138)=MEM8(esi+0x138)=locked;
    MEM32(edi+0x80)=(uint32_t)episode;
    MEM8(ebp+0x139)=MEM8(esi+0x139)=MEM8(edi+0x84)=0;
''' + '\n'.join(stores) + '''
    return MEM8(ebp+0x139) | MEM8(esi+0x139)<<1 | MEM8(edi+0x84)<<2;
}
'''
        text += r"""
void test_season_init(void) {
    MEM32(0x1034)=12; MEM32(0x1038)=0x2000;
    for (unsigned i=0;i<12;i++) {
        uint32_t ep=0x3000+i*0x200, event=0x7000+i*0x200;
        MEM32(0x2000+i*4)=ep; MEM32(ep+0x80)=i ? 0xFFFFFFFFu : 0;
        MEM32(ep+4)=1; MEM32(ep+8)=0x6000+i*4;
        MEM32(0x6000+i*4)=event; MEM32(event+0xF0)=0xFFFFFFFFu;
    }
}
void test_season_update(int winner) {
    if (winner>=0) MEM32(0x7000+winner*0x200+0xF0)=0;
    ecx=0x1000; esp=0xF000; PUSH32(esp,0); sub_00774EA0();
}
int test_season_order(unsigned i) { return MEM32(0x3000+i*0x200+0x80); }
"""
        source = temp / 'cheats.c'; source.write_text(text)
        subprocess.run([str(BIN / 'clang.exe'), '--target=x86_64-pc-windows-msvc', '-ffreestanding', '-O2', '-c', str(source), '-o', str(temp / 'cheats.obj')], check=True)
        exports = ['ss_port_cheats_set', 'ss_port_qa_value', 'ss_port_progress_begin', 'ss_port_progress_end', 'test_lan', 'test_online', 'test_power', 'test_mode', 'test_season_init', 'test_season_update', 'test_season_order', 'test_saved_stores']
        subprocess.run([str(BIN / 'ld.lld.exe'), '-flavor', 'link', '/dll', '/noentry', '/nodefaultlib',
                        *('/export:' + key for key in exports), '/out:' + str(temp / 'cheats.dll'), str(temp / 'cheats.obj')], check=True)
        lib = ctypes.CDLL(str(temp / 'cheats.dll'))
        lib.ss_port_qa_value.restype = ctypes.c_uint32
        def speed(key):
            return struct.unpack('f', struct.pack('I', lib.ss_port_qa_value(key)))[0]
        assert [lib.ss_port_qa_value(k) for k in (1, 2, 5, 6)] == [0, 0, 0, 0]
        for percent in (25, 50, 100, 160, -9):
            expected = percent if percent > 0 else 100
            lib.ss_port_cheats_set(1, percent, 1, 1)
            assert lib.test_power() == 1
            assert lib.ss_port_qa_value(6) == 1
            assert lib.ss_port_qa_value(0) == 0
            lib.ss_port_progress_begin(); lib.ss_port_progress_begin()
            assert lib.ss_port_qa_value(6) == 0
            lib.ss_port_progress_end()
            assert lib.ss_port_qa_value(6) == 0
            lib.ss_port_progress_end()
            assert lib.ss_port_qa_value(6) == 1
            assert abs(speed(3) - expected / 100) < 1e-6
            assert lib.ss_port_qa_value(1) == (expected < 100)
            assert lib.ss_port_qa_value(2) == (expected > 100)
            assert lib.ss_port_qa_value(5) == 1
            lib.test_online(1)
            assert [lib.ss_port_qa_value(k) for k in (1, 2, 5, 6)] == [0, 0, 0, 0]
            assert speed(3) == speed(4) == 1
            lib.test_online(0)
            assert abs(speed(4) - expected / 100) < 1e-6
            lib.test_lan(1)
            assert [lib.ss_port_qa_value(k) for k in (1, 2, 5, 6)] == [0, 0, 0, 0]
            assert speed(3) == speed(4) == 1
            lib.test_lan(0)
            assert abs(speed(4) - expected / 100) < 1e-6
        lib.ss_port_cheats_set(1, 25, 1, 1)
        for mode in range(7):
            lib.test_mode(mode)
            assert lib.ss_port_qa_value(6) == (mode < 2)
        lib.test_mode(1)
        for cheat in (0, 1):
            lib.ss_port_cheats_set(0, 100, 0, cheat)
            assert lib.test_saved_stores(1, -1) == 0
            assert lib.test_saved_stores(0, -1) == 3
            assert lib.test_saved_stores(1, 0) == 4
            assert lib.test_saved_stores(0, 3) == 7
        lib.ss_port_cheats_set(0, 100, 0, 0)
        # Reviewer's season scenarios, including two finals and an originally locked final.
        for wins in ([0, 1, 2], [0, -1, 1], [0, 1, -1, -1], [4, -1, 0, -1]):
            snapshots = []
            for cheat in (0, 1):
                lib.test_season_init()
                states = []
                for i, win in enumerate(wins):
                    lib.ss_port_cheats_set(0, 100, 0, cheat if i < 2 else 0)
                    lib.test_season_update(win)
                    states.append([lib.test_season_order(k) for k in range(12)])
                snapshots.append(states)
            assert snapshots[0] == snapshots[1], (wins, snapshots)
        lib.ss_port_cheats_set(0, 100, 0, 0)
        assert lib.test_power() == lib.ss_port_qa_value(5) == lib.ss_port_qa_value(6) == 0
        # Do not keep the DLL mapped when TemporaryDirectory removes its files.
        import _ctypes
        _ctypes.FreeLibrary(lib._handle)
        samples = [ROOT / 'generated/splitsecond' / f'functions_{n:04d}.c' for n in (25, 26, 28, 29, 35, 55, 208, 209, 263)]
        for sample in samples:
            original = sample.read_bytes()
            patched = settings_hooks(original)
            assert b'extern uint32_t ss_port_qa_value(int);' in patched
            assert b'ss_port_qa_value(' in patched
            assert settings_hooks(patched) == patched
        season = settings_hooks((ROOT / "generated/splitsecond/functions_0208.c").read_bytes())
        assert season.count(b"ss_port_progress_begin();") == 4
        model = settings_hooks((ROOT / "generated/splitsecond/functions_0209.c").read_bytes())
        assert model.count(b"ss_port_qa_value(0)") == 2
        assert model.count(b"ss_port_progress_begin();") == 5
        lifted = settings_hooks((ROOT / "generated/splitsecond/functions_0209.c").read_bytes(), scopes=False)
        assert b"ss_port_progress_begin();" not in lifted
        assert settings_hooks(lifted).count(b"ss_port_progress_begin();") == 5
        store = b'MEM8(0xD64498) = (uint8_t)(LO8(eax));\n'
        assert settings_hooks(store) == store
        sources = [ROOT / ('android/app/src/org/splitsecond/port/' + name + '.java') for name in ('GameFolders', 'GameLanguage', 'PortText')] + [ROOT / 'android/app/GameFoldersCheck.java']
        subprocess.run([str(JAVA / 'javac.exe'), '-encoding', 'UTF-8', '-d', str(temp), *map(str, sources)], check=True)
        subprocess.run([str(JAVA / 'java.exe'), '-cp', str(temp), 'org.splitsecond.port.GameFoldersCheck', str(temp)], check=True)
        print('PASS: native cheat defaults, speed choices, live changes, LAN/online suppression/restoration, hook stores/idempotence')


if __name__ == '__main__':
    run()
