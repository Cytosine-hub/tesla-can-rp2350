"""Fixed advanced parameter wire contract. No CAN IDs or frame payloads."""
import struct
from advanced_fields import SCHEMA
SIZE=SCHEMA['size']
FLAGS=('manual_blinker','door_cancel','window','summon_heartbeat','input_enabled','torque_right_scroll','right_periodic','service_restore_burst','service_restore_wake')
def defaults():return {f['key']:f['default'] for f in SCHEMA['fields']}
def validate(s):
    if not isinstance(s,dict) or set(s)!={f['key'] for f in SCHEMA['fields']}:raise ValueError('advanced fields')
    for f in SCHEMA['fields']:
        if type(s[f['key']]) is not int or not f['min']<=s[f['key']]<=f['max']:raise ValueError('advanced range: '+f['key'])
    if s['blinker_tx_mode'] not in (0,1,255):raise ValueError('blinker mode')
    for a,b in [('wait_min','wait_max'),('ramp_in_min','ramp_in_max'),('interact_min','interact_max'),('ramp_out_min','ramp_out_max'),('refractory_min','refractory_max'),('peak_min','peak_max'),('correction_min','correction_max'),('carrier_min','carrier_max'),('ho1','ho2')]:
        if s['h_'+a]>s['h_'+b]:raise ValueError('H paired range')
    if s['h_stop_speed']>=s['h_move_speed'] or s['torque_c_min']>s['torque_c_max']:raise ValueError('ordered range')
    return s

def pack(s):
    validate(s);raw=bytearray(SIZE);raw[0]=1
    for f in SCHEMA['fields']:raw[f['offset']:f['offset']+f['width']]=s[f['key']].to_bytes(f['width'],'little')
    return bytes(raw)
def unpack(raw):
    used=max(f['offset']+f['width'] for f in SCHEMA['fields'])
    if len(raw)!=SIZE or raw[0]!=1 or any(raw[used:]):raise ValueError('advanced schema/size/reserved')
    return validate({f['key']:int.from_bytes(raw[f['offset']:f['offset']+f['width']],'little') for f in SCHEMA['fields']})
def empty():return dict(supported=True,linked=True,settings=defaults(),generation=1,snapshot_ms=0,counts=[0]*10,blinker_busy=False,input_active=False,window_pending=False,h_phase=0,h_raw=0,wake_cache=0,wake_window=0,wake_attempts=0,wake_write_failed=0,strobe_state=0,strobe_reason=0,strobe_accepted=0)
def snapshot(raw):
    if len(raw)!=192 or raw[187]>4 or raw[188]>7 or raw[191] or raw[182]>3 or raw[183]>1 or int.from_bytes(raw[184:186],'little')>600 or raw[186]>1 or any(v>1 for v in raw[176:179]) or raw[179]>6 or int.from_bytes(raw[180:182],'little')>4095:raise ValueError('advanced snapshot')
    return dict(supported=True,linked=True,settings=unpack(raw[:128]),generation=int.from_bytes(raw[128:132],'little'),snapshot_ms=int.from_bytes(raw[132:136],'little'),counts=list(struct.unpack_from('<10I',raw,136)),blinker_busy=bool(raw[176]),input_active=bool(raw[177]),window_pending=bool(raw[178]),h_phase=raw[179],h_raw=int.from_bytes(raw[180:182],'little'),wake_cache=raw[182],wake_window=raw[183],wake_attempts=int.from_bytes(raw[184:186],'little'),wake_write_failed=raw[186],strobe_state=raw[187],strobe_reason=raw[188],strobe_accepted=int.from_bytes(raw[189:191],'little'))
