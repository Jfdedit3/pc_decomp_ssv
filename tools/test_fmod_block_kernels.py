"""FMOD block kernels (ss_fmod_reverb.inc, ss_fmod_blocks.inc) against another build of the library, in an emulator.

    python tools/test_fmod_block_kernels.py OLD.so NEW.so [cases per set]

Runs the lifted functions of two linked parallel-guest libraries (with symbols) in Unicorn on the same guest memory and
compares every byte of it, the registers and the x87 stack position after each call. OLD is a library without the
kernels. No device, no game run; needs unicorn, pyelftools, pefile, numpy and original/modules/fmodex.dll.
The reverb starts from FMOD's own constructor (delays for 24 and 48 kHz) or from random line sizes and delays."""
import struct,subprocess,os,pickle,sys,time,numpy as np
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from unicorn import *; from unicorn.arm64_const import *
from elftools.elf.elffile import ELFFile
import pefile
ROOT=Path(__file__).resolve().parents[1]
NM=str(sorted(Path.home().glob('AppData/Local/Android/Sdk/ndk/*/toolchains/llvm/prebuilt/*/bin/llvm-nm.exe'))[-1])
G=0x2000000000; LB=0x1000000000; STUB=0x3000000000; HSTK=0x3100000000; HEAP=0x3200000000; TLS=0x3300000000; RET=STUB+0xF000; CPU=HEAP+0x20000
DLL=0x10000000; AR=0x20000000; ARN=0x400000; STK=0x30000000; STKN=0x20000; ESP=STK+0x18000
OFF=dict(eax=0,ecx=4,edx=8,esp=12,ebx=16,esi=20,edi=24,ebp=28,sp=72,cw=80)
def syms(so):
    c=so+'.syms.pkl'
    if os.path.exists(c) and os.path.getmtime(c)>os.path.getmtime(so): return pickle.load(open(c,'rb'))
    D={}
    for l in subprocess.run([NM,'--defined-only',so],capture_output=True,text=True).stdout.splitlines():
        a=l.split()
        if len(a)==3: D[a[2]]=int(a[0],16)
    try: pickle.dump(D,open(c,'wb'))
    except OSError: pass
    return D
_pe=pefile.PE(str(ROOT/'original/modules/fmodex.dll')); IMG=bytearray(_pe.OPTIONAL_HEADER.SizeOfImage)
for s in _pe.sections: d=s.get_data()[:s.Misc_VirtualSize]; IMG[s.VirtualAddress:s.VirtualAddress+len(d)]=d
IMG=bytes(IMG)

def relocations(raw):
    if not raw.startswith(b'APS2'):
        return list(struct.iter_unpack('<QQq',raw))
    at=4
    def read():
        nonlocal at
        v=shift=0
        while True:
            b=raw[at];at+=1;v|=(b&127)<<shift;shift+=7
            if not b&128:return v-(1<<shift) if b&64 else v
    count,offset=read(),read();addend=0;rows=[]
    while len(rows)<count:
        size,flags=read(),read()
        delta=read() if flags&2 else None
        info=read() if flags&1 else None
        if flags&8:
            if flags&4:addend+=read()
        else:addend=0
        for _ in range(size):
            offset+=delta if flags&2 else read()
            value=info if flags&1 else read()
            if flags&8 and not flags&4:addend+=read()
            rows.append((offset,value,addend))
    assert len(rows)==count and at==len(raw)
    return rows

class Lib:
    def __init__(s,so,env=()):
        s.S=syms(so); s.uc=u=Uc(UC_ARCH_ARM64,UC_MODE_ARM); data=open(so,'rb').read(); e=ELFFile(open(so,'rb'))
        seg=[p for p in e.iter_segments() if p['p_type']=='PT_LOAD']; end=max(p['p_vaddr']+p['p_memsz'] for p in seg); img=bytearray((end+0xffff)&~0xffff)
        for p in seg: img[p['p_vaddr']:p['p_vaddr']+p['p_filesz']]=data[p['p_offset']:p['p_offset']+p['p_filesz']]
        dyn=e.get_section_by_name('.dynsym'); names=[x.name for x in dyn.iter_symbols()]; vals=[(x['st_value'],x['st_shndx']) for x in dyn.iter_symbols()]; s.imp={'environ':HEAP+0x100}
        def stub(n):
            if n not in s.imp: s.imp[n]=STUB+0x10000+16*len(s.imp)
            return s.imp[n]
        for sec in ('.rela.dyn','.rela.plt','.android.rela.dyn'):
            q=e.get_section_by_name(sec)
            if q is None:continue
            for o,i,ad in relocations(q.data()):
                t=i&0xffffffff
                if t==1027: v=LB+ad
                else: v0,sh=vals[i>>32]; v=(stub(names[i>>32]) if sh=='SHN_UNDEF' else v0 if sh=='SHN_ABS' else LB+v0)+(ad if t!=1026 else 0)
                struct.pack_into('<Q',img,o,v)
        u.mem_map(LB,len(img)); u.mem_write(LB,bytes(img)); del img
        u.mem_map(STUB,0x40000); u.mem_write(STUB,b'\xc0\x03\x5f\xd6'*0x10000); u.mem_map(HSTK,0x100000); u.mem_map(HEAP,0x100000); u.mem_map(TLS,0x10000)
        u.reg_write(UC_ARM64_REG_TPIDR_EL0,TLS); u.reg_write(UC_ARM64_REG_CPACR_EL1,3<<20); u.mem_write(TLS+16,struct.pack('<Q',CPU))
        u.mem_map(G+DLL,(len(IMG)+0xffff)&~0xffff); u.mem_write(G+DLL,IMG); u.mem_map(G+AR,ARN); u.mem_map(G+STK,STKN)
        for key,value in (('void_cpu_tls_offset',16),('g_mem_base',G)):
            if key in s.S: u.mem_write(LB+s.S[key],struct.pack('<Q',value))
        if 'void_cpu_tls_legacy' in s.S: u.mem_write(LB+s.S['void_cpu_tls_legacy'],struct.pack('<I',0))
        env=[f'{k}={v}' for k,v in dict({'SS_FMOD_NATIVE_DSP':'1'},**dict(env)).items()]; at=HEAP+0x1000; ptr=[]
        for x in env: u.mem_write(at,x.encode()+b'\0'); ptr.append(at); at+=len(x)+1
        u.mem_write(HEAP+0x200,struct.pack(f'<{len(ptr)+1}Q',*ptr,0)); u.mem_write(HEAP+0x100,struct.pack('<Q',HEAP+0x200))
        s.rimp={v:k for k,v in s.imp.items()}; u.hook_add(UC_HOOK_CODE,s._stub,begin=STUB+0x10000,end=STUB+0x3ffff)
        s.err=None; s.brk=0x100000; s.libc=0; s.n=0; s.hook=None; s.imps={}
        if 'sub_100465AC' in s.S: u.hook_add(UC_HOOK_CODE,s._alloc,begin=LB+s.S['sub_100465AC'],end=LB+s.S['sub_100465AC'])
        if '__emutls_get_address' in s.S: s.tls={}; u.hook_add(UC_HOOK_CODE,s._tls,begin=LB+s.S['__emutls_get_address'],end=LB+s.S['__emutls_get_address'])
        for f,v in (('void_guest_cpu_count',4),('void_guest_cpu_id',0)):
            if f in s.S: u.hook_add(UC_HOOK_CODE,lambda u,a,z,d: s._back(d),begin=LB+s.S[f],end=LB+s.S[f],user_data=v)
    def _tls(s,u,a,size,ud): k=u.reg_read(UC_ARM64_REG_X0); s.tls.setdefault(k,HEAP+0x40000+0x1000*len(s.tls)); s._back(s.tls[k])
    def _back(s,v=None):
        if v is not None: s.uc.reg_write(UC_ARM64_REG_X0,v&(2**64-1))
        s.uc.reg_write(UC_ARM64_REG_PC,s.uc.reg_read(UC_ARM64_REG_LR))
    def _alloc(s,u,a,size,ud):      # thiscall alloc(size,file,line,flag), ret 0x10
        sp=s.reg('esp'); n=s.u32(sp+4); p=AR+s.brk; s.brk+=(n+31)&~31; s.setreg('eax',p); s.setreg('esp',sp+20); s._back()
    def _str(s,a):
        b=b''
        while not b.endswith(b'\0'): b+=bytes(s.uc.mem_read(a+len(b),1))
        return b[:-1]
    def _stub(s,u,a,size,ud):
        n=s.rimp.get(a); x=lambda i:u.reg_read(UC_ARM64_REG_X0+i); s.imps[n]=s.imps.get(n,0)+1
        if n in('memcpy','memmove'): u.mem_write(x(0),bytes(u.mem_read(x(1),x(2)))) if x(2) else None; s.libc+=x(2)
        elif n=='memset': u.mem_write(x(0),bytes([x(1)&255])*x(2)) if x(2) else None; s.libc+=x(2)
        elif n=='getenv': u.reg_write(UC_ARM64_REG_X0,0)
        elif n=='strlen': u.reg_write(UC_ARM64_REG_X0,len(s._str(x(0))))
        elif n in('strcmp','strncmp'):
            p,q=s._str(x(0)),s._str(x(1))
            if n=='strncmp': p,q=p[:x(2)],q[:x(2)]
            u.reg_write(UC_ARM64_REG_X0,((p>q)-(p<q))&(2**64-1))
        elif n=='strtoul':
            p=s._str(x(0)); k=0
            while k<len(p) and chr(p[k]) in '0123456789abcdefABCDEF': k+=1
            u.mem_write(x(1),struct.pack('<Q',x(0)+k)); u.reg_write(UC_ARM64_REG_X0,int(p[:k] or b'0',16))
        elif n in('log','exp','pow','floor','ceil','sqrt','sin','cos','log10','log2'):
            import math
            f=lambda i:struct.unpack('<d',struct.pack('<Q',u.reg_read(UC_ARM64_REG_D0+i)))[0]
            u.reg_write(UC_ARM64_REG_D0,struct.unpack('<Q',struct.pack('<d',float(getattr(math,n)(*([f(0),f(1)] if n=='pow' else [f(0)])))))[0])
        else:
            import bisect
            q=sorted((v,k) for k,v in s.S.items()); g=lambda a:q[bisect.bisect(q,(a-LB,'~'))-1][1]; s.err=f'import {n} from {g(u.reg_read(UC_ARM64_REG_LR))}'; f=u.reg_read(UC_ARM64_REG_X29)
            for _ in range(5):
                f,l=struct.unpack('<QQ',u.mem_read(f,16)); s.err+=' < '+g(l)
            u.emu_stop()
    def u32(s,a): return struct.unpack('<I',s.uc.mem_read(G+a,4))[0]
    def reg(s,k): return struct.unpack('<I',s.uc.mem_read(CPU+OFF[k],4))[0]
    def setreg(s,k,v): s.uc.mem_write(CPU+OFF[k],struct.pack('<I',v&0xffffffff))
    def rd(s,a,n): return bytes(s.uc.mem_read(G+a,n))
    def wr(s,a,b): s.uc.mem_write(G+a,bytes(b))
    def _blk(s,u,a,size,ud): s.n+=size>>2; s.blk[a]=s.blk.get(a,0)+1
    def call(s,fn,args,ecx=0,count=False,fpcr=0):
        """args: raw little-endian bytes of the stack arguments; returns (registers, instruction count)"""
        u=s.uc; s.err=None; s.n=0; s.libc=0; s.blk={}; s.imps={}
        for i,k in enumerate(('eax','edx','ebx','esi','edi','ebp')): s.setreg(k,0x11110000+i*0x1110)
        s.setreg('ecx',ecx); s.setreg('esp',ESP); s.wr(ESP,struct.pack('<I',0xDEAD0000)+args); s.setreg('sp',128); u.mem_write(CPU+80,struct.pack('<HHH',0x27f,0,0xffff))
        u.reg_write(UC_ARM64_REG_SP,HSTK+0xF0000); u.reg_write(UC_ARM64_REG_LR,RET); u.reg_write(UC_ARM64_REG_FPCR,fpcr)
        h=u.hook_add(UC_HOOK_BLOCK,s._blk) if count else None
        try: u.emu_start(LB+s.S[fn],RET)
        except UcError as e: s.err=s.err or f'{e} pc {u.reg_read(UC_ARM64_REG_PC)-LB:#x}'
        if h: u.hook_del(h)
        if s.err or u.reg_read(UC_ARM64_REG_PC)!=RET: raise RuntimeError(f'{fn}: {s.err}')
        r={k:s.reg(k) for k in OFF if k not in('ecx','edx','cw')}; return r,s.n
fl=lambda *v: struct.pack(f'<{len(v)}f',*v)
u4=lambda *v: struct.pack(f'<{len(v)}I',*[x&0xffffffff for x in v])
OBJ=AR+0x1000; IN=AR+0x10000; OUT=AR+0x20000; DOWN=AR+0x30000
def template(L,rate):
    L.brk=0x100000; L.wr(AR,bytes(ARN)); L.wr(DLL+0xec294,u4(AR+0x800)); L.wr(AR+0x804,u4(AR+0x900))
    L.call('sub_1006D170',fl(rate),ecx=OBJ); m=bytearray(L.rd(AR,ARN)); return m,L.brk
def field(m,off,b): m[OBJ-AR+off:OBJ-AR+off+len(b)]=b
def get(m,off,n=1,f='I'): return struct.unpack_from(f'<{n}{f}',m,OBJ-AR+off)
def rings(m): return [(get(m,0x2D4+4*j)[0],get(m,0x39C+4*j)[0]) for j in range(8)]+[(get(m,0x43C)[0],get(m,0x4C0)[0]),(get(m,0x510)[0],get(m,0x550)[0])]+[(get(m,0x574+4*j)[0],get(m,0x594+4*j)[0]) for j in (0,1)]
def noise(r,n,kind):
    x=r.standard_normal(n).astype(np.float32)
    if kind==1: x*=np.float32(1e-20)
    if kind==2: x=(x*np.float32(2e-38))          # around the smallest normal: many subnormals
    if kind==3: x*=np.float32(1e6)
    if kind==4: x[:]=0
    if kind==5: x=np.where(r.random(n)<.5,np.float32(-0.0),np.float32(0.0)).astype(np.float32)
    if kind==6: x=r.integers(-32768,32768,n).astype(np.float32)/np.float32(32768)
    if kind==7: x=np.where(r.random(n)<.05,np.float32(1e-15)*np.sign(x),x*np.float32(0.1)).astype(np.float32)
    return x
def typical(m,r):
    """plausible I3DL2 settings on the constructor's delays"""
    P=lambda o,v:[field(m,q,fl(v)) for q in o]
    P((0x10,0x20),.62); P((0x27C,0x28C),1.0); P((0x2B8,0x2C8),.3535); P((0x294,0x2A4),.4); P((0x290,0x2B4),.25)
    for j in range(8): P((0x1FC+4*j,0x23C+4*j),.93-.02*j); P((0x4C+4*j,0xD4+4*j),.7-.03*j)
def randomize(m,r,synthetic):
    P=lambda o,v:[field(m,q,fl(v)) for q in o]
    P((0x10,0x20),r.choice([1.0,0.0,r.random(),r.random()])); P((0x27C,0x28C),r.choice([1.0,0.0,r.uniform(-1,1)])); P((0x2B8,0x2C8),r.uniform(0,.5)); P((0x294,0x2A4),r.uniform(-1,2)); P((0x290,0x2B4),r.uniform(-1,2)); P((0x2CC,),r.uniform(-.8,.8))
    for j in range(8): P((0x1FC+4*j,0x23C+4*j),r.uniform(-1,1)); P((0x4C+4*j,0xD4+4*j),r.random())
    if r.random()<.4: field(m,0x2C,fl(*r.uniform(-1.2,1.2,5),r.choice([0.0,1.0,-0.0,.5]),*r.uniform(-.1,.1,2)))
    if synthetic:       # own ring sizes, delays from 0 to the whole ring, any position
        at=0x100000
        def ring(po,mo,bits):
            nonlocal at; k=1<<int(bits); field(m,po,u4(AR+at)); field(m,mo,u4(k-1)); at+=4*k+16*int(r.integers(1,8)); return k
        small=r.random()<.3; lo,hi=(1,6) if small else (5,13); least=0 if small or r.random()<.3 else 9; D0=lambda k:int(r.integers(0,k+1)) if r.random()<.7 else int(r.choice([0,1,2,3,4,5,k-1,k,k//2]))
        D=lambda k: max(least,min(D0(k),k-least)) if k>2*least else D0(k)
        for j in range(8):
            k=ring(0x2D4+4*j,0x39C+4*j,r.integers(lo,hi)); field(m,0x3BC+4*j,u4(r.integers(0,k))); d=D(k); field(m,0x314+4*j,u4(d)); field(m,0x334+4*j,u4(d)); field(m,0x354+4*j,u4(D(k)))
        k=ring(0x43C,0x4C0,r.integers(lo,hi)); field(m,0x4C4,u4(r.integers(0,k)))
        for j in range(9): d=D(k); field(m,0x468+4*j,u4(d)); field(m,0x48C+4*j,u4(d))
        k=ring(0x510,0x550,r.integers(lo,hi)); field(m,0x554,u4(*r.integers(0,k,8)))
        for j in range(2): k=ring(0x574+4*j,0x594+4*j,r.integers(lo,hi)); w=int(r.integers(0,k)); field(m,0x59C+4*j,u4(w)); field(m,0x5A4+4*j,u4((w+D(k))&(k-1)))
    else:               # constructor's delays, later in time
        for po,mo in [(0x3BC+4*j,0x39C+4*j) for j in range(8)]+[(0x4C4,0x4C0)]: field(m,po,u4(r.integers(0,get(m,mo)[0]+1)))
        d=int(r.integers(0,1<<20))
        for q in [0x554+4*k for k in range(8)]: field(m,q,u4((get(m,q)[0]-d)&get(m,0x550)[0]))
        for j in (0,1):
            for q in (0x59C+4*j,0x5A4+4*j): field(m,q,u4((get(m,q)[0]-d)&get(m,0x594+4*j)[0]))
def reverb_compare(A,B,ra,rb,what):
    a,b=A.rd(AR,ARN),B.rd(AR,ARN)
    if a!=b:
        x=np.frombuffer(a,np.uint32); y=np.frombuffer(b,np.uint32); w=np.flatnonzero(x!=y); q=w[:6]
        raise SystemExit(f'DIFF {what}: {len(w)} words, first '+' '.join(f'{AR+4*int(i):#x}(obj+{4*int(i)-0x1000:#x}) {int(x[i]):08x}/{int(y[i]):08x}' for i in q))
    if ra!=rb: raise SystemExit(f'DIFF regs {what}: {ra} {rb}')
def reverb(A,B,s0,N,SYN):
    T={q:template(A,q) for q in (24000.0,48000.0)}; t0=time.time(); st=dict(blocks=0,frames=0,native=0,vector=0,ramp=0,other=0);
    B.fast=0
    def seen(u,a,size,ud): B.fast=1
    B.uc.hook_add(UC_HOOK_CODE,seen,begin=LB+B.S['rv_frame'],end=LB+B.S['rv_frame'])
    B.vec=0
    def seenv(u,a,size,ud): B.vec=1
    B.uc.hook_add(UC_HOOK_CODE,seenv,begin=LB+B.S['rv_chunk'],end=LB+B.S['rv_chunk'])
    for case in range(s0,s0+N):
        r=np.random.default_rng(case); m=bytearray(T[r.choice([24000.0,48000.0])][0]); syn=r.random()<SYN; randomize(m,r,syn); field(m,4,u4(DOWN))
        kind=int(r.integers(0,8)) if r.random()<.7 else 0
        for p,k in rings(m):
            o=p-AR; m[o:o+4*k+4]=noise(r,k+1,kind if r.random()<.8 else 0).tobytes()
        s=get(m,0x1F4)[0]-AR; m[s:s+32]=noise(r,8,kind).tobytes(); field(m,0x24,noise(r,2,kind).tobytes())
        ch=2 if r.random()<.94 else int(r.choice([1,6])); dry=float(r.choice([0.0,1.0,-0.0,r.uniform(-1,1)])); inplace=r.random()<.3; mask=0xffff if r.random()<.9 else int(r.integers(0,16)); npath=8 if r.random()<.96 else int(r.integers(0,8)); field(m,0x2D0,u4(npath))
        for L in (A,B): L.wr(AR,m)
        for blk in range(3):
            n=int(r.choice([1024,512,480,1,2,3,4,5,7,r.integers(1,1025),r.integers(1,1025)])); x=noise(r,n*ch,kind)
            if r.random()<.02: x[int(r.integers(0,n*ch))]=r.choice([np.nan,np.inf,-np.inf])
            out=IN if inplace else OUT; ch_ch=[]
            if r.random()<.12:      # a parameter change before this block: fade, general code
                q=int(r.integers(0,8)); w=[(0x10,1),(0x27C,1),(0x2B8,1),(0x294,1),(0x290,1),(0x1FC+4*q,1),(0x4C+4*q,1),(0x314+4*q,0),(0x468+4*q,0)][int(r.integers(0,9))]
                ch_ch=[(OBJ+w[0],fl(r.uniform(0,.9)) if w[1] else u4(r.integers(1,32)))]; st['ramp']+=1
            for L in (A,B):
                L.wr(IN,x.tobytes())
                for a,b in ch_ch: L.wr(a,b)
            args=u4(IN,out,ch,n)+fl(48000.0,dry)+u4(mask); B.fast=B.vec=0
            ra,_=A.call('sub_1006C4AC',args,ecx=OBJ); rb,_=B.call('sub_1006C4AC',args,ecx=OBJ); reverb_compare(A,B,ra,rb,f'case {case} block {blk} n {n} ch {ch} dry {dry} syn {syn} kind {kind}')
            st['blocks']+=1; st['frames']+=n; st['native']+=B.fast; st['vector']+=B.vec
    print(f'reverb seeds {s0}..{s0+N-1}: all equal',st,f'{time.time()-t0:.0f} s')
BOUT=AR+0x40000; DAT=DLL+0xec000; DATN=0xf4000
def odd_values(r,x,p=.02,nan=True):
    k=r.random(len(x)); v=np.array([0x7F800000,0xFF800000,0x7FC00000,0xFFC12345,0x7F812345,0x00000001,0x80000000,0x7F7FFFFF,0xFF7FFFFF,0x3F800000,0x00800000,0x007FFFFF],np.uint32)
    v=v if nan else v[5:]; y=x.view(np.uint32).copy(); w=k<p; y[w]=r.choice(v,int(w.sum())); return y.view(np.float32)
def run(A,B,fn,args,ecx,what,st):
    out=[]
    for L in (A,B): out.append(L.call(fn,args,ecx=ecx,count=COUNT)+(L.libc,))
    (ra,na,_),(rb,nb,cb)=out; st['old']+=na; st['new']+=nb; st['libc bytes']+=cb; st['calls']+=1
    for lo,n in ((AR,ARN),(DAT,DATN)):
        a,b=A.rd(lo,n),B.rd(lo,n)
        if a!=b:
            x=np.frombuffer(a,np.uint32); y=np.frombuffer(b,np.uint32); w=np.flatnonzero(x!=y)
            if what.startswith('mix') and ((x[w]&0x7FFFFFFF)>0x7F800000).all() and ((y[w]&0x7FFFFFFF)>0x7F800000).all():   # sum of two NaNs: the kernel keeps the destination's payload like addps, clang swaps the operands of the lifted code
                st['nan']=st.get('nan',0)+len(w); continue
            raise SystemExit(f'DIFF {what}: {len(w)} words, first '+' '.join(f'{lo+4*int(i):#x} {int(x[i]):08x}/{int(y[i]):08x}' for i in w[:6]))
    if ra!=rb: raise SystemExit(f'DIFF regs {what}: {ra} {rb}')
def put(LL,a,b):
    for L in LL: L.wr(a,b)
def biquad(r,AB,st,case):
    ch=2 if r.random()<.85 else int(r.choice([1,2,4,6])); mask=0xffff if r.random()<.93 else int(r.integers(0,4)); w=r.uniform(.01,3.1); q=r.uniform(.3,4); al=np.sin(w)/2/q; c=np.cos(w)
    co=[1+al,-2*c,1-al,(1-c)/2,1-c,(1-c)/2]
    if r.random()<.25: co=[v/co[0] for v in co]; co[0]=1.0
    if r.random()<.1: co=list(r.uniform(-3,3,6))
    o=np.zeros(0x300//4,np.float32); o.view(np.uint32)[0x24//4]=mask
    for q0 in (0x144,0x184,0x1C4,0x204): o[q0//4:q0//4+16]=noise(r,16,int(r.integers(0,8)))
    o[0x244//4:0x244//4+6]=co; put(AB,OBJ,o.tobytes()); put(AB,0x100EEC18,fl(r.choice([1e-20,-1e-20,1e-20,0.0,-1e-3])))
    for blk in range(3):
        n=int(r.choice([1024,512,1,2,3,5,r.integers(1,1025)])); k=int(r.integers(0,8)); x=noise(r,n*ch,k)
        if r.random()<.1: x=odd_values(r,x,.01)
        out=IN if r.random()<.4 else BOUT if r.random()<.95 else IN+4*int(r.integers(1,8)); put(AB,IN,x.tobytes())
        run(*AB,'sub_10055C82',u4(IN,out,n,ch),OBJ,f'biquad {case}.{blk} n {n} ch {ch} kind {k} mask {mask} out {out:#x}',st); st['frames']+=n
def mix(r,AB,st,case):
    st2=r.random()<.5; n=int(r.choice([0,1,2,3,4,5,7,8,9,11,64,256,1024,r.integers(0,1100)])); s=IN+4*int(r.integers(0,4)); d=BOUT+16*int(r.integers(0,4)); z=r.random()
    if z<.05: d=s if st2 else IN+16
    elif z<.1: d=(s&~15)+16*int(r.integers(1,9))
    k=int(r.integers(0,8)); x,y=noise(r,2300,k),noise(r,2300,int(r.integers(0,8)))
    if r.random()<.3: x,y=odd_values(r,x),odd_values(r,y)
    v=r.choice([0.0,1.0,-0.0,r.uniform(-1,1),r.uniform(-1,1)],2) if r.random()<.95 else [np.nan,np.inf]
    put(AB,IN,x.tobytes()); put(AB,BOUT,y.tobytes())
    run(*AB,'sub_1004DE9C' if st2 else 'sub_1004DDE0',u4(s,d,n)+fl(*v),0,f'mix {case} stereo {st2} n {n} src {s:#x} dst {d:#x}',st); st['frames']+=n
def resample(r,AB,st,case):
    st2=r.random()<.5; ch=2 if st2 else 1; p=r.integers(-32768,32768,40000).astype(np.int16)
    if r.random()<.3: p=r.choice(np.array([-32768,32767,0,1,-1],np.int16),40000)
    put(AB,IN,p.tobytes()); step=int(r.choice([1<<32,int(r.uniform(.05,4)*2**32),int(r.uniform(.4,1.2)*2**32),1<<31,(1<<32)-1,(1<<32)+1]));
    if r.random()<.1: step=-step
    pos=int(r.integers(0,3000))<<32|int(r.choice([0,1,0xffffffff,0x80000000,r.integers(0,1<<32)]))
    if step<0: pos+=5000<<32
    src=IN+(4096 if r.random()<.9 else 4097+int(r.integers(0,3))); ps,ss=AR+0x900,AR+0x908; put(AB,ps,struct.pack('<Qq',pos,step))
    for blk in range(3):
        n=int(r.choice([0,1,2,3,4,5,6,7,8,64,256,1024,r.integers(0,1025)])); dst=BOUT if r.random()<.96 else IN+0x2000+4*int(r.integers(0,64))
        if abs(step)*n>>32>6000: n//=8
        run(*AB,'sub_10062404' if st2 else 'sub_10062220',u4(dst,n,src,ps,ss),0,f'resample {case}.{blk} stereo {st2} n {n} step {step:#x} pos {pos:#x} src {src:#x} dst {dst:#x}',st); st['frames']+=n
        if step<0: put(AB,ps,struct.pack('<Q',pos))
def memset(r,AB,st,case):
    n=int(r.choice([0,1,2,3,4,7,15,16,31,127,128,255,256,257,1024,4096,8192,r.integers(0,9000)])); v=int(r.choice([0,0,0,0x55,0xff,0x1234,-1])); d=BOUT+int(r.integers(0,40)); put(AB,BOUT-64,noise(r,2400,0).tobytes()); put(AB,0x101de0d8,u4(int(r.random()<.8)))
    run(*AB,'sub_100A09A0',u4(d,v,n),0,f'memset {case} n {n} v {v} d {d:#x}',st); st['frames']+=n
def matrix(r,AB,st,case):      # sub_1004F180: level matrix with and without a ramp; thiscall(in,out,channels in,channels out,frames)
    ni,no=[(2,2),(1,2),(2,2),(1,2),(2,1),(6,2),(1,1),(2,6)][int(r.integers(0,8))]; o=np.zeros(0x140//4,np.uint32); lev=AR+0x3000
    h=o.view(np.uint16); h[0x24//2]=ni; h[0x26//2]=no; ramp=int(r.choice([0,0,0,64,33,1])); h[0xF0//2]=ramp; o.view(np.float32)[0xF4//4]=r.choice([1.0,1.0,r.random()]); M=np.zeros(0x3000//4,np.float32); diag=r.random()<.4
    for i in range(16):
        for q,b in enumerate((0x28,0x68,0xA8)): o[(b+4*i)//4]=lev+0x40*(3*i+q)
        t=r.choice([0.0,1.0,r.uniform(-1,1)],16) if not diag else np.eye(16)[i]*r.random(); c=t if not ramp else r.uniform(-1,1,16); M[0x30*i:0x30*i+16]=t; M[0x30*i+16:0x30*i+32]=c; M[0x30*i+32:0x30*i+48]=(t-c)/64
    if r.random()<.05: M[int(r.integers(0,96))]=np.nan
    put(AB,OBJ,o.tobytes()); put(AB,lev,M.tobytes())
    for blk in range(2):
        n=int(r.choice([1024,256,64,1,3,5,r.integers(0,1025)])); x,y=noise(r,n*ni,int(r.integers(0,8))),noise(r,n*no,int(r.integers(0,8)))
        if r.random()<.05: x=odd_values(r,x,.01)
        put(AB,IN,x.tobytes()); put(AB,BOUT,y.tobytes()); run(*AB,'sub_1004F180',u4(IN,BOUT,ni,no,n),OBJ,f'matrix {case}.{blk} {ni}->{no} n {n} ramp {ramp}',st); st['frames']+=n
def finite(r,AB,st,case):      # host function, called directly
    n=int(r.choice([0,1,3,4,5,15,16,17,31,32,100,1024,r.integers(0,300)])); x=noise(r,n+1,int(r.integers(0,8)))[:n]; lim=float(r.choice([1e10,8.0,3.4028234663852886e38])); a=IN+4*int(r.integers(0,4))
    if n and r.random()<.6: x=x.copy(); x[int(r.integers(0,n))]=np.array([r.choice([0x7F800000,0xFF800000,0x7FC00000,0x501502F9,0x501502FA,0xD01502FA,0x41000000,0x41000001,0xC1000001,0x7F7FFFFF])],np.uint32).view(np.float32)[0]
    want=int(all(np.isfinite(v) and abs(np.float32(v))<=np.float32(lim) for v in x)); g=[]
    for L in AB:
        L.wr(a,x.tobytes()); u=L.uc; u.reg_write(UC_ARM64_REG_X0,G+a); u.reg_write(UC_ARM64_REG_X1,n); u.reg_write(UC_ARM64_REG_V0,struct.unpack('<I',fl(lim))[0]); u.reg_write(UC_ARM64_REG_SP,HSTK+0xF0000); u.reg_write(UC_ARM64_REG_LR,RET); u.emu_start(LB+L.S['ss_fmod_finite_buffer'],RET); g.append(u.reg_read(UC_ARM64_REG_X0)&0xffffffff)
    if g!=[want,want]: raise SystemExit(f'DIFF finite {case} n {n} lim {lim}: {g} want {want}')
    st['calls']+=1; st['frames']+=n

def column_zero(library):
    """Use pristine lifted code in the same library as the matrix oracle."""
    global COUNT
    COUNT=False
    A=Lib(library,env={'SS_FMOD_NATIVE_DSP':'0'});B=Lib(library);AB=(A,B)
    st=dict(calls=0,frames=0,old=0,new=0,**{'libc bytes':0})
    for shape in range(4):
        for n in (1,3,4,7,61,64):
            for alignment in (0,4,8,12):
                put(AB,AR,bytes(ARN));o=bytearray(0x140);lev=AR+0x3000
                struct.pack_into('<HH',o,0x24,6,6);struct.pack_into('<f',o,0xF4,1.)
                for row in range(6):
                    target=np.zeros(16,np.float32);target[0]=(row+1)/7 if shape!=1 else float(row==0)
                    current=target.copy()
                    if shape==2:target[:]=0
                    if shape==3:current[0]=0
                    for off,q,v in ((0x28,0,target),(0x68,1,current),(0xA8,2,np.zeros(16,np.float32))):
                        at=lev+0x40*(3*row+q);struct.pack_into('<I',o,off+4*row,at);put(AB,at,v.tobytes())
                put(AB,OBJ,o)
                rng=np.random.default_rng(shape*1000+n+alignment)
                put(AB,IN,rng.uniform(-1,1,n*6).astype(np.float32).tobytes())
                put(AB,BOUT,rng.uniform(-1,1,n*6+4).astype(np.float32).tobytes())
                run(A,B,'sub_1004F180',u4(BOUT+alignment,IN,6,6,n),OBJ,f'column-zero shape {shape} n {n} align {alignment}',st)
                st['frames']+=n
    print('PASS column-zero matrix against pure lifted code:',st)


if __name__=='__main__' and len(sys.argv)==3 and sys.argv[1]=='--column-zero':
    column_zero(sys.argv[2])
elif __name__=='__main__':
    SETS=['reverb0','reverb1','biquad','mix','resample','memset','matrix','finite']
    if len(sys.argv)>4:
        kind,s0,N=sys.argv[3],int(sys.argv[4]),int(sys.argv[5]); A,B=Lib(sys.argv[1]),Lib(sys.argv[2]); COUNT=False
        if kind.startswith('reverb'): reverb(A,B,s0,N,.0 if kind=='reverb0' else 1.0)
        else:
            st={k:0 for k in('calls','frames','old','new','libc bytes')}
            for case in range(s0,s0+N): globals()[kind](np.random.default_rng(case),(A,B),st,case)
            print(kind,f'{N} cases, {st["calls"]} calls, {st["frames"]} frames: all equal')
    else:
        N=sys.argv[3] if len(sys.argv)>3 else '200'
        with ThreadPoolExecutor(4) as e: R=list(e.map(lambda k:subprocess.run([sys.executable,__file__,*sys.argv[1:3],k,'0',N],capture_output=True,text=True),SETS))
        for k,r in zip(SETS,R): print((r.stdout+r.stderr).strip().split('\n')[-1])
        sys.exit(any(r.returncode for r in R))
