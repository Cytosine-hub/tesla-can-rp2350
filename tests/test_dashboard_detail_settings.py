"""The focused editor must save one change without submitting batch editor drafts."""
from pathlib import Path
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[1]


class DetailSettingsTests(unittest.TestCase):
    def test_patch_preserves_other_values_and_waits_for_acknowledged_snapshot(self):
        html = (ROOT / "web/index.html").read_text()
        source = html[html.index("function updateFeatureMask("):html.index("function makeNode(")]
        script = r"""
const assert = require('node:assert/strict');
const schema = {size:16,schema:1,features:[{index:3},{index:21}],fields:[
 {key:'preview_mask',label:'功能',offset:1,width:4,min:0,max:4194303},
 {key:'blinker_delay',label:'打灯延迟',offset:5,width:2,min:0,max:30000},
 {key:'tlssc_highway',label:'高速公路',offset:7,width:1,min:0,max:1}
]};
let busy=false, maintenanceBusy=false, firmwareTransfer=false;
let businessDirty=true, businessFresh=true, advancedDirty=false, businessCurrent=null, advancedCurrent=null;
const settingAvailable = ()=>true, settingSchema = ()=>schema;
const elements = new Map([
 ['business-field-blinker_delay',{value:'9000'}], // a separate, unsaved draft
 ['business-field-tlssc_highway',{value:'0'}],
 ['business-feature-3',{checked:true}],['business-feature-21',{checked:false}]
]);
const $ = id=>elements.get(id);
const labels = new Map();
const setText = (id,value)=>labels.set(id,value), controls=()=>{}, renderDetailPages=()=>{};
const renderBusiness = state=>{businessCurrent=state;}, renderAdvanced = ()=>{};
const original = {supported:true,linked:true,settings:{preview_mask:8,blinker_delay:2000,tlssc_highway:0}};
let reads=0, posts=0, reject=false, persistFailure=false;
async function readJson(path) {
 assert.equal(path,'/api/business');
 ++reads;
 return reads < 3 ? structuredClone(original) :
  {...original,settings:{...original.settings,tlssc_highway:1}};
}
async function fetch(path,request) {
 ++posts;
 const packet = Buffer.from(request.body.get('settings'),'hex');
 assert.equal(packet.readUInt32LE(1),8);
 assert.equal(packet.readUInt16LE(5),2000);
 assert.equal(packet[7],1);
 return {ok:!(reject||persistFailure),json:async()=>reject ? {error:'business_rejected'} :
  persistFailure ? {applied:true,saved:false,error:'parameter_save_failed'} : {ok:true,saved:true}};
}
""" + source + r"""
(async()=>{
 const message={id:'status',dataset:{}};
 const patch=values=>{values.tlssc_highway=1;};
 assert.equal(await saveDetail('business',patch,message),true);
 assert.equal(posts,1);assert.equal(reads,3);
 assert.equal(businessCurrent.settings.tlssc_highway,1);
 assert.equal($('business-field-blinker_delay').value,'9000');
 assert.equal($('business-field-tlssc_highway').value,1);
 assert.equal(labels.get('status'),'已保存');
 reads=0;reject=true;
 assert.equal(await saveDetail('business',patch,message),false);
 assert.equal(posts,2);assert.equal(reads,1);
 assert.equal(message.dataset.error,'true');
 reject=false;persistFailure=true;reads=0;
 assert.equal(await saveDetail('business',patch,message),true);
 assert.equal(posts,3);assert.equal(reads,3);
 assert.match(labels.get('status'),/主控已应用.*存储失败/);
 assert.equal(busy,false);
})().catch(error=>{console.error(error);process.exitCode=1;});
"""
        result = subprocess.run(["node", "-e", script], cwd=ROOT, capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
