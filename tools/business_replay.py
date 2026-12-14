#!/usr/bin/env python3
"""Replay CSV through the RP2350 business runtime. Default OFF; no serial/CAN access."""
import argparse
import csv
import json
from pathlib import Path
import subprocess
import sys
import business
ROOT=Path(__file__).resolve().parents[1]
def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('csv',type=Path);p.add_argument('--settings',type=Path,help='complete settings JSON from /api/business settings')
    p.add_argument('--output',type=Path);args=p.parse_args()
    try:
        settings=json.loads(args.settings.read_text()) if args.settings else business.defaults()
        packed=business.pack(settings);lines=[]
        with args.csv.open(newline='') as f:
            reader=csv.DictReader(f)
            required={'timestamp_ms','bus','id','flags','dlc','data'}
            if not required.issubset(reader.fieldnames or []):raise ValueError('CSV 缺少必需列')
            for row in reader:
                if row.get('kind') and int(row['kind'])!=0:continue
                def n(key,base=10):return int(row[key],base)
                at,bus,identifier,flags,dlc,epoch=n('timestamp_ms'),n('bus'),int(row['id'],0),n('flags'),n('dlc'),int(row.get('epoch') or 1)
                raw=row['data'].strip();data=bytes.fromhex(raw)
                if not 0<=at<=0xffffffff or not 0<=bus<3 or not 0<=identifier<=0x1fffffff or not 0<=flags<=3 or not 0<=dlc<=8 or not 1<=epoch<=0xffffffff or len(data)!=dlc:raise ValueError('CSV 帧范围/长度错误')
                source=int(row.get('source_ms') or at)
                if not 0<=source<=0xffffffff:raise ValueError('CSV source timestamp')
                lines.append(f'{source} {bus} {identifier} {flags} {dlc} {epoch} {data.hex() or "-"} {at}\n')
        exe=ROOT/'build-host/business_replay'
        if not exe.exists():raise ValueError('请先运行 python3 tools/check.py 构建回放器')
        result=subprocess.run([str(exe),packed.hex()],input=''.join(lines),capture_output=True,text=True,check=True)
        out=''.join(json.dumps(business.snapshot(bytes.fromhex(line)),ensure_ascii=False)+'\n' for line in result.stdout.splitlines())
        if args.output:args.output.write_text(out)
        else:sys.stdout.write(out)
    except (ValueError,OSError,subprocess.CalledProcessError) as error:
        p.exit(2,str(error)+'\n')
if __name__=='__main__':main()
