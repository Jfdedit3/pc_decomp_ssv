"""Build the Windows DLL and translate/validate the stock SM3 corpus (four jobs)."""
import ctypes as C
import concurrent.futures as F
import json
import os
from pathlib import Path
import re
import statistics
import subprocess as S
import time

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent
os.chdir(ROOT)
# Reuse the exact runtime fallback without depending on its device/COM types.
create = (ROOT/'android/host/cdr_shader_create.inc').read_text()
begin = create.index('static uint8_t *with_synthetic_ctab(')
end = create.index('\n}\n', begin) + 3
(HERE/'synthetic_ctab.inc').write_text(create[begin:end])
vc = Path('C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/VC/Auxiliary/Build/vcvars64.bat')
sources = ['mojoshader.c', 'mojoshader_common.c', 'mojoshader_assembler.c', 'mojoshader_preprocessor.c', 'mojoshader_lexer.c', 'profiles/mojoshader_profile_common.c', 'profiles/mojoshader_profile_glsl.c', 'profiles/mojoshader_profile_d3d.c', 'profiles/mojoshader_profile_bytecode.c', 'mojoshader_effects.c']
flags = ['/DSUPPORT_PROFILE_'+p+'=0' for p in ['HLSL','ARB1','ARB1_NV','METAL','SPIRV','GLSPIRV','GLSL120']]
cmd = ['cl', '/nologo', '/LD', '/O2', '/w', '/D_CRT_SECURE_NO_WARNINGS', '/DMOJOSHADER_EFFECT_SUPPORT', '/DMOJOSHADER_FLIP_RENDERTARGET', '/DMOJOSHADER_DEPTH_CLIPPING', *flags, '/I'+str(ROOT/'android/host'), '/I'+str(ROOT/'third_party/mojoshader'), str(HERE/'bridge.c'), str(ROOT/'android/host/cdr_shader_patch.c'), *[str(ROOT/'third_party/mojoshader'/p) for p in sources], '/link', '/OUT:'+str(HERE/'mojo.dll')]
build = HERE/'build.cmd'
build.write_text('@echo off\ncall "'+str(vc)+'" >nul\n'+S.list2cmdline(cmd)+'\n')
with (HERE/'build.log').open('w') as log:
    S.run(['cmd','/c',str(build)], cwd=HERE, stdout=log, stderr=S.STDOUT, check=True)
dll = C.CDLL(str(HERE/'mojo.dll'))
dll.translate.argtypes = [C.c_char_p, C.c_uint, C.c_int]
dll.translate.restype = C.c_char_p
dll.error_text.restype = C.c_char_p
out = ROOT/'original/shaders_glsl'
out.mkdir(exist_ok=True)
rows = []
for path in sorted((ROOT/'original/shaders').glob('*.bin')):
    data = path.read_bytes()
    pixel = data[2:4] == b'\xff\xff'
    start = time.perf_counter_ns()
    src = dll.translate(data, len(data), pixel)
    elapsed = (time.perf_counter_ns()-start)/1e6
    row = dict(sha1=path.stem, stage='fs' if pixel else 'vs', translation_ms=elapsed, mojo_errors=[dict(message=dll.error_text(i).decode(), position=dll.error_position(i)) for i in range(max(0,dll.errors()))])
    if src:
        text = src.decode()
        target = out/(path.stem+'.'+row['stage']+'.glsl')
        target.write_text(text)
        row['float4_uniforms'] = sum(map(int,re.findall(r'uniform\s+(?:highp\s+)?vec4\s+\w+\[(\d+)\]',text)))
        row['uniform_limit_exceeded'] = row['float4_uniforms'] > 256
        body = re.sub(r'^#.*$', '', text, flags=re.M)
        row['constructs'] = [name for name,pattern in dict(textureGrad=r'texture\w*Grad\s*\(',textureLod=r'texture\w*Lod\s*\(',derivatives=r'dFdx|dFdy',volume=r'sampler3D\s+\w',relative_addressing=r'\[[^\]\n]*\bvs_a|\[[^\]\n]*\bps_a',flow=r'\bif\s*\(|\bfor\s*\(').items() if re.search(pattern,body)]
        row['output'] = str(target.relative_to(ROOT))
    rows.append(row)
glslc = Path.home()/'AppData/Local/Android/Sdk/ndk/30.0.16248370/shader-tools/windows-x86_64/glslc.exe'
def validate(row):
    if 'output' not in row: return
    p = S.run([str(glslc),'--target-env=opengl','-fauto-bind-uniforms','-fauto-map-locations','-fshader-stage='+('vertex' if row['stage']=='vs' else 'fragment'),'-c',row['output'],'-o',os.devnull],capture_output=True,text=True)
    row['glsl_ok'] = p.returncode == 0
    row['glsl_log'] = p.stdout+p.stderr
with F.ThreadPoolExecutor(max_workers=4) as pool:
    list(pool.map(validate,rows))
times = sorted(r['translation_ms'] for r in rows)
summary = dict(total=len(rows),translated=sum('output' in r for r in rows),mojo_failed=sum(bool(r['mojo_errors']) for r in rows),glsl_ok=sum(r.get('glsl_ok',False) for r in rows),glsl_failed=sum(r.get('glsl_ok') is False for r in rows),timing_ms=dict(mean=statistics.mean(times),median=statistics.median(times),p95=times[int(.95*len(times))],max=max(times),total=sum(times)),validator=str(glslc),rows=rows)
(out/'results.json').write_text(json.dumps(summary,indent=2))
print(json.dumps({k:v for k,v in summary.items() if k!='rows'},indent=2))

