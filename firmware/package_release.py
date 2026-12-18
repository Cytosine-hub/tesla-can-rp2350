# SPDX-License-Identifier: GPL-3.0-or-later
"""Build and installation format for the published firmware."""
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

def single_package(raw,target):
    payload=uf2_code(raw) if target==1 else raw
    header=b'TPFW'+PROJECT+bytes((target,1 if target==1 else 2,1,0))+struct.pack('<I',len(payload))+hashlib.sha256(payload).digest()
    header+=struct.pack('<I',zlib.crc32(header));parse(header);return header+payload

def verify(raw):
    result=parse(raw[:64])
    if len(raw)!=64+result['size'] or hashlib.sha256(raw[64:]).hexdigest()!=result['sha256']:raise ValueError('update digest/size')
    if result['target']==1 and uf2_code(raw[64:])!=raw[64:]:raise ValueError('UF2 package')
    return result


import re
ROOT=Path(__file__).resolve().parents[1]

def unpack(raw):
    if len(raw) < 64 or raw[:4] != b'TPFB' or raw[4:20] != PROJECT or raw[20] != 1:
        raise ValueError('bundle header')
    if any(raw[48:60]) or zlib.crc32(raw[:60]) != struct.unpack_from('<I', raw, 60)[0]:
        raise ValueError('bundle header checksum')
    c3_size, rp_size, c3_build, rp_build, c3_crc, rp_crc = struct.unpack_from('<6I', raw, 24)
    if not 1088 <= c3_size <= 1966144 or not 576 <= rp_size <= 2097216 or len(raw) != 64+c3_size+rp_size or not c3_build or not rp_build:
        raise ValueError('bundle length or build')
    parts = (raw[64:64+c3_size], raw[64+c3_size:])
    for data, target, crc in zip(parts, (2, 1), (c3_crc, rp_crc)):
        if zlib.crc32(data) != crc or verify(data)['target'] != target:
            raise ValueError('bundle board or checksum')
    return dict(version='.'.join(map(str, raw[21:24])), c3_build=c3_build, rp_build=rp_build), parts


def bundle_package(c3, rp, version, c3_build, rp_build):
    if verify(c3)['target'] != 2 or verify(rp)['target'] != 1:
        raise ValueError('bundle board order')
    release = bytes(int(n) for n in version.split('.'))
    if len(release) != 3:
        raise ValueError('bundle version')
    header = b'TPFB'+PROJECT+bytes([1])+release
    header += struct.pack('<6I', len(c3), len(rp), c3_build, rp_build, zlib.crc32(c3), zlib.crc32(rp))
    header += bytes(12)
    raw = header+struct.pack('<I', zlib.crc32(header))+c3+rp
    unpack(raw)
    return raw



def main():
    p=argparse.ArgumentParser(description="Package the two board builds as TPFW and a unified TPFB update")
    p.add_argument('--rp-build',type=Path,default=ROOT/'build/ab')
    p.add_argument('--output',type=Path,default=ROOT/'release')
    args=p.parse_args()
    c3dir=ROOT/'firmware/esp32-c3/.pio/build/esp32-c3-zero'
    versions=[(ROOT/f'firmware/{board}/VERSION').read_text().strip() for board in ['esp32-c3','rp2350']]
    if versions[0]!=versions[1]:raise ValueError('Board release versions differ')
    version=versions[0]
    header=(c3dir/'generated/dashboard.hpp').read_text()
    c3_build=int(re.search(r'port_c3_build_epoch = (\d+)u',header).group(1))
    flags=(args.rp_build/'CMakeFiles/tesla_can_rp2350.dir/flags.make').read_text()
    rp_build=int(re.search(r'PORT_BUILD_EPOCH=(\d+)u',flags).group(1))
    if re.search(r'PORT_RELEASE_BYTES=([^\s]+)',flags).group(1)!=version.replace('.',','):
        raise ValueError('Rebuild RP2350 for the selected release')
    c3=single_package((c3dir/'firmware.bin').read_bytes(),2)
    rp=single_package((args.rp_build/'tesla_can_rp2350.uf2').read_bytes(),1)
    args.output.mkdir(parents=True,exist_ok=True)
    files={f'tesla_port_c3-v{version}.tpfw':c3,f'tesla_port_rp2350-v{version}.tpfw':rp,
           f'tesla-can-v{version}.tpbundle':bundle_package(c3,rp,version,c3_build,rp_build)}
    for name,data in files.items():(args.output/name).write_bytes(data)
    (args.output/'SHA256SUMS.txt').write_text(''.join(hashlib.sha256(data).hexdigest()+'  '+name+'\n' for name,data in files.items()))
    print('Packaged',version,'C3 build',c3_build,'RP2350 build',rp_build)

if __name__=='__main__':main()
