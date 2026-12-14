import csv
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
from feature_replay import frames

class ReplayTests(unittest.TestCase):
    def write(self, directory, text):
        path = Path(directory)/'sample.csv';path.write_text(text);return path

    def fixture(self):
        out = io.StringIO();writer = csv.writer(out)
        writer.writerow(['timestamp_ms','bus','id','flags','dlc','data'])
        for now in range(100, 2200, 100):
            writer.writerow([now,1,'0x399',0,8,'0500000000840100'])
            writer.writerow([now,1,'0x24a',0,8,'0000000000000002'])
        return out.getvalue()

    def run_replay(self, path, *extra):
        return subprocess.run([sys.executable,str(ROOT/'tools/feature_replay.py'),str(path),
                               '--vehicle','highland','--turn','stalkless','--delay-ms','500',
                               '--stabilize-seconds','1',*extra],capture_output=True,text=True,timeout=10)

    def test_default_off_and_explicit_preview(self):
        with tempfile.TemporaryDirectory() as directory:
            path = self.write(directory,self.fixture())
            off = self.run_replay(path);self.assertEqual(off.returncode,0,off.stderr)
            self.assertTrue(all(not json.loads(x)['would_signal'] for x in off.stdout.splitlines()))
            preview = self.run_replay(path,'--preview-auto-blinker')
            self.assertEqual(preview.returncode,0,preview.stderr)
            decisions = [json.loads(x) for x in preview.stdout.splitlines() if json.loads(x)['would_signal']]
            self.assertEqual([(x['timestamp_ms'],x['would_signal']) for x in decisions],[(1600,1)])

    def test_malformed_csv_rejected(self):
        for text in ('timestamp_ms,bus,id,flags,dlc,data,data\n1,1,0x399,0,8,00,00\n',
                     'timestamp_ms,bus,id,flags,dlc,data\n1,3,0x399,0,8,0500000000840100\n',
                     'timestamp_ms,bus,id,flags,dlc,data\n1,1,0x399,0,8,00\n',
                     'timestamp_ms,bus,id,flags,dlc,data\n1,1,0x399,0,8,0500000000840100,extra\n'):
            with self.subTest(text=text), tempfile.TemporaryDirectory() as directory:
                path = self.write(directory,text)
                with self.assertRaises(ValueError):list(frames(path))

    def test_timestamp_reset_and_wrap(self):
        with tempfile.TemporaryDirectory() as directory:
            path = self.write(directory,'timestamp_ms,bus,id,flags,dlc,data\n4294967280,0,0x123,0,0,\n16,0,0x123,0,0,\n5,0,0x123,0,0,\n')
            result = self.run_replay(path)
            self.assertEqual(result.returncode,0,result.stderr)
            self.assertEqual([json.loads(x)['session_reset'] for x in result.stdout.splitlines()],[False,False,True])

if __name__ == '__main__':unittest.main()
