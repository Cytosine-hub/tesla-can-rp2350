#!/usr/bin/env python3
"""Inspect/control RP2350's binary USB CDC endpoint from macOS/Linux."""
import argparse
import json
import time
from dashboard import SerialBackend

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port', required=True, help='/dev/cu.usbmodem... (RP2350, not USB-CAN)')
    parser.add_argument('operation', choices=['status', 'watch', 'silent', 'disable', 'bench', 'test', 'capture-on', 'capture-off', 'bitrate', 'profile'])
    parser.add_argument('--bus', type=int, default=0); parser.add_argument('--value', type=int)
    args = parser.parse_args(); backend = SerialBackend(args.port)
    try:
        deadline = time.monotonic() + 3
        while not backend.status()['linked'] and time.monotonic() < deadline: time.sleep(.05)
        if not backend.status()['linked']: raise SystemExit('No valid RP2350 status received in 3 seconds')
        if args.operation == 'watch':
            while True: print(json.dumps(backend.status(), ensure_ascii=False)); time.sleep(.5)
        if args.operation == 'status': print(json.dumps(backend.status(), indent=2, ensure_ascii=False)); return
        mapping = {'silent': (2, 1), 'disable': (2, 0), 'bench': (2, 2), 'test': (5, 0),
                   'capture-on': (4, 1), 'capture-off': (4, 0), 'bitrate': (3, args.value), 'profile': (6, args.value)}
        op, value = mapping[args.operation]
        if value is None: parser.error('--value is required for bitrate/profile')
        code, result = backend.transact(op, args.bus, value)
        print(json.dumps(result));
        if code != 200: raise SystemExit(1)
    except KeyboardInterrupt: pass
    finally: backend.close()

if __name__ == '__main__': main()
