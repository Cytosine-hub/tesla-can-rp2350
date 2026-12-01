import http.client
import json
from pathlib import Path
import random
import struct
import subprocess
import sys
import threading
import unittest
from urllib.parse import urlencode
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from protocol import Packet, Decoder, encode, command, decode_frame, decode_status
from dashboard import Simulator, create_server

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
        for args in [(2, 3, 0), (2, 0, 3), (3, 0, 1), (5, 0, 0x399), (6, 0, 4)]:
            with self.assertRaises(ValueError): command(1, *args)

    def test_status_and_frame_contract(self):
        head = struct.pack('<IIII8Bi', 7, 100, 0, 0, 0, 0, 0, 0, 0, 255, 255, 0, -4000)
        payload = head + struct.pack('<B8I', 1, 500000, 0, 0, 0, 0, 0xffffffff, 0, 1) * 3
        self.assertEqual(decode_status(payload)['speed_kph'], -40)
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

    def test_bench_needs_physical_jumper(self):
        code, body = self.request('/api/command', urlencode(dict(op=2, bus=0, argument=2)))
        self.assertEqual(code, 409); self.assertEqual(json.loads(body)['code'], 2)

    def test_reject_invalid_and_cross_origin(self):
        for body in ['op=2&bus=3&argument=1', 'op=2&bus=0&argument=-1', 'op=5&bus=0&argument=921', 'op=2&op=5&bus=0&argument=0']:
            self.assertEqual(self.request('/api/command', body)[0], 400)
        self.assertEqual(self.request('/api/command', 'op=1&bus=0&argument=0', 'https://example.com')[0], 403)

    def test_capture_and_bitrate(self):
        self.assertEqual(self.request('/api/command', 'op=3&bus=2&argument=250000')[0], 200)
        self.assertEqual(self.request('/api/command', 'op=4&bus=0&argument=1')[0], 200)
        code, body = self.request('/api/frames'); self.assertEqual(code, 200); self.assertTrue(json.loads(body))

    def test_simulated_bench(self):
        backend = Simulator(bench_jumper=True)
        self.assertEqual(backend.transact(2, 1, 2)[0], 200)
        self.assertEqual(backend.transact(5, 1, 0)[0], 200)
        self.assertEqual(backend.transact(5, 1, 0)[1]['code'], 5)

if __name__ == '__main__': unittest.main()
