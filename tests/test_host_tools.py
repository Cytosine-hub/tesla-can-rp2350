import http.client
import json
from pathlib import Path
import random
import queue
import struct
import subprocess
import sys
import threading
import time
import unittest
from unittest.mock import patch
from types import SimpleNamespace
from urllib.parse import urlencode
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from protocol import (Packet, Decoder, LINK_DIAGNOSTICS, encode, command,
                      decode_frame, decode_status, decode_link_diagnostics)
from dashboard import SerialBackend, Simulator, create_server, empty_status
from portctl import LINK_ERROR_COUNTERS, verify_link

class ProtocolTests(unittest.TestCase):
    def test_random_chunk_boundaries(self):
        rng = random.Random(2350)
        packets = [Packet(rng.randrange(1, 5), i, rng.randbytes(rng.randrange(257))) for i in range(1000)]
        wire = b''.join(map(encode, packets)); decoder = Decoder(); actual = []
        while wire:
            count = rng.randrange(1, 300); actual.extend(decoder.feed(wire[:count])); wire = wire[count:]
        self.assertEqual(actual, packets)

    def test_overflow_and_corruption(self):
        packet = command(1, 2, 0, 2); wire = encode(packet); decoder = Decoder()
        self.assertEqual(decoder.feed(b'\1' * 2000 + wire), [])
        self.assertEqual(decoder.feed(wire), [packet])
        broken = bytearray(wire); broken[-2] ^= 16
        self.assertEqual(decoder.feed(broken), []); self.assertGreater(decoder.errors, 1)

    def test_cpp_python_golden(self):
        executable = Path(__file__).resolve().parents[1] / 'build-host/port_tests'
        if not executable.exists(): self.fail('Build native tests first')
        golden = subprocess.check_output([str(executable), '--golden'], text=True).strip()
        self.assertEqual(encode(command(0x1234, 3, 2, 500000)).hex(), golden)

    def test_command_ranges(self):
        for args in [(2, 3, 0), (2, 0, 4), (3, 0, 1), (5, 0, 0x399), (6, 0, 5), (7, 1, 0), (7, 0, 1), (8, 1, 0), (9, 0, 0), (255, 0, 0)]:
            with self.assertRaises(ValueError): command(1, *args)
        self.assertEqual(command(1, 7).payload, struct.pack('<BBI', 7, 0, 0))
        self.assertEqual(command(1, 6, 0, 4).payload, struct.pack('<BBI', 6, 0, 4))

    def test_cpp_python_diagnostic_contract(self):
        executable = Path(__file__).resolve().parents[1] / 'build-host/port_tests'
        wire = bytes.fromhex(subprocess.check_output([str(executable), '--diagnostics-golden'], text=True))
        decoder = Decoder()
        self.assertEqual(decoder.feed(wire[:9]), [])
        packets = decoder.feed(wire[9:])
        self.assertEqual(len(packets), 1)
        packet = packets[0]
        self.assertEqual((packet.kind, packet.sequence), (LINK_DIAGNOSTICS, 77))
        self.assertEqual(decode_link_diagnostics(packet.payload), dict(
            uart_baud=923076, uart_rx_bytes=4, uart_good=3, uart_malformed=4,
            uart_crc_errors=5, uart_overflow=6, uart_framing_errors=1,
            uart_parity_errors=1, uart_breaks=1, uart_overruns=1,
            usb_good=7, usb_malformed=8, usb_crc_errors=9, usb_overflow=10,
            uart_rx_high=True))
        for payload in (packet.payload[:-1], b'\2'+packet.payload[1:], packet.payload[:-1]+b'\2'):
            with self.assertRaises(ValueError): decode_link_diagnostics(payload)

    def test_status_and_frame_contract(self):
        head = struct.pack('<IIII8Bi', 7, 100, 0, 0, 0, 0, 0, 0, 0, 255, 255, 0, -4000)
        payload = head + struct.pack('<B8I', 1, 500000, 0, 0, 0, 0, 0xffffffff, 0, 1) * 3
        self.assertEqual(decode_status(payload)['speed_kph'], -40)
        self.assertFalse(decode_status(payload)['gear_valid'])
        for gear in (1, 2, 3, 4):
            self.assertEqual(decode_status(payload+bytes([gear]))['gear'], gear)
            self.assertTrue(decode_status(payload+bytes([gear]))['gear_valid'])
        self.assertFalse(decode_status(payload+b'\xff')['gear_valid'])
        for gear in (0, 5, 254):
            with self.assertRaises(ValueError): decode_status(payload+bytes([gear]))
        self.assertIsNone(decode_status(payload)['buses'][0]['last_rx_age_ms'])
        frame = struct.pack('<BBBII8s', 2, 8, 0, 0x702, 100, b'TCR\2\0\0\0\0')
        self.assertEqual(decode_frame(frame)['id'], 0x702)
        with self.assertRaises(ValueError): decode_frame(bytes([3]) + frame[1:])

class HttpTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.backend = Simulator(); cls.server = create_server(cls.backend, 0)
        cls.thread = threading.Thread(target=cls.server.serve_forever, daemon=True); cls.thread.start()

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown(); cls.server.server_close(); cls.thread.join()

    def request(self, path, data=None, origin=None):
        client = http.client.HTTPConnection('127.0.0.1', self.server.server_port)
        headers = {'Content-Type': 'application/x-www-form-urlencoded'}
        if origin: headers['Origin'] = origin
        client.request('POST' if data is not None else 'GET', path, data, headers)
        response = client.getresponse(); body = response.read(); code = response.status; client.close()
        return code, body

    def test_dashboard_and_status(self):
        code, body = self.request('/'); self.assertEqual(code, 200); self.assertIn('RP2350 三路 CAN'.encode(), body)
        code, body = self.request('/api/status'); state = json.loads(body)
        self.assertTrue(state['simulation']); self.assertEqual(len(state['buses']), 3)

    def test_demo_route_is_opt_in_and_limited_to_dashboard(self):
        from ble_navigation import DemoNavigation
        with create_server(Simulator(), 0, DemoNavigation()) as server:
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            try:
                for screen in ('', 'home', 'devices', ''):
                    client = http.client.HTTPConnection('127.0.0.1', server.server_port, timeout=2)
                    client.request('GET', '/api/status', headers={'X-Dashboard-Screen': screen} if screen else {})
                    state = json.loads(client.getresponse().read())
                    client.close()
                    if screen == 'home':
                        self.assertEqual(state['navigation'], dict(active=True, km=9.6, minutes=20, arrival_percent=94))
                    else:
                        self.assertNotIn('navigation', state)
            finally:
                server.shutdown()
                thread.join()

    def test_bench_needs_physical_jumper(self):
        code, body = self.request('/api/command', urlencode(dict(op=2, bus=0, argument=2)))
        self.assertEqual(code, 409); self.assertEqual(json.loads(body)['code'], 2)

    def test_reject_invalid_and_cross_origin(self):
        for body in ['op=2&bus=3&argument=1', 'op=2&bus=0&argument=-1', 'op=5&bus=0&argument=921', 'op=2&op=5&bus=0&argument=0', 'op=7&bus=0&argument=0']:
            self.assertEqual(self.request('/api/command', body)[0], 400)
        self.assertEqual(self.request('/api/command', 'op=1&bus=0&argument=0', 'https://example.com')[0], 403)

    def test_capture_and_bitrate(self):
        self.assertEqual(self.request('/api/command', 'op=3&bus=2&argument=250000')[0], 200)
        self.assertEqual(self.request('/api/command', 'op=4&bus=0&argument=1')[0], 200)
        code, body = self.request('/api/frames'); self.assertEqual(code, 200); self.assertTrue(json.loads(body))

    def test_simulated_bench(self):
        backend = Simulator(bench_jumper=True)
        self.assertEqual(backend.system(op=14,argument=0,boot=backend.status()['boot_id'])[0],200)
        self.assertEqual(backend.transact(2, 1, 2)[0], 200)
        self.assertEqual(backend.transact(5, 1, 0)[0], 200)
        self.assertEqual(backend.transact(5, 1, 0)[1]['code'], 5)

    def test_global_silent_real_switch_without_jumper(self):
        backend=Simulator();boot=backend.status()['boot_id']
        self.assertFalse(backend.system()[1]['silent'])
        self.assertEqual([b['mode'] for b in backend.status()['buses']],[3,3,3])
        self.assertEqual(backend.system(op=14,argument=1,boot=boot)[0],200)
        self.assertTrue(backend.system()[1]['silent'])
        self.assertEqual(backend.transact(2,0,3)[1]['code'],4)
        self.assertEqual(backend.transact(2,2,0)[0],200)
        code,state=backend.system(op=14,argument=0,boot=boot)
        self.assertEqual(code,200);self.assertFalse(state['silent']);self.assertTrue(state['execution'])
        self.assertTrue(state['simulation']);self.assertTrue(state['vehicle_test_supported'])
        self.assertEqual([b['mode'] for b in backend.status()['buses']],[3,3,0])
        self.assertEqual(backend.transact(5,0,0)[1]['code'],2)
        self.assertEqual(backend.system(op=14,argument=1,boot=boot+1)[0],409)
        self.assertFalse(backend.system()[1]['silent'])
        self.assertEqual(backend.system(op=14,argument=1,boot=boot)[0],200)
        self.assertEqual([b['mode'] for b in backend.status()['buses']],[1,1,0])
        self.assertFalse(backend.system()[1]['execution'])

class DiagnosticTransportTests(unittest.TestCase):
    def test_usb_diagnostic_reply_and_stale_sequence(self):
        payload = b'\1' + struct.pack('<14I', 921600, *range(1, 14)) + b'\1'
        backend = None
        class SerialPeer:
            def __init__(self):
                self.incoming = queue.Queue()
                self.cleared_before_write = False
                self.only_stale = False
            def read(self, size):
                try: return self.incoming.get(timeout=.01)
                except queue.Empty: return b''
            def write(self, wire):
                request, = Decoder().feed(wire)
                self.cleared_before_write = backend.link_diagnostics is None
                # ACK and diagnostics can arrive in separate USB reads.
                self.incoming.put(encode(Packet(3, request.sequence, b'\0')))
                sequence = (request.sequence - 1) & 0xffff if self.only_stale else request.sequence
                self.incoming.put(encode(Packet(LINK_DIAGNOSTICS, sequence, payload)))
                return len(wire)
            def close(self): pass
        peer = SerialPeer()
        # Offline checks remain standard-library-only; no serial device or
        # installed pyserial package is required by this transport peer.
        with patch.dict(sys.modules, {'serial': SimpleNamespace(Serial=lambda *a, **k: peer)}):
            backend = SerialBackend('test-only')
        try:
            with backend.lock:
                backend.last_status = time.monotonic()
                backend.link_diagnostics = (1, {'stale': True})
            code, diagnostic = backend.diagnostics()
            self.assertEqual(code, 200)
            self.assertTrue(peer.cleared_before_write)
            self.assertEqual(diagnostic['uart_baud'], 921600)
            self.assertNotIn('stale', diagnostic)
            peer.only_stale = True
            self.assertEqual(backend.diagnostics(), (504, {'error': 'link_diagnostics_timeout'}))
        finally:
            backend.close()

    def test_link_verification_reports_traffic_errors_and_firmware_readers(self):
        status = empty_status()
        status.update(boot_id=123, linked=True, c3_link_errors=0)
        for packets, crc_errors, expected in (
            ([6, 8, 10, 12], [1, 1, 1, 1], (True, True)),
            ([6, 8, 8, 12], [1, 1, 2, 2], (False, False)),
        ):
            with self.subTest(packets=packets, crc_errors=crc_errors):
                readings = iter(
                    dict.fromkeys(LINK_ERROR_COUNTERS, 0) |
                    dict(uart_good=good, uart_rx_bytes=20 * good, uart_crc_errors=crc)
                    for good, crc in zip(packets, crc_errors)
                )
                backend = SimpleNamespace(
                    status=lambda: status, diagnostics=lambda: (200, next(readings)),
                    business=lambda: {'linked': True}, advanced=lambda: {'linked': False},
                    research=lambda: (200, {}), telemetry=lambda: (200, {}),
                    system=lambda: (200, {}),
                )
                result = verify_link(backend, pause=lambda seconds: None)
                self.assertEqual(result['checks'], dict(continuous_uart=expected[0],
                                     no_new_link_errors=expected[1], passive_can=True))
                self.assertEqual(result['ok'], all(expected))
                self.assertEqual(result['link_counter_delta']['uart_good'], 6)
                self.assertEqual(result['can_tx_delta'], [0, 0, 0])
                self.assertFalse(result['firmware_readers']['advanced_preview'])

    def test_link_verification_stops_when_the_primary_restarts(self):
        statuses = iter(({'boot_id': 1}, {'boot_id': 2}))
        backend = SimpleNamespace(status=lambda: next(statuses), diagnostics=lambda: (200, {}))
        self.assertEqual(verify_link(backend), {'ok': False, 'error': 'rp2350_restarted'})

if __name__ == '__main__': unittest.main()
