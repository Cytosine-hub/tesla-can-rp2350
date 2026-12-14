"""Exercise the shipped switch JavaScript with a controlled management API."""
from pathlib import Path
import re
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[1]


class SilentSwitchUiTests(unittest.TestCase):
    def test_acknowledged_state_failure_legacy_and_restart(self):
        html = (ROOT / 'web/index.html').read_text()
        source = html[html.index('function silentUnlocked()'):html.index("$('system-refresh').onclick")]
        # Replace only network I/O; state rendering and event handling stay real.
        source = re.sub(r'async function readJson\(.*?\nfunction renderSystem',
                        'function renderSystem', source, flags=re.S)
        script = r"""
const assert=require('node:assert/strict');
const elements=new Map();
const $=id=>{if(!elements.has(id))elements.set(id,{dataset:{},checked:false,disabled:false,textContent:''});return elements.get(id);};
const document={querySelectorAll:()=>[]};
const setText=(id,text)=>{$(id).textContent=text;};
const updateControls=()=>{};
const controls=()=>silentControls();
const poll=async()=>{};
let statusFailures=0,fresh=true,current={boot_id:123},busy=false,firmwareTransfer=false;
let systemState=null,maintenanceBusy=false,fail=false,calls=[];
let state={supported:true,boot_id:123,silent_supported:true,vehicle_test_supported:true,
           silent:true,hold:false,execution:false,free_heap:1000,journal_count:0,journal_total:0,
           can_tx:[2,4,6],can_rx:[3,5,7]};
async function readJson(url,fields=null){
  calls.push({url,fields});if(fail)throw Error('test_timeout');
  if(fields){assert.equal(fields.op,14);state={...state,silent:!!fields.argument,execution:!fields.argument};}
  return {...state};
}
""" + source + r"""
(async()=>{
  renderSystem(state);assert.equal($('silent-lock').disabled,false);assert.equal($('silent-lock').checked,true);
  $('silent-lock').checked=false;
  $('silent-lock').onchange({target:$('silent-lock')});
  assert.equal($('silent-lock').checked,true); // display acknowledged state while waiting
  assert.equal($('silent-lock').disabled,true);
  await new Promise(setImmediate);
  assert.deepEqual(calls[0],{url:'/api/system/rp',fields:{op:14,argument:0}});
  assert.equal($('silent-lock').checked,false);
  assert.equal($('output-state').hidden,true);assert.equal($('output-state').textContent,'');
  assert.match($('silent-state').textContent,/主控已确认静默测试关闭/);
  $('silent-lock').checked=true;$('silent-lock').onchange({target:$('silent-lock')});
  await new Promise(setImmediate);
  assert.equal($('silent-lock').checked,true);assert.equal($('output-state').hidden,false);
  assert.match($('output-state').textContent,/不向实车发送/);
  current.simulation=true;renderSystem({...state,silent:false});assert.equal($('output-state').hidden,true);
  current.simulation=false;
  renderSystem({...state,vehicle_test_supported:false});assert.equal($('silent-lock').disabled,true);assert.equal($('output-state').hidden,false);
  renderSystem({...state,boot_id:122});assert.equal($('silent-lock').disabled,true);
  fresh=false;renderSystem(state);assert.equal($('silent-lock').disabled,true);
  statusFailures=2;renderSystem(state);
  assert.match($('device-system-state').textContent,/主控状态未知/);
  statusFailures=0;current.linked=false;renderSystem(state);
  assert.match($('device-system-state').textContent,/主控状态超时/);
  current.linked=true;
  fresh=true;renderSystem({...state,hold:true});assert.equal($('silent-lock').disabled,true);
  renderSystem(state);fail=true;$('silent-lock').checked=false;$('silent-lock').onchange({target:$('silent-lock')});
  await new Promise(setImmediate);
  assert.equal($('silent-lock').disabled,true);assert.equal($('output-state').textContent,'输出状态未知');assert.equal($('silent-lock').indeterminate,true);
})().catch(error=>{console.error(error);process.exitCode=1;});
"""
        result = subprocess.run(['node', '-e', script], cwd=ROOT, text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stderr)
