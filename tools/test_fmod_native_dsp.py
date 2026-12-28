"""Compile the actual generated FMOD function twice, with/without its adapter.

Host memory/flags shim; x87 push/pop are copied from the production runtime.
No game, DLL execution, device or third party compiler download is needed.
"""
import os
import json
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from test_lift32_ops import compiler, runtime_helpers


def main(address):
    out = ROOT / ('build/p5e-tests/' + address)
    if os.environ.get('SS_FMOD_TEST_VARIANT'):
        out /= os.environ['SS_FMOD_TEST_VARIANT']
    out.mkdir(parents=True, exist_ok=True)
    unit = {'10055C82':'0022','100573D7':'0023','1004F180':'0021','10081C3F':'0028','1006C4AC':'0026'}[address]
    text = (ROOT / ('generated/fmodex/functions_' + unit + '.c')).read_text()
    def function_body(marker, code=None):
        code = text if code is None else code
        start = code.index(marker)
        opening = code.index('{',start)
        depth=1;end=opening+1
        while depth:
            depth+=(code[end]=='{')-(code[end]=='}');end+=1
        return code[start:end]+'\n'
    candidate = function_body('void sub_' + address + '(void)')
    (out/'regions.json').write_text(json.dumps({serial:branch for serial,branch in re.findall(r'SS_DSP_REGION serial=(\d+) branch=(0x[0-9A-F]+)',candidate)},indent=2)+'\n')
    assert 'SS_DSP_SCALAR_BEGIN' in candidate or '    if (_ss_native_dsp' in candidate, 'Regenerate FMOD first'
    # Undo ONLY our adapter, leaving the full generated function as oracle.
    pristine = function_body('static __attribute__((noinline)) void ss_fmod_lifted_' + address + '(void)')
    original = pristine.replace('ss_fmod_lifted_' + address + '(void)', 'native_original(void)')
    preamble = (ROOT / 'tools/tests/fmod_native_shim.h').read_text()
    if address=='1006C4AC':
        preamble=preamble.replace('if (a >= sizeof memory) abort();',
                                 'if (a >= sizeof memory) { fprintf(stderr,"Reverb guest address out of fixture: %08X\\n",a); abort(); }')
        preamble=preamble.replace('#define RECOMP_ENTER(a) ((void)0)','#define RECOMP_ENTER(a) RECOMP_FLAGS_IN()')
    runtime = (ROOT / 'android/host/recomp_types.h').read_text()
    helpers = runtime_helpers()
    window = runtime[runtime.index('static __attribute__((noinline, cold)) void fp_window_recentre'):runtime.index('\n#else\n#define fp_push',runtime.index('static __attribute__((noinline, cold)) void fp_window_recentre'))]
    dependencies=''
    native_ramp=''
    if address=='1004F180':
        native_ramp=function_body('static __attribute__((noinline)) void ss_fmod_ramp_1004E503(void) {')
        calls=sorted(set(re.findall(r'RECOMP_CALL\((sub_[0-9A-F]+)\)',pristine)))
        dependencies='static void ss_fmod_lifted_1004DDE0(void);\nstatic void ss_fmod_lifted_1004DE9C(void);\n'
        dependencies+='\n'.join('void '+name+'(void);' for name in calls)+'\n'
        dependencies+='void sub_100A102B(void);\n'
        for name in calls:
            if name in ('sub_100A09A0','sub_1002AFC0'):continue
            code=(ROOT/'generated/fmodex/functions_0003.c').read_text() if name=='sub_10004AAD' else text
            dependencies+=function_body('void '+name+'(void)',code)
        matrix_source=(ROOT/'generated/fmodex/functions_0021.c').read_text()
        for helper in ('1004DDE0','1004DE9C'):
            dependencies+=function_body('static __attribute__((noinline)) void ss_fmod_lifted_'+helper+'(void)',matrix_source)
        dependencies+='''
static unsigned feature_sse;
void sub_1002AFC0(void){eax=feature_sse;esp+=4;}
void sub_100A09A0(void){uint32_t dst=MEM32(esp+4);memset(ADDR(dst),MEM32(esp+8),MEM32(esp+12));eax=dst;esp+=4;}
void sub_100A102B(void){double d;memcpy(&d,ADDR(esp+4),8);fp_push(fabs(d));esp+=4;}
'''
    if address=='1006C4AC':
        native_ramp=function_body('static __attribute__((noinline)) void ss_fmod_downmix_1006BF70(void) {')
        native_ramp+=function_body('static __attribute__((noinline)) void ss_fmod_downmix_strict_1006BF70(void) {')
        native_ramp+=function_body('static __attribute__((noinline)) void ss_fmod_reverb_ieee_1006C4AC(void) {')
        native_ramp+=function_body('static __attribute__((noinline)) void ss_fmod_reverb_strict_1006C4AC(void) {')
        dependencies=function_body('static inline double ss_fmod_reverb_promote(float value)')+function_body('static inline int ss_fmod_reverb_strict_fp(void)')+'''
#ifdef SS_DSP_TEST_YIELD
void ss_reverb_test_yield(void);
static void (*recomp_yield_hook)(void)=ss_reverb_test_yield;
#define RECOMP_BACKEDGE_COUNTER backedges
#define RECOMP_YIELD_EVERY 31u
#define RECOMP_REGS_IN() ((void)0)
#undef RECOMP_BACKEDGE
#define RECOMP_BACKEDGE() do { if(++backedges>=RECOMP_YIELD_EVERY && recomp_yield_hook) { backedges=0; RECOMP_REGS_OUT(); recomp_yield_hook(); RECOMP_REGS_IN(); } }while(0)
#endif
'''
        dependencies+='#define CMP_A(a,b) ((uint32_t)(a)>(uint32_t)(b))\nvoid sub_100A4D80(void);\n'+function_body('void sub_1006BF70(void)')
        dependencies+='void sub_100A4D80(void){uint32_t dst=MEM32(esp+4);memcpy(ADDR(dst),ADDR(MEM32(esp+8)),MEM32(esp+12));eax=dst;esp+=4;}\n'
    trace_helpers = r'''
static void trace_fp_push(double value) {
    int before = _fp_top;
    unsigned physical_before = (g_fpu_top_bias - (unsigned)before) & 7;
#ifdef SS_DSP_TEST_WINDOW
    fp_window_push(value);
#else
    fp_push_impl(_st, &_fp_top, value);
#endif
    if (trace_x87) fprintf(stderr, "%s push[%u] raw=%d->%d TOP=%u->%u bias=%u tags=%04X value=%.9g\n",
        trace_phase, trace_sequence++, before, _fp_top, physical_before,
        (g_fpu_top_bias - (unsigned)_fp_top) & 7, g_fpu_top_bias, g_fpu_tw, value);
}
static double trace_fp_pop(void) {
    int before = _fp_top;
    unsigned physical_before = (g_fpu_top_bias - (unsigned)before) & 7;
#ifdef SS_DSP_TEST_WINDOW
    double value = fp_window_pop();
#else
    double value = fp_pop_impl(_st, &_fp_top);
#endif
    if (trace_x87) fprintf(stderr, "%s pop[%u] raw=%d->%d TOP=%u->%u bias=%u tags=%04X value=%.9g\n",
        trace_phase, trace_sequence++, before, _fp_top, physical_before,
        (g_fpu_top_bias - (unsigned)_fp_top) & 7, g_fpu_top_bias, g_fpu_tw, value);
    return value;
}
#define fp_push(v) trace_fp_push((v))
#define fp_pop() trace_fp_pop()
#define fp_occupy(i) lift32_occupy(&g_fpu_tw, &_fp_top, &g_fpu_top_bias, (i))
static void fp_xch(int i) { double t=_st[0]; _st[0]=_st[i]; _st[i]=t;
 int64_t k=g_st_i64[0]; g_st_i64[0]=g_st_i64[i]; g_st_i64[i]=k; }
'''
    core = preamble + '\n' + helpers + '\n#ifdef SS_DSP_TEST_WINDOW\n' + window + '\n#endif\n' + trace_helpers + dependencies + native_ramp + original + pristine + candidate
    kernel = ROOT / 'android/host/ss_fmod_native_dsp.c'
    source = out / 'equivalence.c'
    cases = (ROOT / ('tools/tests/fmod_matrix_cases.c' if address=='1004F180' else 'tools/tests/fmod_mpeg_cases.c' if address=='10081C3F' else 'tools/tests/fmod_reverb_cases.c' if address=='1006C4AC' else 'tools/tests/fmod_native_cases.c')).read_text().replace('10055C82', address)
    expected_regions=3 if address=='10081C3F' else candidate.count('/* SS_DSP_SCALAR_BEGIN */')
    source.write_text(core + f'\n#define SS_DSP_LOW_PASS {int(address=="100573D7")}\n#define SS_EXPECT_RAMP_REGIONS {native_ramp.count("/* SS_DSP_SCALAR_BEGIN */")}\n#define SS_EXPECT_REGIONS {expected_regions}\n' + cases)
    cc, env = compiler()
    variants=[('-O0',False,False,False),('-O2',False,False,False),('-O2',True,False,False),('-O2',True,True,False)]
    if address=='1006C4AC':variants.append(('-O2',True,False,True))
    for opt, window_mode, checked, yielding in variants:
        variant=opt[1:]+('-window' if window_mode else '')+('-checked' if checked else '')+('-yield' if yielding else '')
        if os.environ.get('SS_FMOD_TEST_VARIANT', variant) != variant:
            continue
        exe = out / ('equivalence' + variant + ('.exe' if os.name == 'nt' else ''))
        flags = ['-std=c11', opt, '-ffp-contract=off', '-fno-fast-math', '-fno-strict-aliasing', '-w', '-DSS_FMOD_DSP_TEST'] + (['-DSS_DSP_TEST_WINDOW'] if window_mode else []) + (['-DSS_FMOD_DSP_CHECK_FINITE'] if checked else []) + (['-DSS_DSP_TEST_YIELD'] if yielding else [])
        if address=='1006C4AC':flags += ['-fno-vectorize','-fno-slp-vectorize']
        print('Variant '+variant,flush=True)
        if 'P2B_LINK' in env:
            objects = []
            for src in (source, kernel):
                obj = out / (src.stem + variant + '.obj')
                subprocess.run(cc + flags + ['-c', str(src), '-o', str(obj)], env=env,
                               check=True, capture_output=True, text=True, timeout=60)
                objects.append(str(obj))
            subprocess.run([env['P2B_LINK'], '/nologo', *objects, '/out:' + str(exe),
                            '/subsystem:console', 'libcmt.lib', 'libvcruntime.lib',
                            'libucrt.lib', 'kernel32.lib'], env=env, check=True,
                           capture_output=True, text=True, timeout=60)
        else:
            subprocess.run(cc + flags + [str(source), str(kernel), '-lm', '-o', str(exe)],
                           check=True, timeout=60)
        subprocess.run([str(exe)], check=True, timeout=120)
    ndk = Path(os.environ.get('ANDROID_NDK_HOME', Path.home() / 'AppData/Local/Android/Sdk/ndk/30.0.16248370'))
    clang = ndk / 'toolchains/llvm/prebuilt/windows-x86_64/bin/clang.exe'
    arm_core = out / 'arm-core.c'
    arm_core.write_text(core)
    for src in (arm_core, kernel):
        asm = out / (src.stem + '-arm64.s')
        subprocess.run([str(clang), '--target=aarch64-linux-android26', '-O2', '-S',
                        '-ffp-contract=off', '-fno-fast-math', '-fno-strict-aliasing', '-w',
                        *(['-fno-vectorize','-fno-slp-vectorize'] if address=='1006C4AC' else []),
                        *(['-DSS_FMOD_DSP_TEST'] if src==arm_core else []), str(src), '-o', str(asm)], check=True)
        lines = asm.read_text().splitlines()
        for name in ('native_original','ss_fmod_lifted_'+address, 'sub_' + address, 'ss_fmod_reverb_ieee_1006C4AC','ss_fmod_reverb_strict_1006C4AC','ss_fmod_downmix_1006BF70','ss_fmod_downmix_strict_1006BF70','ss_fmod_biquad_mono_sample', 'ss_fmod_recursive_mono_sample', 'ss_fmod_biquad_mono_finite', 'ss_fmod_recursive_mono_finite'):
            a = next((i for i,l in enumerate(lines) if l.startswith(name + ':')), None)
            if a is None: continue
            b = next(i for i in range(a+1,len(lines)) if '.Lfunc_end' in lines[i])
            count = sum(bool(re.match(r'\s+[a-z][a-z0-9.]*\s', l)) for l in lines[a:b])
            print(f'ARM64 static instruction lines {name}: {count}')


if __name__ == '__main__':
    try:
        for address in (sys.argv[1:] or ('10055C82', '100573D7','1004F180','10081C3F','1006C4AC')):
            print('Testing ' + address, flush=True)
            main(address)
    except subprocess.CalledProcessError as e:
        print(e.stdout or '', e.stderr or '', file=sys.stderr)
        raise
