"""Run Prompt_PC layout and the generated guest's actual scroll arithmetic on a mock movie."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HOST = ROOT / 'android/host'


def fixture():
    ui = (HOST / 'ss_ui_touch.c').read_text(encoding='utf-8')
    pages = (HOST / 'ss_ui_settings.inc').read_text(encoding='utf-8')
    guest = (ROOT / 'generated/splitsecond/functions_0042.c').read_text(encoding='utf-8')

    def span(a, b):
        return guest[guest.index('L_004D' + a + ':'):guest.index('L_004D' + b + ':')]

    helpers = '\n'.join(line for line in ui.splitlines() if line.startswith((
        '#define P_LAYERS ', 'static uint32_t rd(', 'static float rf(',
        'static uint32_t movie_root(', 'static uint32_t prompt_layer(')))
    layout = pages[pages.index('static uint32_t prompt_bar('):pages.index('static void pg_prompts(')]
    return (TEST.replace('@HOST@', helpers + '\n' + layout)
            .replace('@INIT@', span('ACC7', 'ACF6'))
            .replace('@REST@', span('B830', 'B877'))
            .replace('@SCROLL@', span('B877', 'B91B')))


TEST = r'''
#include <stdint.h>
int _fltused;
#define memcpy __builtin_memcpy
#define isfinite __builtin_isfinite
enum { bar=0x10000, wrapper=0x11000, root=0x12000, field=0xd10840, GUEST_USER_TOP=0xe00000 };
static unsigned char ram[GUEST_USER_TOP];
#define ADDR(p) (ram+(p))
#define MEM8(p) (*ADDR(p))
#define MEM32(p) (*(uint32_t*)ADDR(p))
#define MEMF(p) (*(float*)ADDR(p))
static int writes, blocked;
static int void_vm_readable(unsigned p, unsigned n) { return p <= sizeof ram - n; }
static int void_vm_writable(unsigned p, unsigned n) { return !blocked && void_vm_readable(p, n); }
static void void_call_guest_this(unsigned addr, unsigned self, int n, const uint32_t *args) {
    if (addr != 0x4da260 || self != field || n != 1) __builtin_trap();
    MEM32(field+20) = *args;
    ++writes;
}
@HOST@

/* G42 uses 'bar' in 004DAC80 and 'bar+4' in 004DB700. Only the finite
   comparisons and the single _x setter in these blocks need emulation. */
typedef union { uint32_t u32[4]; uint64_t u64[2]; float f32[4]; } xmm_t;
static void init(void) {
    unsigned esi = bar;
    xmm_t _xmm[1];
    @INIT@
}
#define CMP_B(a,b) ((a)<(b))
#define CMP_EQ(a,b) ((a)==(b))
#define FK_NARROW(a,b) 0
#define FK_CMP 0
#define FK_EFLAGS 0
#define SSE_COMI(a,b) ((a)<(b) ? 1u : (a)==(b) ? 2u : 0u)
#define CC_BE 3u
#define CC_B 1u
#define recomp_cond(k,a,b,c) ((a)&(c))
#define fp_push(x) (top=(x))
#define fp_pop() top
#define PUSH32(p,x) ((p)-=4)
#define RECOMP_CALL(f) void_call_guest_this(0x4da260,ecx,1,&MEM32(esp))
#define RECOMP_FLAGS_IN()
static void tick(float seconds) {
    unsigned esi=bar+4, esp=0x20000, ecx=0, _flag_a, _flag_b, _flag_k, _cf;
    float top;
    xmm_t _xmm[3];
    _xmm[1].f32[0]=seconds;
    _xmm[2].f32[0]=0;
    if (MEM32(bar+0x3f8)==2) goto L_004DB877;
    if (MEM32(bar+0x3f8)==3) goto L_004DB8B0;
    @REST@
    @SCROLL@
L_004DB91B:
L_004DB92D:
    __builtin_trap();
L_004DB925:
L_004DB947:
    MEM32(field+20)=MEM32(bar+0x3e4);
L_004DB955:
    return;
}

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
int main(void) {
    MEM32(P_LAYERS)=0x13000;
    MEM32(0x13008)=0x14000;
    MEM32(0x14000)=bar+4;
    MEM32(bar+0x6c)=wrapper;
    MEM32(wrapper+4)=root;
    MEM32(root)=0xc41ca4;
    MEMF(0xbbaac0)=1150;
    MEMF(0xd10830)=70;
    MEMF(0xba0ecc)=1;
    MEMF(bar+0x378)=1;
    MEM32(bar+0x3ec)=1;
    MEMF(field+20)=-563.05f;
    MEMF(bar+0x3d4)=-563.05f;
    MEMF(bar+0x3d8)=500;
    MEM32(bar+0x3f8)=1;
    MEMF(bar+0x3e8)=1140;
    init();
    prompt_help_layout(); /* field belongs to another movie */
    CHECK(!writes && !MEM8(bar+0x3f0));
    MEM32(field+12)=root;
    blocked=1;
    prompt_help_layout();
    blocked=0;
    MEM8(bar+0x6da)=0;
    prompt_help_layout();
    MEM8(bar+0x6da)=1;
    MEMF(bar+0x3e0)=0;
    prompt_help_layout();
    MEMF(bar+0x3e0)=1150;
    MEMF(bar+0x3e8)=__builtin_nanf("");
    prompt_help_layout();
    MEMF(bar+0x3e8)=1140;
    MEM32(bar+0x3f8)=4;
    prompt_help_layout();
    CHECK(!writes && !MEM8(bar+0x3f0));

    const float widths[]={100,500,1045.95f,1046,1140,1300,400};
    for (unsigned i=0; i<sizeof widths/sizeof *widths; ++i) {
        float w=widths[i];
        MEM32(bar+0x3f8)=1;
        MEMF(bar+0x3f4)=0.25f;
        MEMF(bar+0x3e8)=w;
        MEM8(bar+0x3f0)=w>1150;
        MEMF(field+20)=MEMF(bar+0x3dc);
        prompt_help_layout();
        CHECK(MEMF(bar+0x3dc)==-545 && MEMF(field+20)==-545 && MEMF(bar+0x3e4)==-545);
        CHECK(MEMF(bar+0x3f4)==0.25f && MEMF(bar+0x3e8)==w);
        CHECK(MEMF(bar+0x3d4)==-563.05f && MEMF(bar+0x3d8)==500 && MEMF(bar+0x3e0)==1150);
        int before=writes;
        prompt_help_layout();
        CHECK(writes==before);
        tick(0);
        CHECK(MEMF(field+20)==-545 && MEM32(bar+0x3f8)==2);
        prompt_help_layout();
        tick(2);
        if (w<=1045.95f) {
            CHECK(MEM32(bar+0x3f8)==2);
            /* The clip and backing share the movie's affine transform. Test
               endpoint rounding at narrow, native and wide screen scales. */
            const int sizes[][2]={{1440,1080},{1920,1080},{2340,1080},{2424,1080}};
            for (int j=0;j<4;++j) {
                float width=sizes[j][0], ratio=(width/sizes[j][1])/(16.0f/9);
                float scale=width/1280/(ratio>1 ? ratio*ratio : 1);
                float offset=width/2-640*scale;
                float origin=665+MEMF(field+20);
                CHECK((int)(offset+origin*scale) > (int)(offset+112*scale));
                CHECK((int)(offset+(origin+w)*scale) < (int)(offset+1173.95f*scale));
            }
        } else {
            CHECK(MEM32(bar+0x3f8)==3);
            tick(0.5f);
            prompt_help_layout();
            CHECK(MEMF(field+20)==-580 && MEMF(bar+0x3e4)==-580);
            tick(20);
            CHECK(MEMF(field+20)==-545+1150);
        }
    }
    return 0;
}
'''


def main():
    source = fixture()
    with tempfile.TemporaryDirectory(prefix='ss-prompt-') as tmp:
        exe = Path(tmp) / 'prompt.exe'
        flags = ['-std=c11', '-O1', '-fno-strict-aliasing', '-x', 'c', '-']
        if os.name == 'nt':
            ndk = Path(os.environ['LOCALAPPDATA']) / 'Android/Sdk/ndk/30.0.16248370/toolchains/llvm/prebuilt/windows-x86_64/bin'
            subprocess.run([ndk / 'clang.exe', '--target=x86_64-pc-windows-msvc', '-ffreestanding',
                            *flags, '-c', '-o', 'prompt.obj'], cwd=tmp, input=source.encode(), check=True)
            subprocess.run([ndk / 'ld.lld.exe', '-flavor', 'link', '/subsystem:console', '/nodefaultlib',
                            '/entry:main', '/threads:1', '/out:prompt.exe', 'prompt.obj'], cwd=tmp, check=True)
        else:
            subprocess.run(['cc', *flags, '-o', exe], cwd=tmp, input=source.encode(), check=True)
        code = subprocess.run([exe], cwd=tmp).returncode
        if code:
            line = source.splitlines()[code-1] if 0 < code <= len(source.splitlines()) else 'fixture failed'
            raise SystemExit(f'{code} {line}')
    print('PASS Prompt_PC / G42 init, ownership, resting position, scroll threshold, motion and wrap')


if __name__ == '__main__':
    main()
