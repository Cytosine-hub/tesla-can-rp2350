#!/usr/bin/env python3
"""Cache the pinned official source archive, verifying SHA-256 before use."""
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
ROOT=Path(__file__).resolve().parents[1]
def main():
    metadata=json.loads((ROOT/'tools/nimble_source.json').read_text())
    target=ROOT/'.deps'/metadata['archive']
    def valid(path):return path.exists() and hashlib.sha256(path.read_bytes()).hexdigest()==metadata['sha256']
    if valid(target):return
    if target.exists():raise SystemExit('NimBLE archive hash mismatch: '+str(target))
    target.parent.mkdir(exist_ok=True)
    if not metadata['url'].startswith('https://codeload.github.com/h2zero/NimBLE-Arduino/'):raise SystemExit('Unexpected dependency source')
    with tempfile.TemporaryDirectory(dir=target.parent,prefix='nimble-download-') as directory:
        incoming=Path(directory)/'source.tar.gz'
        subprocess.run(['curl','-fL','--retry','1','--connect-timeout','8','--max-time','60',metadata['url'],'-o',str(incoming)],check=True)
        if not valid(incoming):raise SystemExit('Downloaded NimBLE source does not match pinned SHA-256')
        incoming.replace(target)
if __name__=='__main__':main()
