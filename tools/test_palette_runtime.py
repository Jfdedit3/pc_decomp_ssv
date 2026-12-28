"""Run the palette C regressions and 8/9/40-mesh PC timings with MSVC."""
from pathlib import Path
import argparse
import os
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CASES = '''debris idle first_upload cross_frame summary fence_failure storage_oom gen_oom gen_zero
parameter_oom stale_error no_stream default_off off cap reuse wrap budget callback worst
reason_budgets aged_jump points18 accounting partial mesh_oob mesh_negative mesh_nan
mesh_fraction mesh_bounds mesh_unknown mesh_refresh mesh_clean mesh_bench bench cpu_record
cpu_image join_bind join_upload absolute_budget finite_matrix finite_points mesh_all51
mesh_bound mesh_lib_null mesh_pair mesh_size mesh_tc1x mesh_tc1y mesh_unlock race_end_atomic
retry_growth settle_error earlier_closed failure_budget missing_components'''.split()


def wiring():
    gl = (ROOT/'android/host/d3d9_gl.c').read_text()
    resource = (ROOT/'android/host/d3d9_resource.c').read_text()
    def line(pattern, source):
        match = re.search(pattern, source, re.S)
        if not match:
            raise RuntimeError('missing production palette call: ' + pattern)
        return match[0]
    return '''static void real_draw(d3d_device *d,d3d_shader *vs,int supported) {
    unsigned vs_samplers=1,first_vertex=0,last_vertex=7;
    int vertex_bounds=supported,instances=0;void *up_vertices=NULL,*up_indices=NULL;
''' + line(r'    if \(vs_samplers & 1u\) d3d_palette_mesh\(.*?;', gl) + '''
}
static void real_bind(d3d_device *d,d3d_texture *t,int slot) {
''' + line(r'    if \(slot >= 16\) d3d_palette_draw\(.*?;', gl) + '''
}
static void real_upload(palette_entry *palette,int renamed,unsigned x,unsigned w,const void *gl_data) {
    d3d_texture *t=palette->texture;unsigned face=0,level=0;
    struct { unsigned x,y,w,h; } args={x,0,w,1},*a=&args;
''' + line(r'        glTexSubImage2D\(face_target\(t, face\), \(GLint\)level, renamed.*?;', resource) + '''
}
static void real_unlock(d3d_buffer *b) { (void)b; }
static void palette_buffer_refresh(d3d_buffer *b) { (void)b; }
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--vcvars', type=Path, default=Path(os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)')) /
                        'Microsoft Visual Studio/2022/BuildTools/VC/Auxiliary/Build/vcvars64.bat')
    args = parser.parse_args()
    from test_palette_wiring import check
    check(ROOT)
    with tempfile.TemporaryDirectory(prefix='palette-tests-') as name:
        temp = Path(name)
        source = (ROOT/'tools/palette_tests/runtime.c').read_text()
        source = source.replace('src/android/host/', (ROOT/'android/host').as_posix() + '/')
        (temp/'test_palette.c').write_text(source)
        (temp/'bench.c').write_text((ROOT/'tools/palette_tests/bench.c').read_text())
        (temp/'debris_tests.inc').write_text((ROOT/'tools/palette_tests/debris_tests.inc').read_text())
        (temp/'wiring.inc').write_text(wiring())
        (temp/'build.cmd').write_text('@echo off\ncall "' + str(args.vcvars) + '" >nul\n'
            'cl /nologo /O2 /W3 /D_CRT_SECURE_NO_WARNINGS test_palette.c /Fe:test_palette.exe\n'
            'if errorlevel 1 exit /b 1\n'
            'cl /nologo /O2 /W3 /D_CRT_SECURE_NO_WARNINGS bench.c /Fe:bench.exe\n')
        subprocess.run(['cmd', '/c', str(temp/'build.cmd')], cwd=temp, check=True, timeout=60)
        for case in CASES:
            subprocess.run([str(temp/'test_palette.exe'), case], check=True, timeout=20)
        for count in [8, 9, 40]:
            subprocess.run([str(temp/'bench.exe'), str(count)], check=True, timeout=20)
    print('PASS: all runtime cases and timings')


if __name__ == '__main__':
    main()
