#!/usr/bin/env python3
"""Native, protocol, API and pinned-source checks. No devices are opened."""
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
root = Path(__file__).resolve().parents[1]
def run(*args): subprocess.run(args, cwd=root, check=True)
manifest = json.loads((root / 'third_party/manifest.json').read_text())
for dependency in manifest['dependencies']:
    for name, expected in dependency['files'].items():
        path = root / 'third_party' / dependency['name'] / name
        if hashlib.sha256(path.read_bytes()).hexdigest() != expected:
            raise SystemExit(f'Vendored source changed: {path}')
print('Pinned upstream hashes verified', flush=True)
run(sys.executable, 'tools/generate_business_fields.py', '--check')
run(sys.executable, 'tools/generate_advanced_fields.py', '--check')
run(sys.executable, 'tools/audit_upstream.py')
run('cmake', '-S', '.', '-B', 'build-host', '-DCMAKE_BUILD_TYPE=Debug')
run('cmake', '--build', 'build-host', '--parallel', '4')
run('ctest', '--test-dir', 'build-host', '--output-on-failure')
run(sys.executable, '-m', 'unittest', 'discover', '-s', 'tests', '-p', 'test_*.py', '-v')
html = (root / 'web/index.html').read_text()
script = re.search(r'<script>(.*?)</script>', html, re.S).group(1)
with tempfile.TemporaryDirectory(prefix='tesla-port-check-') as directory:
    path = Path(directory) / 'dashboard.js'; path.write_text(script)
    run('node', '--check', str(path))
print('All offline checks passed')
