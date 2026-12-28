"""Validate all picture variants and merged post shaders after program_pack/generate.py.
Run: python tools/program_pack/check_picture.py --work build/gfx-pack
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import subprocess
import sys

ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools'))
from build_program_pack import read_dump, read_pack
from refresh import fresh_records, state


def fresh_picture_records(work, records):
    """Rebuild the production text generator; never trust an existing exe or dump."""
    fresh = fresh_records(work, records)
    stale = [state(r) for r in records if state(r) not in fresh or
             any(r[k] != fresh[state(r)][k] for k in ('vs', 'ps', 'names'))]
    if stale:
        raise SystemExit(f'Stale program pack: {len(stale)} picture records differ from current shader sources; regenerate program_pack.bin')


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--work',type=Path,required=True);a=p.parse_args()
    work=a.work.resolve();out=work/'picture-validation';out.mkdir(exist_ok=True)
    validator=Path(os.environ['LOCALAPPDATA'])/'Android/Sdk/ndk/30.0.16248370/shader-tools/windows-x86_64/glslc.exe'
    flags=(1<<20)|(1<<21)|(1<<23)
    sources={};counts={};records=[]
    for r in read_pack(ROOT/'android/host/program_pack.bin'):
        if r['ps_key'] in (0xbbd2f62f47c9b06e,0x4f145fe7b381179f):
            records.append(r)
            v=r['srgb']&flags;counts[v]=counts.get(v,0)+1
            sources[r['ps']]=None
    assert set(counts)=={0,1<<20,1<<21,1<<23,(1<<20)|(1<<21),(1<<20)|(1<<23),(1<<21)|(1<<23),flags},counts
    fresh_picture_records(work, records)
    text=(ROOT/'android/host/d3d9_glpost.inc').read_text(encoding='utf-8');macros={}
    lines=iter(text.splitlines())
    for line in lines:
        m=re.match(r'#define (POST_\w+) (.*)',line)
        if not m:continue
        body=m[2]
        while body.endswith('\\'):body=body[:-1]+next(lines)
        macros[m[1]]=body
    token=re.compile(r'"(?:\\.|[^"\\])*"|\bPOST_[A-Z_]+\b')
    def expand(body):return ''.join(json.loads(t) if t.startswith('"') else expand(macros[t]) for t in token.findall(body))
    for name in ('post_tone','post_grade'):
        body=re.search(r'static const char '+name+r'\[\] = (.*?);\n',text,re.S).group(1)
        sources[expand(body).encode()]=None
    jobs=[]
    for i,source in enumerate(sources):
        path=out/f'{i:03d}.frag';path.write_bytes(source);jobs.append(path)
    def check(path):
        r=subprocess.run([str(validator),'--target-env=opengl','-fauto-bind-uniforms','-fauto-map-locations','-fshader-stage=fragment','-c',str(path),'-o',os.devnull],capture_output=True,text=True,timeout=60)
        return {'file':path.name,'ok':r.returncode==0,'log':r.stdout+r.stderr}
    with ThreadPoolExecutor(4) as pool:results=list(pool.map(check,jobs))
    (out/'results.json').write_text(json.dumps({'combinations':counts,'results':results},indent=2))
    failed=[x for x in results if not x['ok']]
    for x in failed:print(x['file'],x['log'][:1800])
    print(f'{len(results)-len(failed)}/{len(results)} distinct picture shader texts validated; {sum(counts.values())} packed picture records; 8 combinations')
    if failed:raise SystemExit(1)

if __name__=='__main__':main()
