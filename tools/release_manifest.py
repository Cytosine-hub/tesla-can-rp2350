#!/usr/bin/env python3
"""Record final local artifacts and their exact build-source snapshot; no devices."""
import argparse
import datetime
import hashlib
import json
from pathlib import Path
import subprocess
import zipfile
from firmware_version import VERSION
ROOT=Path(__file__).resolve().parents[1]
ARTIFACTS=['dist/rp2350/tesla_can_rp2350.uf2','dist/rp2350/tesla_can_rp2350.elf','dist/rp2350-ota/partition_installer.uf2','dist/rp2350-ota/tesla_can_rp2350.uf2','dist/rp2350-ota/tesla_can_rp2350.elf','dist/rp2350-ota/tesla_port_rp2350.tpfw','dist/esp32-c3/firmware.bin','dist/esp32-c3/tesla_port_c3_full.bin','dist/esp32-c3/tesla_port_c3.tpfw']
MANIFEST=ROOT/'dist/release-manifest.json'
ARTIFACTS.append(f'dist/tesla-can-v{VERSION}.tpbundle')
def entry(path):
    data=path.read_bytes();return dict(bytes=len(data),sha256=hashlib.sha256(data).hexdigest())
def sources():
    paths=[ROOT/'CMakeLists.txt', ROOT/'VERSION', ROOT/'firmware/rp2350/CMakeLists.txt']
    for directory in ('common','firmware','tools','third_party','web'):
        paths.extend(p for p in (ROOT/directory).rglob('*') if p.is_file() and '.pio' not in p.parts and '__pycache__' not in p.parts and p.suffix in ('.cpp','.c','.h','.hpp','.inc','.ini','.json','.sh','.py','.html'))
    return {str(p.relative_to(ROOT)):entry(p) for p in sorted(set(paths))}
def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--check',action='store_true');p.add_argument('--bundle',action='store_true');args=p.parse_args()
    if args.check:
        value=json.loads(MANIFEST.read_text())
        for name,expected in value['artifacts'].items():
            if entry(ROOT/name)!=expected:raise SystemExit('artifact changed: '+name)
        if sources()!=value['sources']:raise SystemExit('source snapshot changed; rebuild before updating manifest')
        print('Release artifact and source hashes verified');return
    value=dict(version=VERSION,created_utc=datetime.datetime.now(datetime.timezone.utc).isoformat(),git_base=subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip(),working_tree='uncommitted port snapshot; source hashes below identify the actual build inputs',validation=dict(hardware_flashed=False,new_hardware_validation=False),artifacts={name:entry(ROOT/name) for name in ARTIFACTS},sources=sources())
    MANIFEST.write_text(json.dumps(value,ensure_ascii=False,indent=2)+'\n')
    if args.bundle:
        destination=ROOT/f'dist/tesla-port-v{VERSION}-{datetime.date.today():%Y%m%d}.zip'
        names=ARTIFACTS+['dist/release-manifest.json','VERSION','README.md','docs/FLASHING.md','docs/PORTING.md','docs/OTA.md','docs/PROTOCOL.md','docs/VALIDATION_20261205_OFFLINE.md','docs/upstream_routes.json','THIRD_PARTY_NOTICES.md','third_party/manifest.json']
        names += [str(p.relative_to(ROOT)) for p in ROOT.glob('LICENSE*') if p.is_file()]
        with zipfile.ZipFile(destination,'w',zipfile.ZIP_DEFLATED) as out:
            for name in names:out.write(ROOT/name,name)
        print(str(destination));print(entry(destination))
if __name__=='__main__':main()
