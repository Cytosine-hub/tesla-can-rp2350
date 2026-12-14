"""Preview wire/API checks use a native golden vector and a fake USB peer."""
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

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from protocol import (Decoder,Packet,FEATURE_PREVIEW,encode,pack_feature_settings,
                      unpack_feature_settings,decode_feature_snapshot)
from dashboard import Simulator,SerialBackend,create_server

def golden():
    exe=Path(__file__).resolve().parents[1]/'build-host/feature_core_tests'
    packed,wire=subprocess.check_output([str(exe),'--feature-golden'],text=True).strip().split(':')
    packet,=Decoder().feed(bytes.fromhex(wire))
    return int(packed),packet

class FeatureWireTests(unittest.TestCase):
    def test_cpp_python_preview_contract(self):
        packed,packet=golden()
        self.assertEqual(packed,pack_feature_settings(4,2,preview=True,delay=500,stabilize=1))
        self.assertEqual((packet.kind,packet.sequence),(FEATURE_PREVIEW,123))
        state=decode_feature_snapshot(packet.payload)
        self.assertEqual((state['vehicle'],state['buses'],state['decisions'],state['last_direction']),(4,[0,1,2],2,1))
        self.assertTrue(state['ap_fresh']);self.assertEqual(state['actuators'],0)
        for offset,value in [(0,2),(3,2),(4,3),(7,0),(36,3),(37,2),(38,4),(39,2),(40,2),(44,1)]:
            bad=bytearray(packet.payload);bad[offset]=value
            with self.assertRaises(ValueError):decode_feature_snapshot(bad)
        for bad in (0,0xffffffff,-1,1<<32):
            with self.assertRaises(ValueError):unpack_feature_settings(bad)

    def test_usb_snapshot_requires_matching_sequence(self):
        _,fixture=golden();backend=None
        class Peer:
            def __init__(self):self.incoming=queue.Queue();self.old=False;self.cleared=False
            def read(self,n):
                try:return self.incoming.get(timeout=.01)
                except queue.Empty:return b''
            def write(self,wire):
                request,=Decoder().feed(wire);self.cleared=backend.feature_preview is None
                self.incoming.put(encode(Packet(FEATURE_PREVIEW,(request.sequence-1)&65535,fixture.payload)))
                self.incoming.put(encode(Packet(3,request.sequence,bytes([1 if self.old else 0]))))
                if not self.old:self.incoming.put(encode(Packet(FEATURE_PREVIEW,request.sequence,fixture.payload)))
                return len(wire)
            def close(self):pass
        peer=Peer()
        with patch.dict(sys.modules,{'serial':SimpleNamespace(Serial=lambda *a,**kw:peer)}):backend=SerialBackend('test-only')
        try:
            with backend.lock:backend.last_status=time.monotonic();backend.feature_preview=(0,{'stale':True})
            state=backend.features();self.assertTrue(peer.cleared);self.assertEqual(state['generation'],9)
            self.assertNotIn('stale',state);peer.old=True
            self.assertFalse(backend.features()['supported'])
        finally:backend.close()

class FeatureHttpTests(unittest.TestCase):
    def test_preview_settings_and_bounds(self):
        backend=Simulator();server=create_server(backend,0)
        worker=threading.Thread(target=server.serve_forever,daemon=True);worker.start()
        def request(body=None,origin=None):
            c=http.client.HTTPConnection('127.0.0.1',server.server_port)
            headers={'Content-Type':'application/x-www-form-urlencoded'}
            if origin:headers['Origin']=origin
            c.request('GET' if body is None else 'POST','/api/features' if body is None else '/api/feature-preview',body,headers)
            r=c.getresponse();out=r.status,json.loads(r.read());c.close();return out
        try:
            self.assertFalse(request()[1]['auto_blinker_preview'])
            argument=pack_feature_settings(4,2,preview=True)
            self.assertEqual(request('argument='+str(argument))[0],200)
            self.assertTrue(request()[1]['auto_blinker_preview']);self.assertEqual(request()[1]['actuators'],0)
            for body in ('argument=0','argument=-1','argument=4294967296','argument=1&argument=2','argument=1&op=5'):
                self.assertEqual(request(body)[0],400)
            self.assertEqual(request('argument='+str(argument),'https://example.com')[0],403)
            self.assertEqual(request('argument='+str(pack_feature_settings()))[0],200)
            self.assertFalse(request()[1]['auto_blinker_preview'])
        finally:server.shutdown();server.server_close();worker.join()

if __name__=='__main__':unittest.main()
