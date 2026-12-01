#!/usr/bin/env python3
"""Serve the firmware dashboard against an explicit simulator or RP2350 USB."""
import argparse
from collections import deque
import copy
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import struct
import threading
import time
from urllib.parse import parse_qs, urlsplit
from protocol import Decoder, STATUS, RESULT, FRAME, command, encode, decode_status, decode_frame

ROOT = Path(__file__).resolve().parents[1]

def empty_status():
    return dict(boot_id=0, uptime_ms=0, link_errors=0, stream_dropped=0, bench_jumper=False,
                capture=False, profile=0, ap_valid=False, speed_valid=False, ap_state=255,
                hands_on=255, noa_phase=0, speed_kph=0,
                buses=[dict(index=b, mode=1, bitrate=500000, rx=0, tx=0, errors=0,
                            dropped=0, last_rx_age_ms=None, last_id=0, epoch=1) for b in range(3)])

class Simulator:
    def __init__(self, bench_jumper=False):
        self.start = time.monotonic(); self.state = empty_status(); self.lock = threading.Lock()
        self.state['boot_id'] = 23500001; self.state['bench_jumper'] = bench_jumper
        self.frames = deque(maxlen=32); self.test_at = [None] * 3

    def status(self):
        with self.lock:
            now = int((time.monotonic() - self.start) * 1000)
            self.state['uptime_ms'] = now
            for bus in self.state['buses']:
                if bus['mode']:
                    bus.update(rx=now // (10 + bus['index'] * 7), last_rx_age_ms=0, last_id=0x700 + bus['index'])
            out = copy.deepcopy(self.state)
        out.update(simulation=True, linked=True, status_age_ms=0, ssid='本机模拟器', version='0.1.0', c3_link_errors=0)
        return out

    def samples(self):
        with self.lock:
            if self.state['capture']:
                now = int((time.monotonic() - self.start) * 1000)
                for bus in self.state['buses']:
                    if bus['mode']:
                        self.frames.append(dict(bus=bus['index'], id=0x700+bus['index'], dlc=8, flags=0,
                                                timestamp_ms=now, data='54435200' + (now & 0xffffffff).to_bytes(4, 'little').hex().upper()))
            return list(self.frames)

    def transact(self, op, bus, argument):
        command(0, op, bus, argument)  # same strict range checks as native firmware
        with self.lock:
            state = self.state; code = 0
            if op == 2:
                if argument == 2 and not state['bench_jumper']:
                    code = 2
                else:
                    state['buses'][bus]['mode'] = argument; state['buses'][bus]['epoch'] += 1
                    self.test_at[bus] = None
            elif op == 3:
                state['buses'][bus]['bitrate'] = argument; state['buses'][bus]['epoch'] += 1
            elif op == 4:
                state['capture'] = bool(argument)
            elif op == 6:
                state['profile'] = argument
            elif op == 5:
                now = time.monotonic()
                if not state['bench_jumper']: code = 2
                elif state['buses'][bus]['mode'] != 2: code = 4
                elif self.test_at[bus] is not None and now - self.test_at[bus] < .1: code = 5
                else:
                    self.test_at[bus] = now; state['buses'][bus]['tx'] += 1
            return 200 if code == 0 else 409, dict(ok=code == 0, code=code)

    def close(self):
        pass

class SerialBackend:
    def __init__(self, device):
        import serial
        self.serial = serial.Serial(device, 921600, timeout=.05, write_timeout=.2)
        self.lock = threading.Lock(); self.command_lock = threading.Lock(); self.decoder = Decoder()
        self.state = empty_status(); self.frames = deque(maxlen=32); self.last_status = None
        self.sequence = 0; self.results = {}; self.running = True; self.failure = None
        self.worker = threading.Thread(target=self.receive, daemon=True); self.worker.start()

    def receive(self):
        try:
            while self.running:
                for packet in self.decoder.feed(self.serial.read(4096)):
                    try:
                        if packet.kind == STATUS:
                            status = decode_status(packet.payload)
                            with self.lock:
                                if status['boot_id'] != self.state['boot_id']: self.frames.clear()
                                self.state = status; self.last_status = time.monotonic()
                        elif packet.kind == FRAME:
                            frame = decode_frame(packet.payload)
                            with self.lock: self.frames.append(frame)
                        elif packet.kind == RESULT and len(packet.payload) == 1 and packet.payload[0] <= 6:
                            with self.lock:
                                self.results[packet.sequence] = packet.payload[0]
                                if len(self.results) > 32: self.results.pop(next(iter(self.results)))
                    except ValueError:
                        self.decoder.errors += 1
        except Exception as error:
            self.failure = str(error); self.running = False

    def status(self):
        with self.lock:
            out = copy.deepcopy(self.state)
            age = None if self.last_status is None else int((time.monotonic() - self.last_status) * 1000)
        out.update(simulation=False, linked=self.running and age is not None and age <= 1500,
                   status_age_ms=age, ssid='Mac USB 直连', version='0.1.0', c3_link_errors=self.decoder.errors)
        return out

    def samples(self):
        with self.lock: return list(self.frames)

    def transact(self, op, bus, argument):
        command(0, op, bus, argument)
        with self.command_lock:
            if not self.status()['linked']: return 503, dict(error='rp2350_offline')
            self.sequence = (self.sequence + 1) & 65535
            with self.lock: self.results.pop(self.sequence, None)
            try:
                wire = encode(command(self.sequence, op, bus, argument))
                if self.serial.write(wire) != len(wire): raise OSError('partial write')
            except Exception:
                return 503, dict(error='serial_write_failed')
            deadline = time.monotonic() + .6
            while time.monotonic() < deadline:
                with self.lock: code = self.results.pop(self.sequence, None)
                if code is not None: return (200 if code == 0 else 409), dict(ok=code == 0, code=code)
                time.sleep(.005)
            return 504, dict(error='rp2350_timeout')

    def close(self):
        self.running = False; self.worker.join(timeout=.3); self.serial.close()

def create_server(backend, port=8080):
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def respond(self, code, value, content_type='application/json'):
            data = value if isinstance(value, bytes) else json.dumps(value, ensure_ascii=False).encode()
            self.send_response(code); self.send_header('Content-Type', content_type)
            self.send_header('Cache-Control', 'no-store'); self.send_header('Content-Length', str(len(data)))
            self.end_headers(); self.wfile.write(data)

        def do_GET(self):
            path = urlsplit(self.path).path
            if path == '/': self.respond(200, (ROOT / 'web/index.html').read_bytes(), 'text/html; charset=utf-8')
            elif path == '/api/status': self.respond(200, backend.status())
            elif path == '/api/frames': self.respond(200, backend.samples())
            else: self.respond(404, dict(error='not_found'))

        def do_POST(self):
            if self.path != '/api/command': return self.respond(404, dict(error='not_found'))
            host = self.headers.get('Host', '')
            allowed = {f'127.0.0.1:{self.server.server_port}', f'localhost:{self.server.server_port}'}
            if host not in allowed or self.headers.get('Origin', 'http://' + host) != 'http://' + host:
                return self.respond(403, dict(error='origin'))
            try:
                size = int(self.headers.get('Content-Length', '0'))
                if size < 1 or size > 128: raise ValueError()
                fields = parse_qs(self.rfile.read(size).decode('ascii'), strict_parsing=True)
                if set(fields) != {'op', 'bus', 'argument'} or any(len(v) != 1 for v in fields.values()): raise ValueError()
                raw = [fields[key][0] for key in ('op', 'bus', 'argument')]
                if any(not v.isascii() or not v.isdigit() or len(v) > 10 for v in raw): raise ValueError()
                code, result = backend.transact(*(int(v) for v in raw))
                self.respond(code, result)
            except (ValueError, UnicodeError, struct.error):
                self.respond(400, dict(error='invalid_command'))

    return ThreadingHTTPServer(('127.0.0.1', port), Handler)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    choice = parser.add_mutually_exclusive_group(required=True)
    choice.add_argument('--simulate', action='store_true'); choice.add_argument('--serial', metavar='DEVICE')
    parser.add_argument('--bench-jumper', action='store_true', help='simulator only: simulate installed physical jumper')
    parser.add_argument('--port', type=int, default=8080)
    args = parser.parse_args()
    if args.bench_jumper and not args.simulate: parser.error('--bench-jumper only works with --simulate')
    backend = Simulator(args.bench_jumper) if args.simulate else SerialBackend(args.serial)
    server = create_server(backend, args.port)
    print(f"{'SIMULATION (no hardware)' if args.simulate else 'RP2350 USB'}: http://127.0.0.1:{server.server_port}", flush=True)
    try: server.serve_forever()
    except KeyboardInterrupt: pass
    finally: server.server_close(); backend.close()

if __name__ == '__main__': main()
