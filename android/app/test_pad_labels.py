"""Offline production-C pad label/source tests; no game or device launch."""
import ctypes
import os
from pathlib import Path
import runpy
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
OUT = Path(os.environ.get('SS_TEST_OUT_DIR', str(ROOT / '.relay-scratch/pad-label-tests')))
os.environ['SS_TEST_OUT_DIR'] = str(OUT)
seam = runpy.run_path(str(ROOT / 'android/app/test_input_seam.py'))
OUT.joinpath('string.h').write_text(OUT.joinpath('string.h').read_text() +
    'int strcmp(const char *,const char *); int strncmp(const char *,const char *,size_t); '
    'char *strcpy(char *,const char *); char *strcat(char *,const char *);\n')
OUT.joinpath('labels_test.c').write_text(r'''
#include "ss_pad_labels.h"
int _fltused;
void *memset(void *p,int c,size_t n) { unsigned char *b=p; for(size_t i=0;i<n;++i)b[i]=(unsigned char)c; return p; }
__declspec(dllexport) const char *label(const char *key,unsigned lang) { return ss_pad_label(key,lang); }
__declspec(dllexport) const char *object(unsigned i) { return ss_pad_object_name(i); }
__declspec(dllexport) int sources(void) {
    ss_pad_source zero={0}, a={0}, b={0};
    if(ss_pad_present() || ss_pad_source_get()!=SS_PROMPT_TOUCH) return 1;
    ss_pad_connected(1,1); ss_pad_connected(2,1);
    if(ss_pad_source_get()!=SS_PROMPT_TOUCH) return 2;
    a.lx=.29f; b.rx=-.3f;
    if(ss_pad_meaningful(zero,a) || ss_pad_meaningful(zero,b)) return 3;
    a.lx=.31f;
    if(!ss_pad_meaningful(zero,a) || ss_pad_meaningful(a,zero) || ss_pad_meaningful(a,a)) return 4;
    ss_pad_source_set(SS_PROMPT_PAD,1);
    a.buttons=0x1000;
    if(!ss_pad_meaningful(zero,a)) return 5;
    ss_pad_source_set(SS_PROMPT_TOUCH,0);
    if(ss_pad_meaningful(a,a) || ss_pad_meaningful(a,zero)) return 6;
    b.buttons=0x2000;
    if(!ss_pad_meaningful(zero,b)) return 7;
    ss_pad_source_set(SS_PROMPT_PAD,2);
    ss_pad_connected(1,0);
    if(!ss_pad_present() || ss_pad_source_get()!=SS_PROMPT_PAD || ss_pad_source_slot()!=2) return 8;
    ss_pad_source_set(SS_PROMPT_KEYBOARD,0);
    if(ss_pad_meaningful(b,zero)) return 9;
    ss_pad_connected(2,0);
    if(ss_pad_present() || ss_pad_source_get()!=SS_PROMPT_KEYBOARD) return 10;
    ss_pad_connected(1,1); ss_pad_source_set(SS_PROMPT_PAD,1); ss_pad_connected(1,0);
    if(ss_pad_source_get()!=SS_PROMPT_TOUCH) return 11;
    for(unsigned i=0;i<6;++i) {
        a=zero;
        switch(i) {case 0:a.lx=-.31f;break;case 1:a.ly=.31f;break;case 2:a.rx=.31f;break;
            case 3:a.ry=-.31f;break;case 4:a.lt=.31f;break;case 5:a.rt=.31f;break;}
        if(!ss_pad_meaningful(zero,a) || ss_pad_meaningful(a,zero)) return 12+i;
    }
    return 0;
}
''')
objects = []
for source in (OUT/'labels_test.c', ROOT/'android/host/ss_pad_labels.c'):
    obj = OUT/(source.stem+'.obj')
    subprocess.run([str(seam['bin_dir']/'clang.exe'), '--target=x86_64-pc-windows-msvc', '-c', '-O0',
                    '-fno-builtin', '-nostdinc', '-I'+str(OUT), '-I'+str(ROOT/'android/host'),
                    str(source), '-o', str(obj)], check=True)
    objects.append(str(obj))
subprocess.run([str(seam['bin_dir']/'ld.lld.exe'), '-flavor', 'link', '/dll', '/noentry', '/nodefaultlib',
                '/out:'+str(OUT/'labels.dll'), *objects, str(seam['ucrt'])], check=True)
dll = ctypes.CDLL(str(OUT/'labels.dll'))
dll.label.argtypes = [ctypes.c_char_p, ctypes.c_uint]
dll.label.restype = ctypes.c_char_p
dll.object.argtypes = [ctypes.c_uint]
dll.object.restype = ctypes.c_char_p
buttons = ['A','B','X','Y','LB','RB','Back','Start','LS','RS']
for lang in range(1, 8):
    for i, expected in enumerate(buttons, 1):
        assert dll.label(f'JOY_BUTTON_{i}'.encode(), lang).decode() == expected
    for key in ('JOY_BUTTON_0','JOY_BUTTON_11','JOY_BUTTON_12','JOY_BUTTON_16','JOY_BUTTON_1x',
                'JOY_AXIS_RZPOS','JOY_AXIS_RZNEG','JOY_AXIS_SLIDER0POS','JOY_AXIS_SLIDER1NEG','KEY_RETURN','ACTION_PP_1'):
        assert dll.label(key.encode(), lang) is None, (key, lang)
    assert dll.label(b'JOY_AXIS_ZPOS', lang) == b'LT'
    assert dll.label(b'JOY_AXIS_ZNEG', lang) == b'RT'
    assert dll.label(b'JOY_POV_1', lang) == b'D-pad'
    for stick, prefix in (('', 'LS'), ('R', 'RS')):
        for axis, pos, neg in (('X', 2, 6), ('Y', 4, 0)):
            for sign, direction in (('POS', pos), ('NEG', neg)):
                value = dll.label(f'JOY_AXIS_{stick}{axis}{sign}'.encode(), lang).decode()
                pov = dll.label(f'SS_PAD_POV_{direction}'.encode(), lang).decode()
                assert value == prefix + pov[len('D-pad'):], (value, pov)
    names = [dll.label(f'SS_PAD_POV_{i}'.encode(), lang).decode() for i in range(8)]
    assert len(set(names)) == 8
    if lang != 1:
        assert all(names[i] != dll.label(f'SS_PAD_POV_{i}'.encode(), 1).decode() for i in range(8))
assert dll.label(b'JOY_AXIS_XNEG', 1) == b'LS left'
assert dll.label(b'JOY_AXIS_YPOS', 1) == b'LS down'
assert dll.label(b'JOY_AXIS_RXPOS', 1) == b'RS right'
assert dll.label(b'JOY_AXIS_RYNEG', 1) == b'RS up'
assert dll.label(b'SS_PAD_POV_1', 1) == b'D-pad up-right'
assert dll.label(b'JOY_AXIS_XNEG', 6).decode() == 'LS влево'
assert [dll.object(i).decode() for i in range(7,17)] == buttons
assert dll.object(17) is None
assert dll.sources() == 0, 'production source-switching assertions failed'

# Exercise real lifted inputs without changing generated files.
sys.path.insert(0, str(ROOT/'tools'))
from lift_splitsecond import hook_menu_touch, hook_pad_labels
expected = {'0004': {'ss_pad_binding_key(MEM32(': 1},
            '0018': {'ss_pad_pov_key(edx,': 1, 'ss_pad_dictionary(MEM32(esp - 4), 1)': 1},
            '0041': {'ss_pad_prompts_frame();': 2},
            '0071': {'ss_pad_hud_record(MEM32(': 1, 'ss_pad_pov_key(esi,': 1},
            '0343': {'ss_pad_dictionary(MEM32(esp + 4), 0)': 1}}
for unit, calls in expected.items():
    original = (ROOT/f'generated/splitsecond/functions_{unit}.c').read_text(encoding='utf-8')
    # Accept regenerated inputs while still exercising insertion from an unhooked fixture.
    for call in calls:
        original = ''.join(line for line in original.splitlines(keepends=True) if call not in line)
    patched = hook_pad_labels(0, original)
    assert patched != original, unit
    for call, count in calls.items():
        assert patched.count(call) == count, (unit, call, count)
    assert hook_pad_labels(0, patched) == patched, 'hook must be idempotent: '+unit
    assert hook_menu_touch(0, patched) == patched, 'menu/pad hooks must compose: '+unit
    OUT.joinpath('functions_'+unit+'.c').write_text(patched, encoding='utf-8')
print('pad labels: ten buttons, sticks/triggers, eight POV directions, seven languages, unknown fallback, '
      'noise/releases/held states, source ownership/disconnect across two pads, and five lifted hook units passed')
