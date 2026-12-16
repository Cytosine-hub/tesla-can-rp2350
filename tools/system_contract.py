"""Closed maintenance and full USB RX logger protocol; never raw CAN writes."""
import struct
from protocol import decode_frame

_MISSING = object()

def command(op=0,argument=_MISSING,boot=0):
    if argument is _MISSING:
        if op in (14,15):raise ValueError('silent switch requires an explicit argument')
        argument=0
    if any(type(v) is not int or not 0<=v<=0xffffffff for v in (op,argument,boot)) or op>16:raise ValueError('system command')
    if op==0:
        if argument or boot:raise ValueError('status shape')
    elif op==4:
        if not boot or not 1<=argument<=7:raise ValueError('logger mask')
    elif op in (9,11,14):
        if not boot or argument>1:raise ValueError('journal switch')
    elif op in (10,13):
        if argument>64:raise ValueError('journal index')
    elif op in (15,16):
        if not boot or argument>(2 if op==15 else 64):raise ValueError('service capture command')
    elif argument or not boot:raise ValueError('system command shape')
    return struct.pack('<BB2xII',1,op,argument,boot)

def response(raw):
    if len(raw)<20 or raw[0]!=1:raise ValueError('system schema')
    if raw[1]==1:
        if len(raw)!=64 or (raw[2]&160 and not raw[2]&64) or raw[3]>7 or any(raw[49:]) or any(v>29 for v in raw[40:49]):raise ValueError('system status')
        fields=('boot_id','uptime_ms','logger_session','logger_seen','logger_queued','logger_dropped','journal_total','journal_count','free_heap')
        s=dict(zip(fields,struct.unpack_from('<9I',raw,4)))
        if s['journal_count']>64:raise ValueError('journal count')
        s.update(supported=True,kind='status',silent_supported=bool(raw[2]&64),vehicle_test_supported=bool(raw[2]&128),silent=bool(raw[2]&32),hold=bool(raw[2]&1),execution=bool(raw[2]&16),logger=bool(raw[2]&2),journal=bool(raw[2]&4),ota=bool(raw[2]&8),logger_mask=raw[3],can_tx=list(raw[40:43]),can_rx=list(raw[43:46]),uart_tx=raw[46],uart_rx=raw[47],bench_pin=raw[48]);return s
    if raw[1]==4:
        if raw[2]>8 or raw[3]!=16 or len(raw)!=20+16*raw[2] or raw[16] not in (0,2,3) or any(raw[17:20]):raise ValueError('service page')
        boot,index,total=struct.unpack_from('<3I',raw,4)
        if total>64 or index+raw[2]>total or not raw[16]&2 and total:raise ValueError('service index')
        rows=[]
        for n in range(raw[2]):
            r=raw[20+16*n:36+16*n]
            at,epoch=struct.unpack_from('<2I',r)
            if not epoch or r[14]>2 or r[15]:raise ValueError('service row')
            rows.append(dict(at_ms=at,epoch=epoch,bus=r[14],data=r[8:14].hex().upper()))
        return dict(supported=True,kind='service',boot_id=boot,index=index,total=total,recording=bool(raw[16]&1),allocated=bool(raw[16]&2),rows=rows)
    if raw[1] not in (2,3) or raw[2]>8 or raw[3]!=24 or len(raw)!=20+24*raw[2] or any(raw[16:20]):raise ValueError('journal page')
    boot,index,total=struct.unpack_from('<3I',raw,4)
    if index+raw[2]>total or total>64:raise ValueError('journal index')
    rows=[]
    for n in range(raw[2]):
        r=raw[20+24*n:44+24*n]
        if r[16]>2 or not 1<=r[17]<=4 or any(r[18:]):raise ValueError('journal row')
        at,a,b,epoch=struct.unpack_from('<4I',r);rows.append(dict(at_ms=at,first=a,second=b,epoch=epoch,bus=r[16],kind=r[17]))
    return dict(supported=True,kind='boot' if raw[1]==3 else 'journal',boot_id=boot,index=index,total=total,rows=rows)

def full_frame(raw):
    if len(raw)!=39:raise ValueError('full frame size')
    session,index,epoch,us=struct.unpack_from('<IIIQ',raw);f=decode_frame(raw[20:]);f.update(session=session,sequence=index,epoch=epoch,timestamp_us=us);return f
