#!/usr/bin/env python3
"""A bounded TPFB container. Each inner TPFW retains board-side SHA256 checks."""
import argparse
import re
import struct
import zlib
from pathlib import Path
from firmware_package import PROJECT, verify

ROOT = Path(__file__).resolve().parents[1]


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


def package(c3, rp, version, c3_build, rp_build):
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
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--inspect', type=Path)
    args = p.parse_args()
    if args.inspect:
        print(unpack(args.inspect.read_bytes())[0])
        return
    version = (ROOT/'VERSION').read_text().strip()
    generated = (ROOT/'firmware/esp32-c3/.pio/build/esp32-c3-zero/generated/dashboard.hpp').read_text()
    c3_version = re.search(r'port_c3_version\[\] = "([^"]+)"', generated).group(1)
    c3_build = int(re.search(r'port_c3_build_epoch = (\d+)u', generated).group(1))
    flags = (ROOT/'build-rp2350-ota/CMakeFiles/tesla_can_rp2350.dir/flags.make').read_text()
    rp_build = int(re.search(r'PORT_BUILD_EPOCH=(\d+)u', flags).group(1))
    rp_release = re.search(r'PORT_RELEASE_BYTES=([^\s]+)', flags).group(1)
    if c3_version != version or rp_release != version.replace('.', ','):
        raise ValueError('rebuild both boards for VERSION before bundling')
    c3 = (ROOT/'dist/esp32-c3/tesla_port_c3.tpfw').read_bytes()
    rp = (ROOT/'dist/rp2350-ota/tesla_port_rp2350.tpfw').read_bytes()
    encoded = bytes(map(int, re.search(r'dashboard_gz\[\] PROGMEM = \{([^}]+)\}', generated).group(1).split(',')))
    if encoded not in c3 or struct.pack('<I', rp_build) not in rp:
        raise ValueError('build metadata does not match artifacts')
    destination = ROOT/f'dist/tesla-can-v{version}.tpbundle'
    destination.write_bytes(package(c3, rp, version, c3_build, rp_build))
    print(destination)
    print(unpack(destination.read_bytes())[0])


if __name__ == '__main__':
    main()
