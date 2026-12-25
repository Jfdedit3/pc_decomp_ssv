"""Deterministic five-second DSP telemetry test; no actual sleep or device."""
import os
from pathlib import Path
import subprocess
from test_lift32_ops import compiler

ROOT=Path(__file__).resolve().parents[1]


def main():
    out=ROOT/'build/p5e-tests/stats';out.mkdir(parents=True,exist_ok=True)
    cc,env=compiler();exe=out/('stats.exe' if os.name=='nt' else 'stats')
    sources=[ROOT/'tools/tests/fmod_stats_cases.c',ROOT/'android/host/ss_fmod_native_dsp.c']
    flags=['-std=c11','-O2','-DSS_FMOD_DSP_TEST','-ffp-contract=off']
    if 'P2B_LINK' in env:
        objects=[]
        for src in sources:
            obj=out/(src.stem+'.obj')
            subprocess.run(cc+flags+['-c',str(src),'-o',str(obj)],env=env,check=True,capture_output=True,text=True,timeout=60)
            objects.append(str(obj))
        subprocess.run([env['P2B_LINK'],'/nologo',*objects,'/out:'+str(exe),'/subsystem:console','libcmt.lib','libvcruntime.lib','libucrt.lib','kernel32.lib'],env=env,check=True,capture_output=True,text=True,timeout=60)
    else:
        subprocess.run(cc+flags+list(map(str,sources))+['-lm','-o',str(exe)],check=True,timeout=60)
    result=subprocess.run([str(exe)],check=True,capture_output=True,text=True,timeout=10)
    before,rest=result.stderr.split('BEFORE_THRESHOLD\n')
    first,rest=rest.split('AFTER_FIRST\n')
    between,rest=rest.split('BEFORE_SECOND\n')
    second,after=rest.split('AFTER_SECOND\n')
    assert not before and not between and not after,result.stderr
    assert first.count('[ss-fmod-dsp]')==3 and second.count('[ss-fmod-dsp]')==3,result.stderr
    assert 'calls=3 samples=1440 native_calls=1 native_samples=480' in first,result.stderr
    assert 'calls=5 samples=2400 native_calls=1 native_samples=480' in second,result.stderr
    assert 'fn=1006C4AC branch=80000006 calls=1 samples=1024' in first,result.stderr
    print('PASS DSP stats opt-in, cumulative function/branch/sample counts, and exact five-second output cadence')


if __name__=='__main__':
    try:main()
    except subprocess.CalledProcessError as e:
        print(e.stdout or '',e.stderr or '');raise
