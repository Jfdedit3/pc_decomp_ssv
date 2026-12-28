"""Compile captured D3DX boot requests offline into APK-ready SM2/3 bytecode.

Uses the installed Windows HLSL compiler, never launches the Windows game.
The request filename must match the runtime's full source/macros/profile hash.
"""
import argparse
import ctypes as C
import hashlib
import json
from pathlib import Path
import struct

ROOT=Path(__file__).resolve().parents[1]
# The compiler writes this name into a debug comment. Without one it takes the current folder and an address of this
# process, and it puts the current folder in front of a relative name.
SOURCE_NAME=b'C:\\shader.hlsl'

def fnv(data):
 h=0xcbf29ce484222325
 for x in data: h=((h^x)*0x100000001b3)&0xffffffffffffffff
 return h

def main():
 p=argparse.ArgumentParser(description=__doc__)
 p.add_argument('--requests',type=Path,default=ROOT/'config/boot-shaders')
 p.add_argument('--output',type=Path,default=ROOT/'build/boot-shaders')
 p.add_argument('--compiler',default='d3dcompiler_47.dll',help='Windows compiler DLL; select d3dcompiler_43.dll for the lifted runtime compiler')
 a=p.parse_args();a.output.mkdir(parents=True,exist_ok=True)
 compiler=C.WinDLL(a.compiler)
 compile=compiler.D3DCompile
 compile.argtypes=[C.c_void_p,C.c_size_t,C.c_char_p,C.c_void_p,C.c_void_p,C.c_char_p,C.c_char_p,C.c_uint,C.c_uint,C.POINTER(C.c_void_p),C.POINTER(C.c_void_p)]
 compile.restype=C.c_long
 def blob_bytes(b):
  if not b.value:return b''
  v=C.cast(b,C.POINTER(C.POINTER(C.c_void_p))).contents
  ptr=C.WINFUNCTYPE(C.c_void_p,C.c_void_p)(v[3])(b)
  size=C.WINFUNCTYPE(C.c_size_t,C.c_void_p)(v[4])(b)
  result=C.string_at(ptr,size)
  C.WINFUNCTYPE(C.c_uint,C.c_void_p)(v[2])(b)
  return result
 receipt=[]
 for req in sorted(a.requests.glob('*.req')):
  raw=req.read_bytes();pos=0;fields={}
  for _ in range(5):
   end=raw.index(b'\n',pos);key,value=raw[pos:end].split(b'=',1);fields[key.decode()]=value;pos=end+1
  n=int(fields['macros']);macros=raw[pos:pos+n];pos+=n
  end=raw.index(b'\n',pos);assert raw[pos:end].startswith(b'source=')
  source=raw[end+1:];assert len(source)==int(raw[pos:end].split(b'=')[1])
  assert fields['include']==b'no','Include callbacks need offline expansion'
  flags=int(fields['flags'])
  key=fnv(source+b'\0'+macros+fields['function']+b'\0'+fields['profile']+b'\0'+struct.pack('<I',flags))
  assert req.stem==f'{key:016x}','Request hash mismatch'
  class Macro(C.Structure):_fields_=[('name',C.c_char_p),('value',C.c_char_p)]
  pairs=[line.split(b'=',1) for line in macros.splitlines()]
  defines=(Macro*(len(pairs)+1))()
  for i,(name,value) in enumerate(pairs):defines[i]=Macro(name,value)
  # Scaleform's vertex shaders of the shapes: on a wide screen the port shows more than the stage of a flat movie and
  # carries corners at the edge of the stage on to the edge of the screen (ss_flash_edge in ss_camera.c). Rows 0 and 1
  # hold "edge" and "how much more" in the unused z, else 0; the positions have z = 0.
  row=b'  opos.x = dot(pos, mvp[0]);\n'
  if fields['profile']==b'vs_2_0' and row in source and b'texgen[' in source:
   source=source.replace(row,row+b'  opos.x *= 1 + mvp[1].z * step(mvp[0].z, abs(opos.x));\n')
  code=C.c_void_p();err=C.c_void_p()
  hr=compile(source,len(source),SOURCE_NAME,defines,None,fields['function'],fields['profile'],flags,0,C.byref(code),C.byref(err))
  messages=blob_bytes(err);bytecode=blob_bytes(code)
  if hr<0:raise RuntimeError(f'{req.name}: HRESULT {hr & 0xffffffff:08x}: {messages.decode(errors="replace")}')
  version=struct.unpack_from('<I',bytecode)[0]
  assert version>>16 in (0xfffe,0xffff) and (version>>8)&255 in (2,3)
  target=a.output/(req.stem+'.bin');target.write_bytes(bytecode)
  receipt.append(dict(request=req.name,compiler=a.compiler,source_sha256=hashlib.sha256(source).hexdigest(),bytecode_sha256=hashlib.sha256(bytecode).hexdigest(),bytes=len(bytecode)))
  print(f'{req.stem}: {len(source)} source bytes -> {len(bytecode)} SM3 bytes')
 (a.output/'receipt.json').write_text(json.dumps(receipt,indent=2)+'\n')

if __name__=='__main__':main()
