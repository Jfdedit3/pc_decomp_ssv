"""Relocate the opt-in Android Reverb snapshot into the host equivalence arena."""
import json
from pathlib import Path
import struct
import sys
import hashlib
import pefile

def prepare(source, destination):
    raw=Path(source).read_bytes();count,=struct.unpack_from('<I',raw);at=4;records=[]
    for _ in range(count):
        address,length=struct.unpack_from('<II',raw,at);at+=8
        data=raw[at:at+length];at+=length
        assert len(data)==length
        records.append((address,data))
    assert at==len(raw) and count==20
    memory=bytearray(4*1024*1024);ranges=[];arena=0x200000
    # The other absolute read in C4AC is the immutable unsigned-conversion
    # constant 2^32. It lives in the original FMOD .rdata, not the DSP object.
    root=Path(__file__).resolve().parents[1]
    module=root/'original/modules/fmodex.dll'
    module_hash=hashlib.sha256(module.read_bytes()).hexdigest()
    configured=next(m for m in json.loads((root/'config/modules.json').read_text())['modules'] if m['name']=='fmodex')
    assert module_hash==configured['sha256']
    pe=pefile.PE(str(module));constant=pe.get_data(0xBE550,4)
    assert constant==struct.pack('<f',4294967296.0)
    memory[0x1BE550:0x1BE554]=constant
    fixed={0:0x20000,1:0xF0000,2:0x1CEC18,3:0x40000,4:0x50000,5:0x60000}
    for i,(address,data) in enumerate(records):
        target=next((target+address-old for old,size,target in ranges if old<=address and address+len(data)<=old+size),None)
        if target is None:
            target=fixed.get(i,arena)
            if i not in fixed:arena=(target+len(data)+63)&~63
            ranges.append((address,len(data),target))
        assert target+len(data)<=len(memory)
        memory[target:target+len(data)]=data
    def relocate(address):
        return next(target+address-old for old,size,target in ranges if old<=address<old+size)
    obj=0x20000
    offsets=[4,0x1F4,0x1F8]+[0x2D4+4*j for j in range(8)]+[0x43C,0x510,0x574,0x578]
    for off in offsets:
        old,=struct.unpack_from('<I',memory,obj+off)
        struct.pack_into('<I',memory,obj+off,relocate(old))
    stack=records[1][1]
    inp,out,channels,frames,rate,gain,mask=struct.unpack_from('<IIIIffI',stack,4)
    assert channels==2 and frames==480
    # A 1024-frame replay uses the same captured state, repeating the captured
    # input block into the larger buffer. No coefficient or ring reset occurs
    # between consecutive calls within either replay.
    samples=records[3][1]
    for i in range(1024*channels*4):memory[0x40000+i]=samples[i%len(samples)]
    Path(destination).write_bytes(struct.pack('<IIIIff',frames,channels,mask,int(inp==out),rate,gain)+memory)
    info=dict(records=count,bytes=len(raw),frames=frames,channels=channels,mask=mask,
              static_fmod_sha256=module_hash,unsigned_conversion_constant_hex=constant.hex(),
              rate=rate,gain=gain,inplace=inp==out,z=struct.unpack_from('<f',memory,obj+0x27C)[0],
              late=struct.unpack_from('<f',memory,obj+0x2B8)[0],
              path=[struct.unpack_from('<f',memory,obj+0x1FC+4*j)[0] for j in range(8)],ranges=ranges)
    Path(str(destination)+'.json').write_text(json.dumps(info,indent=2));print(json.dumps(info,indent=2))

if __name__=='__main__':prepare(*sys.argv[1:])
