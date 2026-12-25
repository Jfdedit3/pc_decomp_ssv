"""Count actual linked ARM64 instructions for the pinned FMOD adapters."""
import json
import os
from pathlib import Path
import re
import subprocess

ROOT=Path(__file__).resolve().parents[1]


def main():
    ndk=Path(os.environ['ANDROID_NDK_HOME'])
    bins=ndk/'toolchains/llvm/prebuilt/windows-x86_64/bin'
    library=ROOT/'build/android/libsplitsecond.so'
    symbols=subprocess.run([str(bins/'llvm-nm.exe'),'--format=posix','--print-size','--defined-only',str(library)],check=True,capture_output=True,text=True,timeout=60).stdout
    entries={}
    for line in symbols.splitlines():
        parts=line.split()
        if len(parts)==4 and parts[1] in ('T','t'):
            entries[parts[0]]=(int(parts[2],16),int(parts[3],16))
    names=['sub_'+a for a in ('10055C82','100573D7','1004F180','1006C4AC','10081C3F')]
    names+=['ss_fmod_lifted_'+a for a in ('10055C82','100573D7','1004F180','1006C4AC','10081C3F')]
    names+=['sub_1004E503','ss_fmod_ramp_1004E503']
    names+=['ss_fmod_reverb_ieee_1006C4AC','ss_fmod_reverb_strict_1006C4AC',
            'ss_fmod_downmix_1006BF70','ss_fmod_downmix_strict_1006BF70',
            'ss_fmod_reverb_parameters','ss_fmod_reverb_buffer']
    names+=['ss_fmod_biquad_mono_sample','ss_fmod_recursive_mono_sample','ss_fmod_mpeg_batch',
            'ss_fmod_filter_domain','ss_fmod_mpeg_domain','ss_fmod_finite_buffer','ss_fmod_dsp_note']
    result={}
    for name in names:
        address,size=entries[name]
        assembly=subprocess.run([str(bins/'llvm-objdump.exe'),'--disassemble','--no-show-raw-insn',
            '--start-address='+str(address),'--stop-address='+str(address+size),str(library)],check=True,capture_output=True,text=True,timeout=30).stdout
        count=sum(bool(re.match(r'^\s*[0-9a-f]+:\s+[a-z][a-z0-9.]*($|\s)',line)) for line in assembly.splitlines())
        assert count and size%4==0,(name,size,count)
        result[name]={'address':hex(address),'bytes':size,'instructions':count}
    out=ROOT/'build/p5e-arm64-counts.json';out.write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps(result,indent=2))


if __name__=='__main__':main()
