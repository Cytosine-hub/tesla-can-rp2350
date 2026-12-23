"""Cross-language wire, real localhost API and asynchronous fake USB coverage."""
import hashlib
import http.client
import json
from pathlib import Path
import queue
import struct
import subprocess
import sys
import threading
import time
from types import SimpleNamespace
import unittest
from unittest.mock import patch
ROOT=Path(__file__).resolve().parents[1];sys.path.insert(0,str(ROOT/'tools'))
import advanced
import research
import system_contract
import telemetry
import firmware_package
from dashboard import Simulator,SerialBackend,create_server
from protocol import Decoder,Packet,encode

def vectors():return [bytes.fromhex(v) for v in subprocess.check_output([str(ROOT/'build-host/execution_update_tests'),'--golden'],text=True).splitlines()]
class ExtendedTests(unittest.TestCase):
    def test_native_vectors_and_validation(self):
        a,m,p,s,t0,t1=vectors();self.assertEqual(advanced.snapshot(a)['settings'],advanced.defaults());self.assertEqual(research.response(m)['stored'],1);self.assertEqual(research.response(p)['rows'][0]['source_ms'],110);self.assertTrue(system_contract.response(s)['execution']);self.assertEqual(len(telemetry.response(t0)['rows'])+len(telemetry.response(t1)['rows']),45)
        for module,raw in [(advanced,a),(research,m),(research,p),(system_contract,s),(telemetry,t0)]:
            with self.assertRaises(ValueError):(module.snapshot if module==advanced else module.response)(raw[:-1])
        for fields in (dict(op=4,argument=8,boot=123),dict(op=11,argument=2,boot=123),dict(op=1,boot=0),dict(op=14,argument=2,boot=123),dict(op=14,argument=1,boot=0),dict(op=15,boot=123)):
            with self.assertRaises(ValueError):system_contract.command(**fields)
        for fields in (dict(op=1,mode=6),dict(op=5,session=0),dict(op=0,post=1)):
            with self.assertRaises(ValueError):research.command(**fields)
        full=struct.pack('<IIIQBBBII8s',1,99,7,2**40,0,8,0,0x399,200,b'12345678');self.assertEqual(system_contract.full_frame(full)['timestamp_us'],2**40)

    def test_silent_lock_contract_and_legacy_capability(self):
        with self.assertRaises(ValueError):system_contract.command(op=14,boot=123)
        sim=Simulator()
        with self.assertRaises(ValueError):sim.system(op=14,boot=sim.status()['boot_id'])
        self.assertFalse(sim.system()[1]['silent'])
        raw=bytearray(vectors()[3])
        self.assertTrue(system_contract.response(raw)['vehicle_test_supported'])
        for enabled in (0,1):
            self.assertEqual(system_contract.command(14,enabled,123),struct.pack('<BB2xII',1,14,enabled,123))
            raw[2]=64|enabled*32
            state=system_contract.response(raw)
            self.assertTrue(state['silent_supported']);self.assertEqual(state['silent'],bool(enabled))
        raw[2]=0;self.assertFalse(system_contract.response(raw)['silent_supported'])
        for flags in (32,128,160):
            raw[2]=flags
            with self.assertRaises(ValueError):system_contract.response(raw)

    def test_package_board_digest_length_and_uf2_address(self):
        payload=bytearray(512);struct.pack_into('<8I',payload,0,0x0a324655,0x9e5d5157,0x2000,0x10000000,256,0,1,0xe48bff59);struct.pack_into('<I',payload,508,0x0ab16f30)
        raw=firmware_package.package(payload,1);self.assertEqual(firmware_package.verify(raw)['sha256'],hashlib.sha256(payload).hexdigest())
        for bad in (raw[:-1],raw+bytes(1),raw[:90]+bytes([raw[90]^1])+raw[91:]):
            with self.assertRaises(ValueError):firmware_package.verify(bad)
        struct.pack_into('<I',payload,12,0x10002000)
        with self.assertRaises(ValueError):firmware_package.package(payload,1)
        c3=firmware_package.package(bytes(1024),2);self.assertEqual(firmware_package.verify(c3)['target'],2)

    def test_ack_sequence_fake_peer_extended_packets(self):
        a,m,p,s,t0,t1=vectors()
        class Peer:
            def __init__(self):self.q=queue.Queue();self.stale=False
            def read(self,n):
                try:return self.q.get(timeout=.005)
                except queue.Empty:return b''
            def write(self,raw):
                request,=Decoder().feed(raw);kind,payload={14:(15,s),12:(13,m),10:(11,a),2:(19,t0)}[request.kind]
                self.q.put(encode(Packet(kind,(request.sequence-1)&65535,payload)))
                self.q.put(encode(Packet(3,request.sequence,b'\0')))
                if not self.stale:self.q.put(encode(Packet(kind,request.sequence,payload)))
                return len(raw)
            def close(self):pass
        peer=Peer()
        with patch.dict(sys.modules,{'serial':SimpleNamespace(Serial=lambda *args,**kw:peer)}):backend=SerialBackend('test-only')
        try:
            with backend.lock:backend.last_status=time.monotonic()
            self.assertEqual(backend.system()[1]['boot_id'],123);self.assertEqual(backend.research()[1]['stored'],1);self.assertEqual(backend.telemetry()[1]['page'],0)
            peer.stale=True;self.assertEqual(backend.system()[0],504)
        finally:backend.close()

    def test_http_routes_dispatch_and_do_not_fabricate_hardware(self):
        class Backend(Simulator):
            def system(self,**kw):return 200,dict(supported=True,received=kw)
            def research(self,**kw):return 200,dict(supported=True,received=kw)
            def action(self,action):return 200,dict(action=action)
            def telemetry(self,page):return 200,dict(page=page)
        server=create_server(Backend(),0);worker=threading.Thread(target=server.serve_forever,daemon=True);worker.start()
        def request(path,body=None,origin=None):
            c=http.client.HTTPConnection('127.0.0.1',server.server_port);headers={'Content-Type':'application/x-www-form-urlencoded'}
            if origin:headers['Origin']=origin
            c.request('GET' if body is None else 'POST',path,body,headers);r=c.getresponse();out=r.status,json.loads(r.read());c.close();return out
        try:
            for body in ('op=14','op=14&argument=','op=14&argument=2','op=14&argument=0&argument='):
                self.assertEqual(request('/api/system/rp',body)[0],400)
            self.assertEqual(request('/api/system/rp','op=14&argument=0')[1]['received']['argument'],0)
            self.assertEqual(request('/api/system/rp','op=11&argument=1')[1]['received']['op'],11)
            self.assertEqual(request('/api/system/rp','op=14&argument=1')[1]['received'],dict(op=14,argument=1,boot=23500001))
            self.assertEqual(request('/api/research','op=1&mode=5&bus=0&pre=2000&post=5000')[1]['received']['mode'],5)
            self.assertEqual(request('/api/action','action=22')[1]['action'],22)
            for action in (23,24):self.assertEqual(request('/api/action',f'action={action}')[1]['action'],action)
            self.assertEqual(request('/api/action','action=25')[0],400)
            self.assertEqual(request('/api/telemetry?page=1')[1]['page'],1)
            for path,body in [('/api/action','action=1&action=2'),('/api/system/rp','op=11&data=1'),('/api/research','op=1&raw=ff'),('/api/telemetry?page=1&page=0',None)]:self.assertEqual(request(path,body)[0],400)
            self.assertEqual(request('/api/system/rp','op=1',origin='https://example.com')[0],403)
        finally:server.shutdown();server.server_close();worker.join()
if __name__=='__main__':unittest.main()
