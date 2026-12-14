#!/usr/bin/env python3
"""Build/inspect a project- and board-specific TPFW update (integrity, not signature)."""
import argparse
import hashlib
from pathlib import Path
import struct
import zlib
PROJECT=b'TeslaPortRP2350\x01'

def parse(raw):
    if len(raw)!=64 or raw[:4]!=b'TPFW' or raw[4:20]!=PROJECT or raw[22:24]!=b'\1\0' or zlib.crc32(raw[:60])!=struct.unpack_from('<I',raw,60)[0]:raise ValueError('invalid TPFW header')
    target,fmt=raw[20:22];size=struct.unpack_from('<I',raw,24)[0]
    if target==1:
        if fmt!=1 or not size or size%512 or size>2097152:raise ValueError('RP2350 image size/format')
    elif target==2:
        if fmt!=2 or not 1024<=size<=1966080:raise ValueError('C3 image size/format')
    else:raise ValueError('target')
    return dict(target=target,format=fmt,size=size,sha256=raw[28:60].hex())

def uf2_code(raw):
    if not raw or len(raw)%512:raise ValueError('UF2 length')
    output=[]
    for offset in range(0,len(raw),512):
        block=raw[offset:offset+512];magic,magic2,flags,address,size,index,count,family=struct.unpack_from('<8I',block)
        if magic!=0x0a324655 or magic2!=0x9e5d5157 or struct.unpack_from('<I',block,508)[0]!=0x0ab16f30:raise ValueError('UF2 magic')
        if flags==0xa000 and family==0xe48bff57:continue # SDK absolute E10 workaround, never write partition table over OTA
        if flags!=0x2000 or family!=0xe48bff59 or size!=256 or address!=0x10000000+len(output)*256 or index!=len(output):raise ValueError('non-contiguous/wrong-family UF2')
        output.append(block)
    if not output or any(struct.unpack_from('<I',b,24)[0]!=len(output) for b in output):raise ValueError('UF2 block count')
    return b''.join(output)

def package(raw,target):
    payload=uf2_code(raw) if target==1 else raw
    header=b'TPFW'+PROJECT+bytes((target,1 if target==1 else 2,1,0))+struct.pack('<I',len(payload))+hashlib.sha256(payload).digest()
    header+=struct.pack('<I',zlib.crc32(header));parse(header);return header+payload

def verify(raw):
    result=parse(raw[:64])
    if len(raw)!=64+result['size'] or hashlib.sha256(raw[64:]).hexdigest()!=result['sha256']:raise ValueError('update digest/size')
    if result['target']==1 and uf2_code(raw[64:])!=raw[64:]:raise ValueError('UF2 package')
    return result

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('input',type=Path);p.add_argument('--target',choices=['rp2350','c3']);p.add_argument('--output',type=Path);args=p.parse_args()
    raw=args.input.read_bytes()
    if args.output:
        if not args.target:p.error('--target required when packaging')
        raw=package(raw,1 if args.target=='rp2350' else 2);args.output.write_bytes(raw)
    print(verify(raw))
if __name__=='__main__':main()
