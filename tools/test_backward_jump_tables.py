"""Regression: MSVC backward memcpy tables use signed indices -7..0."""
import struct
import capstone
from lift_game import BoundedDisassembler

def decoder(neg=b'\xf7\xd9',corrupt=False):
 md=capstone.Cs(capstone.CS_ARCH_X86,capstone.CS_MODE_32);md.detail=True
 code=0x1000;table=0x2000;data=bytearray(0x2000)
 data[0:9]=neg+b'\xff\x24\x8d'+struct.pack('<I',table)
 targets=[table+4+8*i for i in range(7)]+[table+0x47]
 struct.pack_into('<8I',data,table-code-28,*targets)
 if corrupt:struct.pack_into('<I',data,table-code-28,table+5)
 d=BoundedDisassembler.__new__(BoundedDisassembler);d.md=md;d.jump_tables={}
 d.read_bytes=lambda va,n:bytes(data[va-code:va-code+n]) if code<=va<code+len(data) else b''
 d.is_code_address=lambda va:table<va<table+0x100
 ins=list(md.disasm(bytes(data[:9]),code))[-1]
 return d,ins,targets

def main():
 d,ins,targets=decoder();assert d.jump_table_targets(ins)==targets
 d,ins,targets=decoder(neg=b'\xf7\xda');assert d.jump_table_targets(ins)!=targets
 d,ins,targets=decoder(corrupt=True);assert d.jump_table_targets(ins)!=targets
 print('PASS: signed MSVC table; rejects wrong index register and noncanonical table')

if __name__=='__main__':main()
