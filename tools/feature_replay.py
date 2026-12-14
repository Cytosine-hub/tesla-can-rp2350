#!/usr/bin/env python3
"""Replay sampled CSV through native policy code. Never opens a device or sends CAN."""
import argparse
import csv
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
MODELS = {'yl': 1, 'juniper': 2, 'legacy-y': 3, 'highland': 4, 'legacy-3': 5}

def frames(path):
    csv.field_size_limit(4096)
    with Path(path).open(newline='', encoding='utf-8-sig') as stream:
        reader = csv.DictReader(stream)
        required = {'timestamp_ms', 'bus', 'id', 'flags', 'dlc', 'data'}
        if len(reader.fieldnames or []) != len(required) or set(reader.fieldnames or []) != required:
            raise ValueError('CSV columns must be timestamp_ms,bus,id,flags,dlc,data')
        for line, row in enumerate(reader, 2):
            try:
                if None in row: raise ValueError('extra CSV column')
                timestamp, bus, flags, dlc = (int(row[k]) for k in ('timestamp_ms','bus','flags','dlc'))
                can_id = int(row['id'], 16 if row['id'].lower().startswith('0x') else 10)
                data = bytes.fromhex(row['data'])
                if not (0 <= timestamp <= 0xffffffff and 0 <= bus < 3 and 0 <= flags <= 3 and 0 <= dlc <= 8):
                    raise ValueError('frame range')
                if len(data) != dlc or not 0 <= can_id <= (0x1fffffff if flags & 1 else 0x7ff):
                    raise ValueError('frame shape')
                yield f'{timestamp} {bus} {can_id} {flags} {dlc} 1 {data.hex() or "-"}\n'
            except (TypeError, ValueError, AttributeError) as error:
                raise ValueError(f'invalid CSV frame on line {line}: {error}') from error

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('csv')
    parser.add_argument('--vehicle', required=True, choices=MODELS)
    parser.add_argument('--turn', choices=['stalk', 'stalkless'])
    parser.add_argument('--buses', nargs=3, type=int, metavar=('A','B','EXTRA'))
    parser.add_argument('--preview-auto-blinker', action='store_true')
    parser.add_argument('--delay-ms', type=int, default=2000)
    parser.add_argument('--stabilize-seconds', type=int, default=10)
    args = parser.parse_args()
    if args.vehicle == 'highland' and args.turn is None:
        parser.error('Highland requires explicit --turn stalk or --turn stalkless')
    buses = args.buses or ([2,0,1] if args.vehicle == 'yl' else [0,1,2])
    if sorted(buses) != [0,1,2] or not 0 <= args.delay_ms <= 30000 or not 1 <= args.stabilize_seconds <= 20:
        parser.error('invalid bus map or timing configuration')
    executable = ROOT/'build-host/feature_replay'
    if not executable.exists(): parser.error('run python3 tools/check.py first')
    turn = 2 if args.turn == 'stalkless' else 1
    command = [str(executable),str(MODELS[args.vehicle]),str(turn),*map(str,buses),
               str(int(args.preview_auto_blinker)),str(args.delay_ms),str(args.stabilize_seconds)]
    process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                               stderr=subprocess.PIPE, text=True)
    try:
        for frame in frames(args.csv):
            process.stdin.write(frame);process.stdin.flush()
            output = process.stdout.readline()
            if not output: raise ValueError('native replay stopped: '+process.stderr.read().strip())
            print(output, end='')
        process.stdin.close()
        code = process.wait(timeout=5)
        if code: raise ValueError(process.stderr.read().strip())
    except (ValueError, OSError, csv.Error, subprocess.TimeoutExpired) as error:
        print(str(error), file=sys.stderr);return 1
    finally:
        if process.poll() is None:
            process.terminate()
            try: process.wait(timeout=5)
            except subprocess.TimeoutExpired: process.kill();process.wait()
        process.stdout.close();process.stderr.close()
        if not process.stdin.closed: process.stdin.close()
    return 0

if __name__ == '__main__': sys.exit(main())
