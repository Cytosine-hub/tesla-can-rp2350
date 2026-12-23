"""Unified configuration tests: native golden wire, real host API and fake UART."""
import copy
import http.client
import json
from pathlib import Path
import queue
import subprocess
import sys
import threading
import tempfile
import time
from types import SimpleNamespace
import unittest
from unittest.mock import patch
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
import business
from dashboard import Simulator,SerialBackend,create_server
from protocol import Decoder,Packet,encode,BUSINESS_SNAPSHOT,BUSINESS_CONFIG

def golden():
    exe=Path(__file__).resolve().parents[1]/'build-host/business_tests'
    return next(iter(Decoder().feed(bytes.fromhex(subprocess.check_output([str(exe),'--business-golden'],text=True).strip()))))

class BusinessTests(unittest.TestCase):
    def test_native_wire_and_strict_configuration(self):
        p=golden();self.assertEqual((p.kind,p.sequence,len(p.payload)),(BUSINESS_SNAPSHOT,123,254))
        state=business.snapshot(p.payload);s=state['settings']
        self.assertEqual(state['counts'][21],2);self.assertEqual(state['actuators'],0)
        self.assertEqual(business.pack(s),p.payload[:96]);self.assertEqual(business.unpack(business.pack(business.defaults())),business.defaults())
        for key,value in [('bus_b',0),('preview_mask',1<<18),('torque_mode',2),('continuous_method',0),('shift_hard_speed',1),('lighting_strobe_duration',3)]:
            bad=copy.deepcopy(s);bad[key]=value
            if key=='continuous_method':bad['preview_mask']|=1<<8
            with self.assertRaises(ValueError):business.validate(bad)
        for value in (True,1.5,'4'):
            bad=copy.deepcopy(s);bad['vehicle']=value
            with self.assertRaises(ValueError):business.pack(bad)
        for offset in (0,95,116,133,135,253):
            raw=bytearray(p.payload);raw[offset]=255
            with self.assertRaises(ValueError):business.snapshot(raw)

    def test_unified_csv_replay(self):
        root=Path(__file__).resolve().parents[1]
        with tempfile.TemporaryDirectory() as directory:
            sample=Path(directory)/'frames.csv';config=Path(directory)/'settings.json'
            sample.write_text('timestamp_ms,bus,id,flags,dlc,data,epoch\n100,1,0x399,0,8,0500000000000000,1\n110,1,0x3fd,0,8,0000000000000080,1\n111,1,0x3fd,0,8,0000000000000080,1\n')
            command=[sys.executable,str(root/'tools/business_replay.py'),str(sample)]
            output=subprocess.check_output(command,text=True);self.assertTrue(all(json.loads(line)['decisions']==0 for line in output.splitlines()))
            settings=business.defaults();settings.update(vehicle=4,turn=2,preview_mask=(1<<21)|(1<<20),fsd_value=1);config.write_text(json.dumps(settings))
            states=[json.loads(line) for line in subprocess.check_output(command+['--settings',str(config)],text=True).splitlines()]
            self.assertEqual(states[-1]['counts'][20:22],[2,2]);self.assertEqual(states[-1]['last_frame']['data'],'00000000C0400080')
            settings['bus_b']=0;config.write_text(json.dumps(settings))
            self.assertNotEqual(subprocess.run(command+['--settings',str(config)],capture_output=True).returncode,0)

    def test_ack_snapshot_sequence_and_old_peer(self):
        fixture=golden();backend=None
        class Peer:
            def __init__(self):self.incoming=queue.Queue();self.old=False;self.config=None
            def read(self,n):
                try:return self.incoming.get(timeout=.01)
                except queue.Empty:return b''
            def write(self,raw):
                p,=Decoder().feed(raw)
                if p.kind==BUSINESS_CONFIG:self.config=business.unpack(p.payload)
                self.incoming.put(encode(Packet(BUSINESS_SNAPSHOT,(p.sequence-1)&65535,fixture.payload)))
                self.incoming.put(encode(Packet(3,p.sequence,bytes([1 if self.old else 0]))))
                if not self.old:self.incoming.put(encode(Packet(BUSINESS_SNAPSHOT,p.sequence,fixture.payload)))
                return len(raw)
            def close(self):pass
        peer=Peer()
        with patch.dict(sys.modules,{'serial':SimpleNamespace(Serial=lambda *a,**kw:peer)}):backend=SerialBackend('test-only')
        try:
            with backend.lock:backend.last_status=time.monotonic();backend.business_preview=(0,{'stale':True})
            self.assertEqual(backend.business()['generation'],9)
            self.assertEqual(backend.configure_business(business.defaults())[0],200);self.assertEqual(peer.config['preview_mask'],0)
            peer.old=True;self.assertFalse(backend.business()['supported'])
        finally:backend.close()

    def test_http_form_json_bounds_and_origin(self):
        backend=Simulator();server=create_server(backend,0);worker=threading.Thread(target=server.serve_forever,daemon=True);worker.start()
        def request(path='/api/business',body=None,ctype='application/json',origin=None):
            c=http.client.HTTPConnection('127.0.0.1',server.server_port);headers={'Content-Type':ctype}
            if origin:headers['Origin']=origin
            c.request('GET' if body is None else 'POST',path,body,headers);r=c.getresponse();result=r.status,json.loads(r.read());c.close();return result
        try:
            self.assertEqual(request()[1]['settings']['preview_mask'],0)
            self.assertEqual(request()[1]['settings']['lighting_strobe_duration'],0)
            schema=request('/api/business/schema')[1];self.assertEqual(len(schema['fields']),60)
            s=business.defaults();s.update(vehicle=4,turn=2,preview_mask=(1<<21)|(1<<20),lighting_strobe_duration=2)
            self.assertEqual(request(body=json.dumps(s))[0],200);self.assertEqual(request()[1]['settings'],s)
            body='settings='+business.pack(business.defaults()).hex()
            self.assertEqual(request(body=body,ctype='application/x-www-form-urlencoded')[0],200)
            for malformed in (body+'&settings=00','settings=00',body+'&id=7ff'):
                self.assertEqual(request(body=malformed,ctype='application/x-www-form-urlencoded')[0],400)
            self.assertEqual(request(body='{}')[0],400)
            self.assertEqual(request(body=json.dumps(s),origin='https://example.com')[0],403)
            self.assertEqual(request()[1]['decisions'],0) # simulator doesn't fabricate business evidence
        finally:server.shutdown();server.server_close();worker.join()

if __name__=='__main__':unittest.main()
