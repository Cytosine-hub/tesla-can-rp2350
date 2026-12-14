"""Home switches save a single feature immediately and follow confirmed state."""
from pathlib import Path
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[1]


class HomeAutosaveTests(unittest.TestCase):
    def test_switch_save_failure_and_preserved_drafts(self):
        page=(ROOT/'web/index.html').read_text()
        render=page[page.index('function renderQuickControls()'):page.index('function makeBusinessField(')]
        save=page[page.index('async function saveQuickControl('):page.index('for (const control of quickControls) {',page.index('async function saveQuickControl('))]
        detail=page[page.index('function updateFeatureMask('):page.index('function makeNode(')]
        harness=r'''
const assert=require('node:assert/strict');
const quickControls=[0,1,19,21].map(index=>({checked:false,dataset:{quick:String(index)}}));
const schema={size:8,schema:1,features:[0,1,19,21].map(index=>({index})),fields:[
 {key:'preview_mask',label:'功能',offset:1,width:4,min:0,max:4194303},
 {key:'blinker_delay',label:'延迟',offset:5,width:2,min:0,max:30000}
]};
let busy=false,maintenanceBusy=false,firmwareTransfer=false,businessFresh=true;
let homeSync={},fresh=true,rechecks=0;const recheckHomeSwitches=()=>{++rechecks;};
let businessDirty=true,advancedDirty=false,advancedCurrent=null;
let backend={supported:true,linked:true,settings:{preview_mask:8,blinker_delay:2000}};
let businessCurrent=structuredClone(backend),posts=0,reject=false,persistFailure=false;
const elements=new Map([['message',{id:'message',dataset:{}}],['business-field-blinker_delay',{value:'9000'}]]);
for(const control of quickControls)elements.set('business-feature-'+control.dataset.quick,{checked:false});
const $=id=>elements.get(id),setText=(id,text)=>$(id).textContent=text;
const settingAvailable=()=>true,settingSchema=()=>schema,controls=()=>{},renderDetailPages=()=>{},renderAdvanced=()=>{};
function renderBusiness(state){businessCurrent=state;renderQuickControls();}
async function readJson(){return structuredClone(backend);}
async function fetch(path,options){
 assert.equal(path,'/api/business');++posts;
 const bytes=Buffer.from(options.body.get('settings'),'hex');
 assert.equal(bytes.readUInt16LE(5),2000); // Never submit the unrelated 9000 draft.
 if(!reject)backend.settings.preview_mask=bytes.readUInt32LE(1);
 return {ok:!reject&&!persistFailure,json:async()=>reject?{error:'business_rejected'}:
  persistFailure?{applied:true,saved:false}:{ok:true,saved:true}};
}
'''
        cases=r'''
(async()=>{
 for(const control of quickControls){
  control.checked=true;
  const pending=saveQuickControl(control);
  assert.equal(control.checked,false);assert.equal(busy,true);
  await pending;assert.equal(control.checked,true);
  assert.equal(backend.settings.preview_mask & 8,8);
  control.checked=false;await saveQuickControl(control);assert.equal(control.checked,false);
 }
 assert.equal(posts,8);assert.equal(rechecks,0);assert.equal(businessDirty,true);
 assert.equal($('business-field-blinker_delay').value,'9000');
 reject=true;quickControls[0].checked=true;await saveQuickControl(quickControls[0]);
 assert.equal(quickControls[0].checked,false);assert.equal(posts,9);assert.equal(rechecks,1);
 assert.match($('message').textContent,/主控拒绝/);
 reject=false;persistFailure=true;quickControls[0].checked=true;await saveQuickControl(quickControls[0]);
 assert.equal(quickControls[0].checked,true);assert.match($('message').textContent,/存储失败/);
 busy=true;quickControls[1].checked=true;await saveQuickControl(quickControls[1]);
 assert.equal(quickControls[1].checked,false);assert.equal(posts,10);busy=false;
 // A changed setting from another client is acknowledged even when no write is needed.
 backend.settings.preview_mask|=2;
 quickControls[1].checked=true;await saveQuickControl(quickControls[1]);
 assert.equal(quickControls[1].checked,true);assert.equal(posts,10);
 quickControls[1].checked=false;
 const changed=saveQuickControl(quickControls[1]);homeSync={};await changed;
 assert.equal(posts,10);assert.equal(quickControls[1].checked,true);
 businessFresh=false;renderQuickControls();assert.equal(quickControls[1].checked,true);
 businessCurrent=null;renderQuickControls();assert.equal(quickControls[1].checked,false);
})().catch(error=>{console.error(error);process.exitCode=1});
'''
        subprocess.run(['node','-e',harness+render+save+detail+cases],check=True)
