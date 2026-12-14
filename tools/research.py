"""Bounded RX research and diagnostic archive protocol. Never transmits CAN."""
import struct

def command(op=0,mode=0,bus=0,pre=0,post=0,session=0,index=0,label=0):
    values=(op,mode,bus,pre,post,session,index,label)
    if any(type(v) is not int or v<0 for v in values) or op>6 or mode>5 or bus>2 or pre>5000 or post>60000 or session>0xffffffff or index>8192 or label>5:raise ValueError('research command')
    if op==1:
        if session or index or label:raise ValueError('start extras')
    elif mode or bus or pre or post or (op<=3 and (session or index or label)) or (op>=4 and not session) or (op==4 and index) or (op>=5 and label) or (op==6 and index>=32):raise ValueError('research shape')
    return struct.pack('<4B2H2IB3x',1,op,mode,bus,pre,post,session,index,label)

def response(raw):
    if len(raw)<20 or raw[0]!=1:raise ValueError('research schema')
    if raw[1]==1:
        if len(raw)!=64 or raw[2]>5 or raw[3]>15 or any(raw[52:]) or raw[50]>32 or raw[51]>2:raise ValueError('research metadata')
        names=('session','seen','stored','archive_dropped','pre_overwritten','filtered','auto_rejected','auto_merged','pre_capacity','archive_capacity','memory_bytes')
        out=dict(zip(names,struct.unpack_from('<11I',raw,4)))
        if out['pre_capacity']>1024 or out['archive_capacity']>8192:raise ValueError('research capacities')
        out.update(supported=True,kind='metadata',mode=raw[2],active=bool(raw[3]&1),collecting=bool(raw[3]&2),full=bool(raw[3]&4),allocation_failed=bool(raw[3]&8),pre_count=struct.unpack_from('<H',raw,48)[0],segments=raw[50],auto_bus=raw[51]);return out
    if raw[1] not in (2,3):raise ValueError('research response kind')
    width=28 if raw[1]==2 else 24;count=raw[2];session,index,total=struct.unpack_from('<3I',raw,4)
    if count>8 or raw[3]!=width or len(raw)!=20+count*width or total>(8192 if raw[1]==2 else 32) or index+count>total or any(raw[16:20]):raise ValueError('research page')
    rows=[]
    for n in range(count):
        row=raw[20+n*width:20+(n+1)*width]
        if raw[1]==2:
            at,source,epoch,identifier,segment,bus,dlc,flags,kind,label,data=struct.unpack('<3IH6B8s',row)
            if identifier>0x7ff or bus>2 or dlc>8 or flags or kind>4 or label>5:raise ValueError('research record')
            rows.append(dict(timestamp_ms=at,source_ms=source,epoch=epoch,id=identifier,segment=segment,bus=bus,dlc=dlc,flags=flags,kind=kind,label=label,data=data[:dlc].hex().upper()))
        else:
            at,first,count_,events=struct.unpack_from('<4I',row)
            if row[16]>5 or row[17]>3 or any(row[18:]):raise ValueError('research segment')
            rows.append(dict(trigger_ms=at,first=first,count=count_,events=events,label=row[16],truncated=bool(row[17]&1),complete=bool(row[17]&2)))
    return dict(supported=True,kind='records' if raw[1]==2 else 'segments',session=session,index=index,total=total,rows=rows)
