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
import business as business_contract
import advanced as advanced_contract
import research as research_contract
import system_contract
import telemetry as telemetry_contract
from firmware_version import VERSION
from protocol import (Packet, BUSINESS_SNAPSHOT, BUSINESS_CONFIG, Decoder, STATUS, RESULT, FRAME, LINK_DIAGNOSTICS, command,
                      FEATURE_PREVIEW, encode, decode_status, decode_frame, decode_link_diagnostics,
                      decode_feature_snapshot, empty_features, unpack_feature_settings)

ROOT = Path(__file__).resolve().parents[1]

def empty_status():
    return dict(boot_id=0, uptime_ms=0, link_errors=0, stream_dropped=0, bench_jumper=False,
                capture=False, profile=4, ap_valid=False, speed_valid=False, ap_state=255,
                hands_on=255, noa_phase=0, speed_kph=0, gear=255, gear_valid=False,
                buses=[dict(index=b, mode=1, bitrate=500000, rx=0, tx=0, errors=0,
                            dropped=0, last_rx_age_ms=None, last_id=0, epoch=1) for b in range(3)])

class Simulator:
    def __init__(self, bench_jumper=False):
        self.start = time.monotonic(); self.state = empty_status(); self.lock = threading.Lock()
        self.state['boot_id'] = 23500001; self.state['bench_jumper'] = bench_jumper
        self.frames = deque(maxlen=32); self.test_at = [None] * 3
        self.feature_state = empty_features()
        self.business_state = business_contract.empty()
        self.advanced_state = advanced_contract.empty()
        self.silent_test = False
        for bus in self.state['buses']:
            bus['mode'] = 3

    def status(self):
        with self.lock:
            now = int((time.monotonic() - self.start) * 1000)
            self.state['uptime_ms'] = now
            for bus in self.state['buses']:
                if bus['mode']:
                    bus.update(rx=now // (10 + bus['index'] * 7), last_rx_age_ms=0, last_id=0x700 + bus['index'])
            out = copy.deepcopy(self.state)
        out.update(simulation=True, linked=True, status_age_ms=0, ssid='本机模拟器', version=VERSION, c3_link_errors=0)
        return out

    def board_health(self):
        # Only the offline simulator supplies illustrative monitoring values.
        with self.lock:
            elapsed=int((time.monotonic()-self.start)*1000)
            return dict(simulation=True, uptime_ms=elapsed, mhz=160, temp_c=43.2, reset_reason=1,
                        restarts=0, max_loop_ms=19, loop_stalls=0, heap_size=256000,
                        free_heap=154624, min_free_heap=139264, wifi_disconnects=0,
                        dashboard_reads=0, dashboard_reused=0, dashboard_write_failures=0,
                        http_longest_ms=12, http_slow_500ms=0, http_incomplete_headers=0,
                        http_asset_failures=0, uart_errors=0, rp_linked=True, rp_restarts=0,
                        rp_uptime_ms=elapsed, rp_status_age_ms=0, rp_status_timeouts=0,
                        rp_max_gap_ms=502, rp_dropped=0, rp_decode_errors=0,
                        rp_health=dict(age_ms=0, heap_size=286720, free_heap=262144, mhz=150,
                                       reset_reason=0, temp_c=39.1, core0_ms=3, core1_ms=1,
                                       snapshot_ms=35, port_restarts=0, service_changes=0,
                                       execution=not self.silent_test, service_matched=0,
                                       service_enabled=bool(self.business_state['settings']['preview_mask']&(1<<19)),
                                       service_proposed=0, service_queued=0, service_completed=0))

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
        if op >= 7: raise ValueError('operation requires its dedicated API or real USB hardware')
        command(0, op, bus, argument)  # same strict range checks as native firmware
        with self.lock:
            state = self.state; code = 0
            if op == 2:
                if argument == 2 and not state['bench_jumper']:
                    code = 2
                elif argument in (2,3) and self.silent_test:
                    code = 4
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
                if self.silent_test: code = 4
                elif not state['bench_jumper']: code = 2
                elif state['buses'][bus]['mode'] != 2: code = 4
                elif self.test_at[bus] is not None and now - self.test_at[bus] < .1: code = 5
                else:
                    self.test_at[bus] = now; state['buses'][bus]['tx'] += 1
            return 200 if code == 0 else 409, dict(ok=code == 0, code=code)

    def close(self):
        pass

    def features(self):
        with self.lock:
            out=copy.deepcopy(self.feature_state)
            out['snapshot_ms']=int((time.monotonic()-self.start)*1000)
        return out

    def configure_features(self, argument):
        settings=unpack_feature_settings(argument)
        with self.lock:
            self.feature_state.update(settings)
            self.feature_state['generation']+=1
            self.feature_state.update(last_direction=0,last_decision_at_ms=0,last_token=0)
        return 200,dict(ok=True,code=0)

    def system(self,op=0,argument=system_contract._MISSING,boot=0):
        system_contract.command(op,argument,boot)
        with self.lock:
            if boot and boot!=self.state['boot_id']:return 409,dict(error='boot_changed')
            if op==14:
                self.silent_test=bool(argument)
                for bus in self.state['buses']:
                    if bus['mode']:bus['mode']=1 if self.silent_test else 3
                    bus['epoch']+=1
                self.test_at=[None]*3
            elif op!=0:return 409,dict(supported=False,error='simulation_has_no_maintenance')
            return 200,dict(supported=True,simulation=True,kind='status',boot_id=self.state['boot_id'],
                silent_supported=True,vehicle_test_supported=True,silent=self.silent_test,execution=not self.silent_test,
                hold=False,logger=False,journal=False,ota=False,journal_count=0,journal_total=0,free_heap=0,
                can_tx=[2,4,6],can_rx=[3,5,7],uart_tx=8,uart_rx=9,bench_pin=22)
    def research(self,**fields):return 409,dict(supported=False,error="simulation_has_no_recorder")
    def action(self,action):
        if action==24:return 200,dict(ok=True,preview_only=True)
        if action!=22:return 409,dict(error='simulation_has_no_vehicle_inputs')
        with self.lock:
            self.business_state['settings']['preview_mask']=0
            for key in advanced_contract.FLAGS:self.advanced_state['settings'][key]=0
            self.business_state['generation']+=1;self.advanced_state['generation']=self.business_state['generation']
        return 200,dict(ok=True,preview_only=True)
    def advanced(self):
        with self.lock:return copy.deepcopy(self.advanced_state)
    def configure_advanced(self,settings):
        advanced_contract.validate(settings)
        with self.lock:
            self.advanced_state.update(settings=copy.deepcopy(settings),generation=self.business_state['generation']+1)
            self.business_state['generation']+=1
        return 200,dict(ok=True,code=0)
    def business(self):
        with self.lock:
            out=copy.deepcopy(self.business_state);out['snapshot_ms']=int((time.monotonic()-self.start)*1000)
            return out

    def configure_business(self,settings):
        business_contract.validate(settings)
        with self.lock:
            if any(self.business_state['settings'][key]!=settings[key] for key in ('vehicle','bus_a','bus_b','bus_extra')):self.state['profile']=4
            self.business_state.update(settings=copy.deepcopy(settings),generation=self.business_state['generation']+1,last_features=0,last_decision_ms=0)
            self.advanced_state['generation']=self.business_state['generation']
            self.feature_state.update(vehicle=settings['vehicle'],turn_signal=settings['turn'],buses=[settings['bus_a'],settings['bus_b'],settings['bus_extra']],
                                      auto_blinker_preview=bool(settings['preview_mask']&1),delay_ms=settings['blinker_delay'],stabilize_seconds=settings['blinker_stabilize'])
        return 200,dict(ok=True,code=0)

class SerialBackend:
    def __init__(self, device):
        import serial
        self.serial = serial.Serial(device, 921600, timeout=.05, write_timeout=.2)
        self.lock = threading.Lock(); self.command_lock = threading.RLock(); self.decoder = Decoder()
        self.state = empty_status(); self.frames = deque(maxlen=32); self.last_status = None
        self.sequence = 0; self.results = {}; self.running = True; self.failure = None
        self.link_diagnostics = None
        self.feature_preview = None
        self.business_preview = None
        self.advanced_preview = None
        self.research_reply = None
        self.telemetry_reply=None;self.system_reply=None;self.full_frames=deque(maxlen=2048);self.full_enabled=False;self.host_stream_dropped=0
        self.worker = threading.Thread(target=self.receive, daemon=True); self.worker.start()

    def receive(self):
        try:
            while self.running:
                for packet in self.decoder.feed(self.serial.read(4096)):
                    try:
                        if packet.kind == STATUS:
                            status = decode_status(packet.payload)
                            with self.lock:
                                if status['boot_id'] != self.state['boot_id'] or ((status['uptime_ms']-self.state['uptime_ms'])&0xffffffff)>0x7fffffff:
                                    self.frames.clear(); self.feature_preview=None;self.business_preview=None;self.advanced_preview=None;self.research_reply=None;self.telemetry_reply=None;self.system_reply=None;self.full_frames.clear();self.results.clear()
                                    self.link_diagnostics = None
                                self.state = status; self.last_status = time.monotonic()
                        elif packet.kind == FRAME:
                            frame = decode_frame(packet.payload)
                            with self.lock: self.frames.append(frame)
                        elif packet.kind == LINK_DIAGNOSTICS:
                            diagnostic = decode_link_diagnostics(packet.payload)
                            with self.lock: self.link_diagnostics = (packet.sequence, diagnostic)
                        elif packet.kind==15:
                            value=system_contract.response(packet.payload)
                            with self.lock:self.system_reply=(packet.sequence,value)
                        elif packet.kind==16 and self.full_enabled:
                            value=system_contract.full_frame(packet.payload)
                            with self.lock:
                                if len(self.full_frames)==self.full_frames.maxlen:self.host_stream_dropped+=1
                                self.full_frames.append(value)
                        elif packet.kind==19:
                            value=telemetry_contract.response(packet.payload)
                            with self.lock:self.telemetry_reply=(packet.sequence,value)
                        elif packet.kind==13:
                            value=research_contract.response(packet.payload)
                            with self.lock:self.research_reply=(packet.sequence,value)
                        elif packet.kind==11:
                            value=advanced_contract.snapshot(packet.payload)
                            with self.lock:self.advanced_preview=(packet.sequence,value)
                        elif packet.kind == BUSINESS_SNAPSHOT:
                            value=business_contract.snapshot(packet.payload)
                            with self.lock:self.business_preview=(packet.sequence,value)
                        elif packet.kind == FEATURE_PREVIEW:
                            features=decode_feature_snapshot(packet.payload)
                            with self.lock:self.feature_preview=(packet.sequence,features)
                        elif packet.kind == RESULT and len(packet.payload) == 1 and packet.payload[0] <= 7:
                            with self.lock:
                                self.results[packet.sequence] = packet.payload[0]
                                if len(self.results) > 32: self.results.pop(next(iter(self.results)))
                    except ValueError:
                        self.decoder.errors += 1
        except Exception as error:
            self.failure = str(error); self.running = False

    def telemetry(self,page=0):
        if type(page) is not int or page not in (0,1):return 400,dict(error='invalid_page')
        with self.command_lock:
            code,value=self._exchange(2,struct.pack('<BBI',13,0,page))
            if code!=200:return code,value
            deadline=time.monotonic()+.2
            while time.monotonic()<deadline:
                with self.lock:reply=self.telemetry_reply
                if reply and reply[0]==self.sequence and reply[1]['page']==page:return 200,reply[1]
                time.sleep(.002)
            return 504,dict(error='telemetry_timeout')

    def status(self):
        with self.lock:
            out = copy.deepcopy(self.state)
            age = None if self.last_status is None else int((time.monotonic() - self.last_status) * 1000)
        out.update(simulation=False, linked=self.running and age is not None and age <= 1500,
                   status_age_ms=age, ssid='Mac USB 直连', version=VERSION, c3_link_errors=self.decoder.errors)
        return out

    def samples(self):
        with self.lock: return list(self.frames)

    def _exchange(self,kind,payload):
        # Caller owns the reentrant command lock through ACK/snapshot matching.
        if not self.status()['linked']:return 503,dict(error='rp2350_offline')
        expected_boot=self.status()['boot_id']
        self.sequence=(self.sequence+1)&65535
        with self.lock:self.results.pop(self.sequence,None)
        try:
            wire=encode(Packet(kind,self.sequence,payload))
            if self.serial.write(wire)!=len(wire):raise OSError('partial write')
        except Exception:return 503,dict(error='serial_write_failed')
        deadline=time.monotonic()+1.2
        while time.monotonic()<deadline:
            with self.lock:
                if self.state['boot_id']!=expected_boot:return 503,dict(error='rp2350_restarted')
                code=self.results.pop(self.sequence,None)
            if code == 7:
                return 500, dict(ok=False, code=code, applied=True, error='settings_save_failed')
            if code is not None:return (200 if code==0 else 409),dict(ok=code==0,code=code)
            time.sleep(.005)
        return 504,dict(error='rp2350_timeout')

    def transact(self,op,bus,argument):
        packet=command(0,op,bus,argument)
        with self.command_lock:
            with self.lock:
                if op==7:self.link_diagnostics=None
                if op==8:self.feature_preview=None
                if op==10:self.business_preview=None
                if op==11:self.advanced_preview=None
            return self._exchange(packet.kind,packet.payload)

    def diagnostics(self):
        with self.command_lock:
            boot_id = self.status()['boot_id']
            code, result = self.transact(7, 0, 0)
            if code != 200:
                return code, result
            sequence = self.sequence
            deadline = time.monotonic() + .6
            while time.monotonic() < deadline:
                with self.lock:
                    if self.state['boot_id'] != boot_id:
                        return 503, dict(error='rp2350_restarted')
                    reply = self.link_diagnostics
                    if reply is not None and reply[0] == sequence:
                        return 200, reply[1].copy()
                time.sleep(.01)
            return 504, dict(error='link_diagnostics_timeout')

    def system(self,**fields):
        payload=system_contract.command(**fields)
        with self.command_lock:
            with self.lock:self.system_reply=None
            code,result=self._exchange(14,payload);sequence=self.sequence
            if code!=200:return code,result
            deadline=time.monotonic()+.6
            while time.monotonic()<deadline:
                with self.lock:reply=self.system_reply
                if reply is not None and reply[0]==sequence:return 200,copy.deepcopy(reply[1])
                time.sleep(.005)
            return 504,dict(error='system_response_timeout')
    def full_samples(self):
        with self.lock:
            rows=list(self.full_frames);self.full_frames.clear();return rows
    def research(self,**fields):
        payload=research_contract.command(**fields)
        with self.command_lock:
            with self.lock:self.research_reply=None
            code,result=self._exchange(12,payload);sequence=self.sequence
            if code!=200:return code,result
            deadline=time.monotonic()+.6
            while time.monotonic()<deadline:
                with self.lock:reply=self.research_reply
                if reply is not None and reply[0]==sequence:return 200,copy.deepcopy(reply[1])
                time.sleep(.005)
            return 504,dict(error='research_response_timeout')
    def action(self,action):return self.transact(12,0,action)
    def advanced(self):
        with self.command_lock:
            code,result=self.transact(11,0,0);sequence=self.sequence
            if code!=200:return dict(supported=False,linked=False,error=result.get('error','advanced_unavailable'))
            deadline=time.monotonic()+.6
            while time.monotonic()<deadline:
                with self.lock:reply=self.advanced_preview
                if reply is not None and reply[0]==sequence:
                    out=copy.deepcopy(reply[1]);out['linked']=self.status()['linked'];return out
                time.sleep(.01)
            return dict(supported=False,linked=False,error='advanced_response_timeout')
    def configure_advanced(self,settings):
        with self.command_lock:
            code, result = self._exchange(10,advanced_contract.pack(settings))
            if code == 200: result['saved'] = True
            return code, result
    def business(self):
        with self.command_lock:
            code,result=self.transact(10,0,0);sequence=self.sequence
            if code!=200:return dict(supported=False,linked=False,error=result.get('error','business_unavailable'))
            deadline=time.monotonic()+.6
            while time.monotonic()<deadline:
                with self.lock:reply=self.business_preview
                if reply is not None and reply[0]==sequence:
                    out=copy.deepcopy(reply[1]);out['linked']=self.status()['linked'];return out
                time.sleep(.01)
            return dict(supported=False,linked=False,error='business_response_timeout')

    def configure_business(self,settings):
        payload=business_contract.pack(settings)
        with self.command_lock:
            code, result = self._exchange(BUSINESS_CONFIG,payload)
            if code == 200: result['saved'] = True
            return code, result

    def close(self):
        self.running = False; self.worker.join(timeout=.3); self.serial.close()

    def features(self):
        with self.command_lock:
            code,result=self.transact(8,0,0);sequence=self.sequence
            if code!=200:return dict(supported=False,linked=False,error=result.get('error','feature_unavailable'))
            deadline=time.monotonic()+.6
            while time.monotonic()<deadline:
                with self.lock:reply=self.feature_preview
                if reply is not None and reply[0]==sequence:
                    out=copy.deepcopy(reply[1]);out['linked']=self.status()['linked'];return out
                time.sleep(.01)
            return dict(supported=False,linked=False,error='feature_response_timeout')

    def configure_features(self, argument):
        unpack_feature_settings(argument)
        return self.transact(9,0,argument)

def create_server(backend, port=8080, navigation=None):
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
            elif path == '/api/telemetry':
                try:
                    query=parse_qs(urlsplit(self.path).query,strict_parsing=True)
                    if set(query)!={'page'} or len(query['page'])!=1 or query['page'][0] not in ('0','1'):raise ValueError()
                    self.respond(*backend.telemetry(int(query['page'][0]))) if hasattr(backend,'telemetry') else self.respond(200,dict(supported=False))
                except ValueError:self.respond(400,dict(error='invalid_page'))
            elif path == '/api/status':
                state = backend.status()
                if navigation and state['linked'] and self.headers.get('X-Dashboard-Screen') == 'home':
                    if self.headers.get('Host') != f'127.0.0.1:{self.server.server_port}':
                        return self.respond(403, dict(error='local_only'))
                    state['navigation'] = navigation.snapshot()
                self.respond(200, state)
            elif path == '/api/system/c3':
                self.respond(200, backend.board_health() if isinstance(backend, Simulator) else dict(supported=False))
            elif path == '/api/update' and isinstance(backend, Simulator):
                stamp = int((ROOT / 'VERSION').stat().st_mtime)
                self.respond(200, dict(supported=False, c3_version=VERSION, rp_version=VERSION,
                                       c3_build_epoch=stamp, rp_build_epoch=stamp))
            elif path == '/api/frames': self.respond(200, backend.samples())
            elif path == '/api/features': self.respond(200, backend.features())
            elif path in ('/api/system/rp','/api/system/journal','/api/system/boot','/api/system/service'):
                try:
                    query=parse_qs(urlsplit(self.path).query,strict_parsing=True)
                    if path=='/api/system/rp':
                        if query:raise ValueError()
                        code,result=backend.system()
                    else:
                        if set(query)!={'index'} or len(query['index'])!=1 or not query['index'][0].isdigit():raise ValueError()
                        code,result=backend.system(op=16 if path.endswith('/service') else 13 if path.endswith('/boot') else 10,argument=int(query['index'][0]))
                    self.respond(code,result)
                except ValueError:self.respond(400,dict(error='invalid_system_query'))
            elif path in ('/api/research','/api/research/page','/api/research/segments'):
                try:
                    query=parse_qs(urlsplit(self.path).query,strict_parsing=True)
                    if path=='/api/research':
                        if query:raise ValueError()
                        code,result=backend.research()
                    else:
                        if set(query)!={'session','index'} or any(len(v)!=1 or not v[0].isdigit() for v in query.values()):raise ValueError()
                        code,result=backend.research(op=5 if path.endswith('/page') else 6,session=int(query['session'][0]),index=int(query['index'][0]))
                    self.respond(code,result)
                except ValueError:self.respond(400,dict(error='invalid_research_query'))
            elif path == '/api/advanced': self.respond(200,backend.advanced())
            elif path == '/api/advanced/schema': self.respond(200,advanced_contract.SCHEMA)
            elif path == '/api/business': self.respond(200,backend.business())
            elif path == '/api/business/schema': self.respond(200,business_contract.schema())
            else: self.respond(404, dict(error='not_found'))

        def do_POST(self):
            if self.path not in ('/api/command','/api/feature-preview','/api/business','/api/advanced','/api/action','/api/research','/api/system/rp'): return self.respond(404, dict(error='not_found'))
            host = self.headers.get('Host', '')
            allowed = {f'127.0.0.1:{self.server.server_port}', f'localhost:{self.server.server_port}'}
            if host not in allowed or self.headers.get('Origin', 'http://' + host) != 'http://' + host:
                return self.respond(403, dict(error='origin'))
            try:
                size = int(self.headers.get('Content-Length', '0'))
                if size < 1 or size > (4096 if self.path in ('/api/business','/api/advanced','/api/action','/api/research','/api/system/rp') else 128): raise ValueError()
                if self.path in ('/api/action','/api/research','/api/system/rp'):
                    body=self.rfile.read(size).decode('ascii')
                    if self.headers.get('Content-Type','').startswith('application/x-www-form-urlencoded'):
                        form=parse_qs(body,strict_parsing=True,keep_blank_values=True)
                        if any(len(v)!=1 or not v[0].isascii() or not v[0].isdigit() for v in form.values()):raise ValueError()
                        values={k:int(v[0]) for k,v in form.items()}
                    else:
                        def unique_fields(pairs):
                            result=dict(pairs)
                            if len(result)!=len(pairs):raise ValueError()
                            return result
                        values=json.loads(body,object_pairs_hook=unique_fields)
                    if not isinstance(values,dict) or any(type(v) is not int for v in values.values()):raise ValueError()
                    if self.path=='/api/action':
                        if set(values)!={'action'} or not 1<=values['action']<=24:raise ValueError()
                        return self.respond(*backend.action(values['action']))
                    if self.path=='/api/system/rp':
                        if not {'op'}<=set(values)<= {'op','argument'} or values['op'] not in (1,2,3,5,6,7,8,9,11,12,14,15):raise ValueError()
                        if values['op'] in (14,15) and values.get('argument') not in ((0,1) if values['op']==14 else (0,1,2)):raise ValueError()
                        values['boot']=backend.status()['boot_id'];return self.respond(*backend.system(**values))
                    if not {'op'}<=set(values)<= {'op','mode','bus','pre','post','session','index','label'} or not 0<=values['op']<=4:raise ValueError()
                    return self.respond(*backend.research(**values))
                if self.path in ('/api/business','/api/advanced'):
                    contract=advanced_contract if self.path=='/api/advanced' else business_contract
                    body=self.rfile.read(size).decode('utf-8')
                    if self.headers.get('Content-Type','').startswith('application/x-www-form-urlencoded'):
                        form=parse_qs(body,strict_parsing=True)
                        if set(form)!={'settings'} or len(form['settings'])!=1 or len(form['settings'][0])!=2*contract.SIZE:raise ValueError()
                        settings=contract.unpack(bytes.fromhex(form['settings'][0]))
                    else:settings=json.loads(body)
                    code,result=(backend.configure_advanced(settings) if self.path=='/api/advanced' else backend.configure_business(settings));return self.respond(code,result)
                fields = parse_qs(self.rfile.read(size).decode('ascii'), strict_parsing=True)
                if self.path=='/api/feature-preview':
                    if set(fields)!={'argument'} or len(fields['argument'])!=1:raise ValueError()
                    value=fields['argument'][0]
                    if not value.isascii() or not value.isdigit() or len(value)>10:raise ValueError()
                    code,result=backend.configure_features(int(value))
                    return self.respond(code,result)
                if set(fields) != {'op', 'bus', 'argument'} or any(len(v) != 1 for v in fields.values()): raise ValueError()
                raw = [fields[key][0] for key in ('op', 'bus', 'argument')]
                if any(not v.isascii() or not v.isdigit() or len(v) > 10 for v in raw): raise ValueError()
                if not 1 <= int(raw[0]) <= 6: raise ValueError('unsupported HTTP operation')
                code, result = backend.transact(*(int(v) for v in raw))
                self.respond(code, result)
            except (ValueError, UnicodeError, struct.error, TypeError):
                self.respond(400, dict(error='invalid_command'))

    return ThreadingHTTPServer(('127.0.0.1', port), Handler)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    choice = parser.add_mutually_exclusive_group(required=True)
    choice.add_argument('--simulate', action='store_true'); choice.add_argument('--serial', metavar='DEVICE')
    parser.add_argument('--bench-jumper', action='store_true', help='simulator only: simulate installed physical jumper')
    parser.add_argument('--port', type=int, default=8080)
    parser.add_argument('--ble-navigation', action='store_true', help='read navigation with a paired local vehicle monitor key')
    parser.add_argument('--demo-navigation', action='store_true', help='show a sample route in simulation only')
    args = parser.parse_args()
    if args.bench_jumper and not args.simulate: parser.error('--bench-jumper only works with --simulate')
    if args.ble_navigation and args.simulate: parser.error('--ble-navigation requires --serial')
    if args.demo_navigation and not args.simulate: parser.error('--demo-navigation requires --simulate')
    navigation = None
    if args.ble_navigation or args.demo_navigation:
        from ble_navigation import Navigation, DemoNavigation
        if args.demo_navigation:
            navigation = DemoNavigation()
        else:
            try: navigation = Navigation(ROOT)
            except FileNotFoundError as exc: parser.error(str(exc))
    backend = Simulator(args.bench_jumper) if args.simulate else SerialBackend(args.serial)
    server = create_server(backend, args.port, navigation)
    print(f"{'SIMULATION (no hardware)' if args.simulate else 'RP2350 USB'}: http://127.0.0.1:{server.server_port}", flush=True)
    try: server.serve_forever()
    except KeyboardInterrupt: pass
    finally:
        server.server_close()
        if navigation: navigation.close()
        backend.close()

if __name__ == '__main__': main()
