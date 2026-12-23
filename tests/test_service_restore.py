"""Service replay settings, bounded diagnostic wire pages, and explicit UI capture."""
from pathlib import Path
import struct
import subprocess
import sys
import unittest
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import advanced
import system_contract

class ServiceRestoreTests(unittest.TestCase):
    def test_legacy_settings_and_new_flags(self):
        data=advanced.pack(advanced.defaults())
        self.assertEqual(len(data),128)
        self.assertEqual(data[84:87],b'\0\0\0')
        for mode in range(4):
            settings=advanced.defaults()
            settings.update(service_restore_mode=mode,service_restore_burst=1,service_restore_wake=1)
            self.assertEqual(advanced.unpack(advanced.pack(settings)),settings)
        for key,value in [('service_restore_mode',4),('service_restore_burst',2),('service_restore_wake',2)]:
            settings=advanced.defaults();settings[key]=value
            with self.assertRaises(ValueError):advanced.pack(settings)
        self.assertIn('service_restore_burst',advanced.FLAGS)
        self.assertIn('service_restore_wake',advanced.FLAGS)

    def test_bounded_capture_contract(self):
        for argument in range(3):self.assertEqual(system_contract.command(15,argument,123)[1],15)
        for values in [(15,3,123),(16,65,123),(15,0,0),(16,0,0)]:
            with self.assertRaises(ValueError):system_contract.command(*values)
        with self.assertRaises(ValueError):system_contract.command(op=15,boot=123)
        packet=bytearray(36)
        packet[:4]=bytes([1,4,1,16]);struct.pack_into('<3I',packet,4,123,0,1);packet[16]=2
        struct.pack_into('<2I',packet,20,100,9);packet[28:34]=bytes.fromhex('240000000000');packet[34]=1
        decoded=system_contract.response(packet)
        self.assertEqual(decoded['rows'],[dict(at_ms=100,epoch=9,bus=1,data='240000000000')])
        for offset,value in [(2,9),(3,24),(12,65),(16,1),(16,0),(17,1),(24,0),(34,3),(35,1)]:
            corrupt=packet.copy();corrupt[offset]=value
            with self.assertRaises(ValueError):system_contract.response(corrupt)

    def test_ui_capture_is_on_demand_and_releases(self):
        page=(ROOT/'web/index.html').read_text()
        source=page[page.index('// Service capture is explicitly requested.'):page.index('function addDetailRow(')]
        harness=r'''
const assert=require('node:assert/strict');
const document={hidden:false,createElement:()=>({click(){downloads++}})};
let current={boot_id:123},busy=false,maintenanceBusy=false,firmwareTransfer=false,fresh=true,businessCurrent={settings:{vehicle:4}},activeScreen='feature-service';
let calls=[],released=0,downloads=0;
function makeNode(tag,cls,text){return {textContent:text,append(){}};}
const container={append(){}};
async function fetch(path,options){assert.equal(path,'/api/system/rp');assert.equal(options.body.get('argument'),'0');++released;return {};}
let pending=null;
async function readJson(path,values){
 calls.push({path,values});
 if(pending)return new Promise(resolve=>{pending=resolve});
 if(values?.op===15)return {kind:'service',boot_id:123,allocated:true,total:1};
 return {kind:'service',boot_id:123,recording:false,allocated:true,index:0,total:1,rows:[{at_ms:10,epoch:1,bus:1,data:'240000000000'}]};
}
'''
        cases=r'''
(async()=>{
 addServiceLog(container);
 assert.equal(calls.length,0);assert.equal(serviceLogUi.download.disabled,true);
 await serviceLogUi.start.onclick();assert.equal(calls.length,1);assert.equal(serviceLogUi.start.disabled,true);
 await serviceLogUi.download.onclick();assert.equal(downloads,1);assert.equal(calls.length,3);assert.equal(released,1);assert.equal(serviceLogJob,null);
 await serviceLogUi.start.onclick();cancelServiceLog();assert.equal(released,2);
 pending=true;
 const started=serviceLogUi.start.onclick();document.hidden=true;cancelServiceLog();
 pending({kind:'service',boot_id:123,allocated:true,total:0});pending=null;await started;
 assert.equal(released,3);assert.equal(serviceLogJob,null);
})().catch(error=>{console.error(error);process.exitCode=1});
'''
        subprocess.run(['node','-e',harness+source+cases],cwd=ROOT,check=True)
