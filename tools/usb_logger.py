#!/usr/bin/env python3
"""Capture unsampled RP2350 USB RX records, preserving device/host drop evidence."""
import argparse
import csv
import json
from pathlib import Path
import sys
import time
from dashboard import SerialBackend

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--port',required=True);p.add_argument('--output',type=Path,required=True);p.add_argument('--seconds',type=float,default=30);p.add_argument('--bus-mask',type=int,default=7);args=p.parse_args()
    if not 0<args.seconds<=86400 or not 1<=args.bus_mask<=7:p.error('seconds 0..86400; bus mask 1..7')
    backend=SerialBackend(args.port);started=False;summary={}
    try:
        deadline=time.monotonic()+3
        while not backend.status()['linked'] and time.monotonic()<deadline:time.sleep(.02)
        boot=backend.status()['boot_id'];backend.full_enabled=True
        code,state=backend.system(op=4,argument=args.bus_mask,boot=boot)
        if code!=200:raise RuntimeError(state)
        session=state['logger_session'];started=True;deadline=time.monotonic()+args.seconds
        with args.output.open('w',newline='') as f:
            fields=['timestamp_us','timestamp_ms','session','sequence','epoch','bus','id','flags','dlc','data'];writer=csv.DictWriter(f,fieldnames=fields);writer.writeheader()
            while time.monotonic()<deadline:
                if not backend.status()['linked'] or backend.status()['boot_id']!=boot:raise RuntimeError('RP2350 disconnected/restarted')
                for row in backend.full_samples():
                    if row['session']!=session:continue
                    row['id']='0x'+format(row['id'],'X');writer.writerow({k:row[k] for k in fields})
                time.sleep(.005)
            code,summary=backend.system(op=5,boot=boot);started=False
            for row in backend.full_samples():
                if row["session"]==session:
                    row["id"]="0x"+format(row["id"],"X");writer.writerow({k:row[k] for k in fields})
        summary.update(host_queue_dropped=backend.host_stream_dropped,decoder_errors=backend.decoder.errors);print(json.dumps(summary,ensure_ascii=False),file=sys.stderr)
    finally:
        if started:
            try:backend.system(op=5,boot=backend.status()['boot_id'])
            except Exception:pass
        backend.close()
if __name__=='__main__':main()
