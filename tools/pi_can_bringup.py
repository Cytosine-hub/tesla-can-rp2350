#!/usr/bin/env python3
"""Bounded, fixed-frame RP2350 CAN0/peak_usb bench diagnostic (Linux, stdlib).

Default is read-only. --test requires the physical GP22 permit and explicit
--isolated-bench. No firmware flashing, arbitrary CAN payload, or C3 access.
JSON lines on stdout are the complete evidence, including cleanup verification.
"""
import argparse
import datetime
import fcntl
import json
import os
import select
import signal
import socket
import struct
import subprocess
import termios
import time
import zlib

PORT = '/dev/serial/by-id/usb-Tesla_CAN_RP2350_Three-bus_CAN_bench_bridge_0A96D97B5F6F9A86-if00'


def emit(event, **fields):
    print(json.dumps(dict(at=datetime.datetime.now(datetime.timezone.utc).isoformat(),
                          event=event, **fields)), flush=True)


def run(*args, privileged=False, input=None):
    result = subprocess.run((['sudo', '-n'] if privileged else []) + list(args),
                            input=input, text=True, capture_output=True, timeout=5)
    if result.returncode:
        raise RuntimeError(f'{args}: {result.stderr.strip()}')
    return result.stdout


def link():
    return json.loads(run('ip', '-json', '-details', '-statistics', 'link', 'show', 'can0'))[0]


def wire(sequence, op, bus, argument):
    raw = struct.pack('<BBHHBBI', 1, 2, sequence, 6, op, bus, argument)
    raw += struct.pack('<I', zlib.crc32(raw))
    out = bytearray([0]); start = 0; code = 1
    for value in raw:
        if value == 0:
            out[start] = code; start = len(out); out.append(0); code = 1
        else:
            out.append(value); code += 1
            if code == 255:
                out[start] = code; start = len(out); out.append(0); code = 1
    out[start] = code
    return bytes(out) + b'\0'


def unpack(encoded):
    raw = bytearray(); offset = 0
    while offset < len(encoded):
        code = encoded[offset]; offset += 1
        if not code or offset + code - 1 > len(encoded):
            raise ValueError('COBS')
        raw.extend(encoded[offset:offset + code - 1]); offset += code - 1
        if code < 255 and offset < len(encoded):
            raw.append(0)
    if len(raw) < 10:
        raise ValueError('short')
    version, kind, seq, size = struct.unpack_from('<BBHH', raw)
    if version != 1 or not 1 <= kind <= 8 or size > 256 or len(raw) != size + 10:
        raise ValueError('header')
    if zlib.crc32(raw[:-4]) != struct.unpack_from('<I', raw, len(raw) - 4)[0]:
        raise ValueError('CRC')
    return kind, seq, bytes(raw[6:-4])


def status(payload):
    if len(payload) != 127:
        raise ValueError('status length')
    boot, uptime, errors, dropped = struct.unpack_from('<4I', payload)
    buses = []
    for index in range(3):
        values = struct.unpack_from('<B8I', payload, 28 + 33 * index)
        buses.append(dict(zip(('mode', 'bitrate', 'rx', 'tx', 'errors', 'dropped',
                               'last_rx_age_ms', 'last_id', 'epoch'), values)))
    return dict(boot_id=boot, uptime_ms=uptime, link_errors=errors,
                stream_dropped=dropped, bench_jumper=bool(payload[16]),
                capture=bool(payload[17]), buses=buses)


class RP:
    def __init__(self):
        self.fd = os.open(PORT, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        fcntl.flock(self.fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        fcntl.ioctl(self.fd, termios.TIOCEXCL)
        self.original = termios.tcgetattr(self.fd)
        attrs = termios.tcgetattr(self.fd)
        attrs[0] = attrs[1] = attrs[3] = 0
        attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        attrs[4] = attrs[5] = termios.B115200
        attrs[6][termios.VMIN] = 0; attrs[6][termios.VTIME] = 0
        termios.tcsetattr(self.fd, termios.TCSANOW, attrs)
        self.buffer = bytearray(); self.sequence = 42000
        self.latest = None; self.frames = []; self.errors = 0

    def poll(self, duration):
        packets = []; deadline = time.monotonic() + duration
        while time.monotonic() < deadline:
            ready, _, _ = select.select([self.fd], [], [], max(0, deadline-time.monotonic()))
            if not ready:
                break
            chunk = os.read(self.fd, 4096)
            if not chunk:
                raise RuntimeError('RP2350 disconnected')
            self.buffer.extend(chunk)
            while 0 in self.buffer:
                end = self.buffer.index(0); encoded = self.buffer[:end]
                del self.buffer[:end+1]
                if not encoded:
                    continue
                try:
                    packet = unpack(encoded)
                    packets.append(packet)
                    kind, seq, payload = packet
                    if kind == 1:
                        self.latest = status(payload)
                    if kind == 4 and len(payload) == 19:
                        bus, dlc, flags, can_id, at, data = struct.unpack('<BBBII8s', payload)
                        frame = dict(bus=bus, dlc=dlc, flags=flags, id=can_id,
                                     timestamp_ms=at, data=data[:dlc].hex())
                        self.frames.append(frame); emit('rp_frame', **frame)
                except ValueError as error:
                    self.errors += 1; emit('decode_error', reason=str(error))
            if len(self.buffer) > 269:
                self.buffer.clear(); self.errors += 1
        return packets

    def command(self, op, bus=0, argument=0):
        # Restrict this diagnostic even if called from another script.
        if not (op in (1, 7) and bus == argument == 0 or
                op == 2 and bus == 0 and argument in (1, 2) or
                op == 3 and bus == 0 and argument in (125000, 250000, 500000, 1000000) or
                op == 4 and bus == 0 and argument in (0, 1) or
                op == 5 and bus == argument == 0):
            raise ValueError('command outside CAN0 bench allowlist')
        self.sequence += 1
        os.write(self.fd, wire(self.sequence, op, bus, argument))
        packets = self.poll(.65)
        ack = [p[2][0] for p in packets if p[0] == 3 and p[1] == self.sequence and len(p[2]) == 1]
        emit('command', op=op, bus=bus, argument=argument, sequence=self.sequence, ack=ack)
        if ack != [0]:
            raise RuntimeError(f'command {op} not acknowledged OK: {ack}')
        for kind, seq, payload in packets:
            if kind == 5 and seq == self.sequence:
                if len(payload) != 58 or payload[0] != 1:
                    raise ValueError('diagnostic schema')
                names = ('uart_baud', 'uart_rx_bytes', 'uart_good', 'uart_malformed',
                         'uart_crc_errors', 'uart_overflow', 'uart_framing_errors',
                         'uart_parity_errors', 'uart_breaks', 'uart_overruns', 'usb_good',
                         'usb_malformed', 'usb_crc_errors', 'usb_overflow')
                emit('diagnostics', **dict(zip(names, struct.unpack_from('<14I', payload, 1))))

    def snapshot(self, label):
        self.latest = None; self.command(1)
        if self.latest is None:
            raise RuntimeError('no fresh status')
        emit(label, **self.latest)
        return self.latest

    def close(self):
        termios.tcsetattr(self.fd, termios.TCSANOW, self.original)
        fcntl.ioctl(self.fd, termios.TIOCNXCL)
        os.close(self.fd)


def restore_linux(initial, driver, device):
    run('ip', 'link', 'set', 'can0', 'down', privileged=True)
    info = initial['linkinfo']['info_data']
    timing = info.get('bittiming')
    if not timing:
        # A newly plugged, never-configured controller has no timing to restore.
        # Rebind only this verified peak_usb interface, not a USB hub or module.
        if driver != '/sys/bus/usb/drivers/peak_usb' or device != '3-2:1.0':
            raise RuntimeError('refusing unexpected USB rebind target')
        for action in ('unbind', 'bind'):
            run('tee', f'{driver}/{action}', privileged=True, input=device)
        for _ in range(20):
            if os.path.exists('/sys/class/net/can0'):
                break
            time.sleep(.05)
    else:
        options = ['ip', 'link', 'set', 'can0', 'type', 'can', 'bitrate', str(timing['bitrate']),
                   'sample-point', str(timing['sample_point']), 'sjw', str(timing['sjw']),
                   'restart-ms', str(info.get('restart_ms', 0))]
        active = info.get('ctrlmode', [])
        for name, flag in (('loopback', 'LOOPBACK'), ('listen-only', 'LISTEN-ONLY'),
                           ('triple-sampling', 'TRIPLE-SAMPLING'), ('one-shot', 'ONE-SHOT')):
            options.extend((name, 'on' if flag in active else 'off'))
        run(*options, privileged=True)
        if 'UP' in initial['flags']:
            run('ip', 'link', 'set', 'can0', 'up', privileged=True)
    final = link(); emit('linux_restored', state=final)
    restored = final['linkinfo']['info_data']
    if ('UP' in final['flags']) != ('UP' in initial['flags']):
        raise RuntimeError('Linux interface UP/DOWN restoration mismatch')
    if restored.get('bittiming') != info.get('bittiming'):
        raise RuntimeError('Linux bit timing restoration mismatch')
    if set(restored.get('ctrlmode', [])) != set(info.get('ctrlmode', [])):
        raise RuntimeError('Linux controller mode restoration mismatch')
    if restored.get('restart_ms', 0) != info.get('restart_ms', 0):
        raise RuntimeError('Linux restart setting restoration mismatch')
    return final


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--test', action='store_true')
    parser.add_argument('--isolated-bench', action='store_true')
    parser.add_argument('--one-shot', action='store_true', help='optional controller one-shot mode')
    parser.add_argument('--bitrate', type=int, choices=(125000, 250000, 500000, 1000000), default=500000)
    args = parser.parse_args()
    if args.test and not args.isolated_bench:
        parser.error('--test requires --isolated-bench')
    initial = link(); emit('linux_initial', state=initial)
    driver = os.path.realpath('/sys/class/net/can0/device/driver')
    device = os.path.basename(os.path.realpath('/sys/class/net/can0/device'))
    if driver != '/sys/bus/usb/drivers/peak_usb':
        raise RuntimeError('can0 is not the expected peak_usb adapter')
    rp = RP(); modified = False; linux_modified = False; can = None
    try:
        before = rp.snapshot('rp_initial'); rp.command(7)
        if not args.test:
            return
        if not before['bench_jumper']:
            raise RuntimeError('GP22 physical bench permit absent; no test performed')
        if before['capture'] or any(b['mode'] != 1 for b in before['buses']):
            raise RuntimeError('expected baseline: all Silent, capture off')
        if 'UP' in initial['flags']:
            raise RuntimeError('refusing to alter an already active CAN interface')
        modified = True
        if before['buses'][0]['bitrate'] != args.bitrate:
            rp.command(3, argument=args.bitrate)
        linux_modified = True
        run('ip', 'link', 'set', 'can0', 'type', 'can', 'bitrate', str(args.bitrate),
            'sample-point', '0.875' if args.bitrate != 1000000 else '0.75',
            'restart-ms', '0', 'loopback', 'off', 'listen-only', 'off',
            'triple-sampling', 'off', 'one-shot', 'on' if args.one_shot else 'off', privileged=True)
        run('ip', 'link', 'set', 'can0', 'up', privileged=True)
        emit('linux_configured', state=link())
        can = socket.socket(socket.PF_CAN, socket.SOCK_RAW, socket.CAN_RAW)
        can.setsockopt(socket.SOL_CAN_RAW, socket.CAN_RAW_LOOPBACK, 0)
        can.setsockopt(socket.SOL_CAN_RAW, socket.CAN_RAW_RECV_OWN_MSGS, 0)
        can.setsockopt(socket.SOL_CAN_RAW, socket.CAN_RAW_ERR_FILTER, struct.pack('=I', 0x1fffffff))
        can.bind(('can0',)); can.setblocking(False)
        rp.command(4, argument=1); rp.command(2, argument=2)
        baseline = rp.snapshot('rp_test_baseline')
        raw = struct.pack('=IB3x8s', 0x710, 8, bytes.fromhex('5445535400000000'))
        emit('linux_submit_fixed', bytes=can.send(raw), id=0x710,
             data='5445535400000000', local_loopback=False, one_shot=args.one_shot)
        rp.poll(.7); rp.snapshot('rp_after_linux_tx')
        # Only one firmware fixed-frame request. Time in Bench stays bounded.
        rp.command(5)
        # Stop firmware retransmission promptly; captured frames remain queued
        # in SocketCAN, and cumulative TX/RX/error counters survive mode changes.
        rp.command(2, argument=1)
        deadline = time.monotonic() + .7
        received = []
        while time.monotonic() < deadline:
            ready, _, _ = select.select([can], [], [], max(0, deadline-time.monotonic()))
            if not ready:
                break
            raw, address = can.recvfrom(16)
            can_id, dlc, data = struct.unpack('=IB3x8s', raw)
            frame = dict(id=can_id, dlc=dlc, data=data[:min(dlc, 8)].hex())
            received.append(frame); emit('linux_receive', **frame)
        after = rp.snapshot('rp_after_rp_tx')
        emit('test_result', linux_rx_700=any(f['id'] == 0x700 for f in received),
             rp_sample_710=any(f['bus'] == 0 and f['id'] == 0x710 and
                               f['data'] == '5445535400000000' for f in rp.frames),
             rp_rx_delta=after['buses'][0]['rx']-baseline['buses'][0]['rx'],
             rp_tx_delta=after['buses'][0]['tx']-baseline['buses'][0]['tx'],
             rp_errors_delta=after['buses'][0]['errors']-baseline['buses'][0]['errors'])
        emit('linux_after_test', state=link())
    finally:
        cleanup_errors = []
        if modified:
            for op, arg in ((2, 1), (4, 0), (3, before['buses'][0]['bitrate'])):
                try:
                    rp.command(op, argument=arg)
                except Exception as error:
                    cleanup_errors.append(str(error))
            try:
                final = rp.snapshot('rp_restored'); rp.command(7)
                if (final['capture'] or any(b['mode'] != 1 for b in final['buses']) or
                        final['buses'][0]['bitrate'] != before['buses'][0]['bitrate']):
                    cleanup_errors.append('RP restoration verification failed')
                for index in (1, 2):
                    if final['buses'][index] != before['buses'][index]:
                        cleanup_errors.append(f'untouched CAN{index} state changed')
            except Exception as error:
                cleanup_errors.append(str(error))
        if can:
            can.close()
        if linux_modified:
            try:
                restore_linux(initial, driver, device)
            except Exception as error:
                cleanup_errors.append(str(error))
        rp.close()
        emit('cleanup', errors=cleanup_errors, protocol_decode_errors=rp.errors)
        if cleanup_errors:
            raise RuntimeError('cleanup incomplete: ' + '; '.join(cleanup_errors))


if __name__ == '__main__':
    signal.signal(signal.SIGTERM, lambda *_: (_ for _ in ()).throw(KeyboardInterrupt()))
    main()
