"""Exercise the production JNI scene query against a synthetic guest memory map."""
import ctypes
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[2]
OUT = Path(os.environ.get('SS_TEST_OUT_DIR', str(ROOT / '.relay-scratch/g12/touch-scene-unit')))
OUT.mkdir(parents=True, exist_ok=True)
source = (ROOT / 'android/host/android_main.c').read_text(encoding='utf-8')
query = source[source.index('static uint32_t ss_ui_u32('):source.index('JNIEXPORT jint JNICALL Java_org_splitsecond_port_GameActivity_nativeUiScene(')]
editor = source[source.index('static int ss_text_editor_guest(void)'):source.index('JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeTextEditorClose(')]
(OUT / 'scene.c').write_text(r'''
typedef unsigned int uint32_t;
typedef int jint;
typedef int jboolean;
#define JNI_FALSE 0
#define JNI_TRUE 1
typedef void JNIEnv;
typedef void *jclass;
#define UINT32_MAX 0xffffffffu
#define JNIEXPORT
#define JNICALL
#define __ATOMIC_ACQUIRE 2
#define __ATOMIC_RELEASE 3
#define memory_order_acquire __ATOMIC_ACQUIRE
#define memory_order_release __ATOMIC_RELEASE
#define atomic_load_explicit(object, order) __c11_atomic_load((object), (order))
#define atomic_store_explicit(object, value, order) __c11_atomic_store((object), (value), (order))
static unsigned char memory[0x1000000];
#define MEM32(a) (*(uint32_t *)(memory+(a)))
#define MEM8(a) memory[(a)]
static int game_started, frame_ready;
static _Atomic uint32_t ss_ui_snapshot;
static int menu_debug;
static void ss_race_publish(int scene, uint32_t logic_state, int often) {(void)scene;(void)logic_state;(void)often;}
static void ss_camera_log(int driving, uint32_t world, int often) {(void)driving;(void)world;(void)often;}
static int void_vm_readable(uint32_t address, unsigned size) {
    return address < sizeof memory && size <= sizeof memory-address;
}
static void void_machine_enter(void) {}
static void void_machine_leave(void) {}
static void void_log(const char *format, ...) {}
''' + query + editor + r'''
#define scene() ss_touch_scene_guest()
__declspec(dllexport) int test_scene(void) {
    if (scene()!=0) return 1;
    game_started=1;
    if (scene()!=0) return 2;
    frame_ready=1;
    if (scene()!=0) return 3;
    MEM32(0xD5A1C8)=0x1000; MEM32(0x10E4)=0x2000;
    MEM32(0x2000)=0xBA9A8C;
    MEM32(0x2010)=6; MEM32(0x203C)=0x3000; MEM32(0x3000)=0xBAA08C;
    if (scene()!=9) return 4;
    MEM32(0xD5A170)=0x4000; MEM32(0x4008)=3;
    if (scene()!=7) return 5;
    MEM32(0x4008)=2;
    if (scene()!=7) return 14;
    MEM32(0x4008)=4;
    if (scene()!=0) return 15;
    MEM32(0x4008)=5;
    if (scene()!=0) return 16;
    MEM32(0x4008)=1;
    if (scene()!=9) return 17;
    MEM32(0x4008)=0;
    if (scene()!=9) return 6;
    MEM32(0x2010)=5; MEM32(0x2038)=0x3100; MEM32(0x3100)=0xBAA0C4;
    if (scene()!=9) return 7;
    MEM32(0x2010)=3; MEM32(0x2030)=0x3200; MEM32(0x3200)=0xBAA13C;
    if (scene()!=0) return 8;
    MEM32(0x2010)=7; MEM32(0x2040)=0x3300; MEM32(0x3300)=0xBAA054;
    if (scene()!=0) return 9;
    MEM32(0x2010)=0xffffffffu;
    if (scene()!=0) return 10;
    MEM32(0xD5A1C8)=0xfffffff0u;
    if (scene()!=0) return 11;
    MEM32(0xD5A1C8)=0x1000; MEM32(0x10E4)=0xfffffff0u;
    if (scene()!=0) return 12;
    MEM32(0x10E4)=0x2000; MEM32(0x2000)=0; MEM32(0x2010)=6;
    if (scene()!=0) return 13;
    MEM32(0xD57D68)=0x500000; MEM8(0x50E514)=1;
    MEM32(0xD584AC)=0x6000; MEM32(0x6054)=0; MEM32(0x600C)=0x7000;
    MEM32(0x7000)=0xBB144C; MEM32(0x7058)=2;
    if (!ss_text_editor_guest()) return 20;
    MEM32(0x7058)=0;
    if (ss_text_editor_guest()) return 21;
    MEM32(0x7058)=2; MEM32(0x7000)=0;
    if (ss_text_editor_guest()) return 22;
    MEM32(0x50E77C)=0x8000;
    if (!ss_text_editor_guest()) return 23;
    MEM8(0x50E514)=0;
    if (ss_text_editor_guest()) return 24;
    MEM32(0xD57D68)=0xfffffff0u;
    if (ss_text_editor_guest()) return 25;
    if (Java_org_splitsecond_port_GameActivity_nativeTouchScene(0,0)!=-1) return 26;
    ss_ui_publish_present();
    if (Java_org_splitsecond_port_GameActivity_nativeTouchScene(0,0)!=0 ||
        Java_org_splitsecond_port_GameActivity_nativeTextEditorWanted(0,0)) return 27;
    MEM32(0xD5A1C8)=0x1000; MEM32(0x10E4)=0x2000; MEM32(0x2000)=0xBA9A8C;
    MEM32(0x2010)=6; MEM32(0x203C)=0x3000; MEM32(0x3000)=0xBAA08C;
    MEM32(0xD5A170)=0x4000; MEM32(0x4008)=0;
    MEM32(0xD57D68)=0x500000; MEM8(0x50E514)=1;
    MEM32(0xD584AC)=0x6000; MEM32(0x6054)=0; MEM32(0x600C)=0x7000;
    MEM32(0x7000)=0xBB144C; MEM32(0x7058)=2;
    ss_ui_publish_present();
    if (Java_org_splitsecond_port_GameActivity_nativeTouchScene(0,0)!=9 ||
        !Java_org_splitsecond_port_GameActivity_nativeTextEditorWanted(0,0)) return 28;
    return 0;
}
''', encoding='utf-8')
sdk = Path(os.environ.get('ANDROID_SDK_ROOT', Path.home() / 'AppData/Local/Android/Sdk'))
compiler = sdk / 'ndk/30.0.16248370/toolchains/llvm/prebuilt/windows-x86_64/bin'
subprocess.run([str(compiler/'clang.exe'), '--target=x86_64-pc-windows-msvc', '-c', '-O0', '-fno-builtin', '-nostdinc', str(OUT/'scene.c'), '-o', str(OUT/'scene.obj')], check=True)
subprocess.run([str(compiler/'ld.lld.exe'), '-flavor', 'link', '/dll', '/noentry', '/nodefaultlib', '/out:'+str(OUT/'scene.dll'), str(OUT/'scene.obj')], check=True)
result = ctypes.CDLL(str(OUT/'scene.dll')).test_scene()
assert result == 0, f'Native scene assertion {result} failed'
print('touch scene: readiness, frontend, Racing, Countdown, pause/resume, intro, results, invalid indices/pointers retired world, frontend name entry, listener entry and input focus passed')
