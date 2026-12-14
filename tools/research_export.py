#!/usr/bin/env python3
"""Export a stopped RP2350 research archive and capacity/segment evidence via USB."""
import argparse
import csv
import json
from pathlib import Path
import time
from dashboard import SerialBackend

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--port',required=True);p.add_argument('--output',type=Path,required=True);p.add_argument('--stop',action='store_true');args=p.parse_args();backend=SerialBackend(args.port)
    try:
        at=time.monotonic()+3
        while not backend.status()['linked'] and time.monotonic()<at:time.sleep(.02)
        boot=backend.status()['boot_id'];code,meta=backend.research(op=2 if args.stop else 0)
        if code!=200 or meta.get('active'):raise RuntimeError('Stop research first (or explicitly use --stop): '+str(meta))
        session,total=meta['session'],meta['stored'];segments=[];index=0
        while index<meta['segments']:
            code,page=backend.research(op=6,session=session,index=index)
            if code!=200 or page.get('session')!=session or page.get('index')!=index or not page.get('rows'):raise RuntimeError('segment changed/unavailable')
            segments.extend(page['rows']);index+=len(page['rows'])
        with args.output.open('w',newline='') as stream:
            fields=['timestamp_ms','source_ms','epoch','segment','bus','id','flags','dlc','kind','label','data'];writer=csv.DictWriter(stream,fieldnames=fields);writer.writeheader();index=0
            while index<total:
                if backend.status()['boot_id']!=boot:raise RuntimeError('RP2350 restarted during export')
                code,page=backend.research(op=5,session=session,index=index)
                if code!=200 or page.get('session')!=session or page.get('index')!=index or page.get('total')!=total or not page.get('rows'):raise RuntimeError('archive changed/unavailable')
                for row in page['rows']:row['id']='0x'+format(row['id'],'X');writer.writerow(row)
                index+=len(page['rows'])
        code,final=backend.research()
        if code!=200 or final.get('session')!=session or final.get('stored')!=total or final.get('active'):raise RuntimeError('archive changed; export is incomplete')
        args.output.with_suffix(args.output.suffix+'.json').write_text(json.dumps(dict(boot_id=boot,metadata=meta,segments=segments),ensure_ascii=False,indent=2)+'\n')
        print(f'Exported {total} records, {len(segments)} segments; see JSON for truncation/drop evidence')
    finally:backend.close()
if __name__=='__main__':main()
