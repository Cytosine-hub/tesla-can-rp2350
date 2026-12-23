"""Bundle integrity and sequential OTA recovery, without opening any hardware."""
from pathlib import Path
import json
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
from firmware_package import package as tpfw
from firmware_bundle import package, unpack


def fixture():
    block = bytearray(512)
    struct.pack_into('<8I', block, 0, 0x0a324655, 0x9e5d5157, 0x2000, 0x10000000, 256, 0, 1, 0xe48bff59)
    struct.pack_into('<I', block, 508, 0x0ab16f30)
    c3, rp = tpfw(bytes(1024), 2), tpfw(block, 1)
    return package(c3, rp, '0.4.4', 123, 456), c3, rp


class FirmwareBundleTests(unittest.TestCase):
    def test_lengths_order_corruption_and_trailing_bytes(self):
        raw, c3, rp = fixture()
        info, parts = unpack(raw)
        self.assertEqual(parts, (c3, rp))
        self.assertEqual(info, dict(version='0.4.4', c3_build=123, rp_build=456))
        for bad in [raw[:63], raw[:-1], raw+b'\0', b'BAD!'+raw[4:]]:
            with self.assertRaises(ValueError):
                unpack(bad)
        for at in [20, 24, 32, 40, 48, 60, 64, 1100, len(raw)-1]:
            bad = bytearray(raw)
            bad[at] ^= 1
            with self.assertRaises(ValueError):
                unpack(bad)
        # Even a container with repaired CRCs must retain inner SHA validation.
        bad = bytearray(raw)
        bad[128] ^= 1
        struct.pack_into('<I', bad, 40, zlib.crc32(bad[64:64+len(c3)]))
        struct.pack_into('<I', bad, 60, zlib.crc32(bad[:60]))
        with self.assertRaises(ValueError):
            unpack(bad)
        with self.assertRaises(ValueError):
            package(rp, c3, '0.4.4', 123, 456)

    def test_browser_plan_workflow_and_partial_resume(self):
        page = (ROOT/'web/index.html').read_text()
        source = page[page.index('function firmwareCrc('):page.index("$('update-upload').onclick = async")]
        raw, c3, _ = fixture()
        with tempfile.TemporaryDirectory() as folder:
            bundle = Path(folder)/'test.tpbundle'
            bundle.write_bytes(raw)
            harness = r'''
const assert=require('node:assert/strict'),fs=require('node:fs');
const document={hidden:false};const updateErrors={};const renderFirmwareVersions=()=>{};
const setTimeout=(fn)=>{setImmediate(fn);};
let events=[],state={},boot=8,fail='',trial=0,hold=false,resumeTicks=0,armedPair=false;
const old=()=>({supported:true,c3_trial:false,c3_version:'0.4.3',c3_build_epoch:1,
 rp_version:'0.4.3',rp_build_epoch:2,rp_capabilities:7,rp_state:0,rp_error:0});
const readJson=async(url,fields)=>{
 if(url==='/api/update'){
  if(trial){trial--;return {...state,c3_trial:true};}
  if(state.resume_state===1&&resumeTicks++>=1){events.push('auto-resume');state.resume_state=2;hold=false;boot++;}
  return {...state};
 }
 if(url==='/api/system/rp'){
  if(fields&&fields.op===3){events.push('reboot');boot++;hold=false;}
  else if(fields){events.push('hold');if(fail==='hold')return {supported:true,hold:false};hold=true;}
  return {supported:true,hold,boot_id:boot};
 }
 if(url==='/api/research'){events.push('stop-record');return {supported:true,active:false};}
 if(url==='/api/update/arm'){events.push('arm-'+fields.target);armedPair=fields.target===2&&fields.rp_build===456&&fields.c3_build===123;if(armedPair)assert(state.rp_build_epoch===456&&hold);return {ok:true};}
 throw Error(url);
};
const fetch=async(url,opts)=>{
 const file=opts.body.get('firmware');const h=new Uint8Array(await file.slice(0,64).arrayBuffer());
 const target=h[20];events.push('write-'+target);
 if(fail==='write-'+target)return {ok:false,json:async()=>({error:'test rejection'})};
 if(target===2){state.c3_version='0.4.4';state.c3_build_epoch=123;trial=1;if(armedPair){state.resume_state=1;resumeTicks=0;}}
 else{state.rp_version='0.4.4';state.rp_build_epoch=456;boot++;hold=false;}
 return {ok:true,json:async()=>({ok:true})};
};
'''
            cases = r'''
(async()=>{
 const bytes=fs.readFileSync(BUNDLE);const blob=new Blob([bytes]);
 const plan=await readUpdatePlan(blob,0);
 assert.deepEqual(plan.parts.map(x=>x.target),[2,1]);assert.equal(plan.version,'0.4.4');
 assert.equal(plan.parts[0].build,123);assert.equal(plan.parts[1].build,456);
 for(const at of [20,24,40,60,64,128,bytes.length-1]){
  const bad=Buffer.from(bytes);bad[at]^=1;
  await assert.rejects(readUpdatePlan(new Blob([bad]),0));
 }
 await assert.rejects(readUpdatePlan(new Blob([bytes,Buffer.from([1])]),0));
 await assert.rejects(readUpdatePlan(plan.parts[0].file,0));
 assert.equal((await readUpdatePlan(plan.parts[0].file,2)).parts.length,1);
 await assert.rejects(readUpdatePlan(plan.parts[0].file,1));
 const progress=[];state=old();await runFirmwareUpdate(plan,s=>progress.push(s));
 assert.deepEqual(events,['hold','stop-record','arm-1','write-1','hold','stop-record','arm-2','write-2','auto-resume']);
 assert(progress.at(-1).includes('双板更新完成'));
 events=[];await runFirmwareUpdate(plan,()=>{});assert.deepEqual(events,[]);
 state=old();state.c3_version='0.4.4';state.c3_build_epoch=123;events=[];
 await runFirmwareUpdate(plan,()=>{});
 assert.deepEqual(events,['hold','stop-record','arm-1','write-1']);
 state=old();state.rp_version='0.4.4';state.rp_build_epoch=456;events=[];
 await runFirmwareUpdate(plan,()=>{});
 assert.deepEqual(events,['hold','stop-record','arm-2','write-2','auto-resume']);
 state=old();fail='hold';events=[];
 await assert.rejects(runFirmwareUpdate(plan,()=>{}),/停机确认/);assert.deepEqual(events,['hold']);
 state=old();fail='write-1';events=[];
 await assert.rejects(runFirmwareUpdate(plan,()=>{}),/test rejection/);assert(!events.includes('arm-2'));
 state=old();fail='write-2';events=[];
 await assert.rejects(runFirmwareUpdate(plan,()=>{}),/test rejection/);
 assert.equal(state.rp_build_epoch,456);assert(hold);
 fail='';events=[];await runFirmwareUpdate(plan,()=>{});
 assert.deepEqual(events,['hold','stop-record','arm-2','write-2','auto-resume']);assert(!hold);
 // Recovery of an interrupted older upgrade when both images already match.
 hold=true;state.resume_state=0;events=[];await runFirmwareUpdate(plan,()=>{});
 assert.deepEqual(events,['reboot']);assert(!hold);
 state=old();state.rp_capabilities=0;fail='';events=[];
 await assert.rejects(runFirmwareUpdate(plan,()=>{}),/A\/B/);assert.deepEqual(events,[]);
 state=old();document.hidden=true;events=[];
 await assert.rejects(runFirmwareUpdate(plan,()=>{}),/前台/);assert.deepEqual(events,[]);
 console.log('Bundle validation, automatic hold, RP-first ordering, failure stop and autonomous resume passed');
})().catch(e=>{console.error(e);process.exitCode=1;});
'''
            subprocess.run(['node', '-e', harness + '\nconst BUNDLE='+json.dumps(str(bundle))+';\n'+source+cases], check=True)


if __name__ == '__main__':
    unittest.main()
