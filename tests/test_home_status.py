"""Home status must distinguish manual/AP/NOA and clear unavailable signals."""
import base64
import re
from pathlib import Path
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[1]


class HomeStatusTests(unittest.TestCase):
    def test_live_values_and_unknown_states(self):
        page=(ROOT/'web/index.html').read_text()
        source=page[page.index('function renderOverview(s)'):page.index('function render(s)')]
        harness=r'''
const assert=require('node:assert/strict');
let landscape=true;
const values={},document={documentElement:{dataset:{},classList:{contains:s=>landscape&&s==='instrument'}}};
const elements=new Map();
const $=id=>{if(!elements.has(id))elements.set(id,{dataset:{}});return elements.get(id);};
const setText=(key,value)=>values[key]=value;
function updateThemeColor(){}
const state={linked:true,ap_valid:true,ap_state:0,speed_valid:true,speed_kph:0,gear_valid:true,gear:1,buses:[]};
'''
        cases=r'''
renderOverview(state);
assert.equal(values['home-gear'],'P');assert.equal(values['home-speed'],'0.0');
assert.equal(values['home-drive-mode'],'手动');
for(const ap_state of [3,4,6]){renderOverview({...state,ap_state});assert.equal(values['home-drive-mode'],'AP');}
renderOverview({...state,ap_state:5,gear:4,speed_kph:68.25});
assert.equal(values['home-drive-mode'],'NOA');assert.equal(values['home-gear'],'D');assert.equal(values['home-speed'],'68.3');
for(const ap_state of [0,1,2,8,9,14]){renderOverview({...state,ap_state});assert.equal(values['home-drive-mode'],'手动');}
for(const ap_state of [7,15,255]){renderOverview({...state,ap_state});assert.equal(values['home-drive-mode'],'—');}
renderOverview({...state,ap_valid:false,speed_valid:false,gear_valid:false});
for(const key of ['home-gear','home-speed','home-drive-mode'])assert.equal(values[key],'—');
renderOverview({...state,linked:false});
for(const key of ['home-gear','home-speed','home-drive-mode'])assert.equal(values[key],'—');
const bus={index:0,mode:3,bitrate:500000,last_rx_age_ms:0,rx:10,tx:0,errors:0};
for(const mode of [1,2,3]){
 renderOverview({...state,buses:[{...bus,mode}]});
 assert.equal(values['home-bus-0'],'接收正常');assert.equal($('home-bus-0').dataset.active,'true');
 for(const age of [null,undefined,-1,NaN,1500,5000]){
  renderOverview({...state,buses:[{...bus,mode,last_rx_age_ms:age}]});
  assert.equal(values['home-bus-0'],'等待数据');assert.equal($('home-bus-0').dataset.active,'false');
 }
}
renderOverview({...state,buses:[{...bus,mode:0}]});assert.equal(values['home-bus-0'],'已停用');
renderOverview({...state,linked:false,buses:[bus]});assert.equal(values['home-bus-0'],'离线');assert.equal($('home-bus-0').dataset.active,'false');
renderOverview({...state,linked:false,unavailable:true,buses:[bus]});assert.equal(values['home-bus-0'],'未知');
const navigation={active:true,km:9.63,minutes:20.36,arrival_percent:94};
renderOverview({...state,navigation});
assert(!$('route-totals').hidden);
assert.equal(values['route-km'],'9.6 km');assert.equal(values['route-minutes'],'20 分钟');assert.equal(values['route-charge'],'94%');
renderOverview({...state,navigation:{active:true,km:.125,minutes:61,arrival_percent:null}});
assert.equal(values['route-km'],'125 m');assert.equal(values['route-minutes'],'1 小时 1 分');assert.equal(values['route-charge'],'—');
for(const s of [state,{...state,navigation:{active:false,arrival_percent:94}},{...state,linked:false,navigation}]){
 renderOverview(s);assert($('route-totals').hidden);assert.equal(values['route-charge'],'—');
}
landscape=false;renderOverview({...state,navigation});assert($('route-totals').hidden);
'''
        subprocess.run(['node','-e',harness+source+cases],check=True)

    def test_webkit_inline_playback_requirements(self):
        page = (ROOT / 'web/index.html').read_text()
        video = re.search(r'<video id="dash-media"[^>]+>', page).group()
        self.assertIn('playsinline', video)
        self.assertNotRegex(video, r'\s(?:muted|loop|autoplay)\b')
        encoded = re.search(r'data-src="data:video/mp4;base64,([^"]+)"', video).group(1)
        clip = base64.b64decode(encoded, validate=True)
        self.assertIn(b'avc1', clip)
        self.assertIn(b'mp4a', clip)
        self.assertEqual(clip.count(b'trak'), 2)
        self.assertLess(len(clip), 8192)

    def test_landscape_wake_lifecycle(self):
        page = (ROOT / 'web/index.html').read_text()
        source = page[page.index('const landscape = window.matchMedia('):page.index('function navigateFromHash()')]
        self.assertIn('syncInstrumentDisplay();', page[page.index('function navigateFromHash()'):page.index("window.addEventListener('hashchange'")])
        self.assertIn('.instrument .dock { display: none;', page)
        self.assertIn('data-src="data:video/mp4;base64,', page)
        harness = r"""
const assert = require('node:assert/strict');
const navigator = {}, media = new EventTarget(), mode = new EventTarget();
let activeScreen='home', wantedClass=false, outputInHeader=false, plays=0, blocked=true;
const document = Object.assign(new EventTarget(),{hidden:false,documentElement:{classList:{
 contains:()=>wantedClass,toggle:(key,value)=>{assert.equal(key,'instrument');wantedClass=value;}
}}});
const window = Object.assign(new EventTarget(), {matchMedia:q=>q.includes('orientation')?mode:{matches:false}});
mode.matches=false;
const elements={'brand':{after:()=>outputInHeader=true},'home-screen':{before:()=>outputInHeader=false},
 'wake-retry':{hidden:true,setAttribute(k,v){this[k]=v;}},
 'fullscreen-toggle':{hidden:true,setAttribute(k,v){this[k]=v;}}, 'dash-media':Object.assign(media,{
  paused:true,muted:false,currentTime:0,duration:24,dataset:{src:'video'},hasAttribute:k=>k in media,removeAttribute:k=>delete media[k],
  async play(){plays++;if(blocked)throw Error('gesture required');media.paused=false;},
  pause(){media.paused=true;media.dispatchEvent(new Event('pause'));},load(){}
 })};
elements['fullscreen-guide']={open:false};elements['fullscreen-guide-close']={};
const $=id=>elements[id], flush=()=>new Promise(resolve=>setImmediate(resolve));
const lock=()=>Object.assign(new EventTarget(),{releases:0,async release(){this.releases++;this.dispatchEvent(new Event('release'));}});
function rotate(matches){mode.matches=matches;mode.dispatchEvent(new Event('change'));}
function cancelServiceLog(){}
function renderRoute(route){assert.equal(route,null);}
function visibility(hidden){document.hidden=hidden;document.dispatchEvent(new Event('visibilitychange'));}
"""
        cases = r"""
(async()=>{
 const requests=[];
 navigator.wakeLock={request(type){assert.equal(type,'screen');return new Promise(resolve=>requests.push(resolve));}};
 syncInstrumentDisplay();assert.equal(requests.length,0);
 rotate(true);syncInstrumentDisplay();assert(wantedClass&&outputInHeader);assert.equal(requests.length,1);
 const late=lock();rotate(false);requests.shift()(late);await flush();
 assert.equal(late.releases,1);assert(!wantedClass&&!outputInHeader);
 rotate(true);const first=lock();requests.shift()(first);await flush();
 assert.equal(wakeRetry.textContent,'系统常亮');
 visibility(true);assert.equal(first.releases,1);assert(wakeRetry.hidden);
 visibility(false);const next=lock();requests.shift()(next);await flush();
 window.dispatchEvent(new Event('pagehide'));assert.equal(next.releases,1);
 window.dispatchEvent(new Event('pageshow'));const third=lock();requests.shift()(third);await flush();
 await third.release();assert(!wakeRetry.hidden);wakeRetry.onclick();
 const fourth=lock();requests.shift()(fourth);await flush();
 activeScreen='devices';syncInstrumentDisplay();assert.equal(fourth.releases,1);
 assert(!wantedClass&&!outputInHeader&&wakeRetry.hidden);assert.equal(plays,0);
 delete navigator.wakeLock;navigator.audioSession={type:'auto'};activeScreen='home';syncInstrumentDisplay();await flush();
 assert(!wakeRetry.hidden&&media.paused);assert.equal(navigator.audioSession.type,'auto');
 assert.equal(wakeRetry.textContent,'点按常亮');blocked=false;wakeRetry.onclick();await flush();
 assert(!wakeRetry.hidden&&!media.paused&&!media.muted);assert.equal(plays,2);
 assert.equal(wakeRetry.textContent,'辅助常亮');assert.equal(navigator.audioSession.type,'ambient');
 media.currentTime=10;media.dispatchEvent(new Event('timeupdate'));assert.equal(media.currentTime,10);
 media.currentTime=23;media.dispatchEvent(new Event('timeupdate'));assert.equal(media.currentTime,0);
 visibility(true);assert(media.paused&&!media.src);assert.equal(navigator.audioSession.type,'auto');
 visibility(false);await flush();assert(!media.paused);
 wakeRetry.onclick();assert(media.paused&&!media.src);assert.equal(wakeRetry['aria-pressed'],'false');
 window.dispatchEvent(new Event('focus'));visibility(true);visibility(false);await flush();assert(media.paused);
 wakeRetry.onclick();await flush();assert(!media.paused);
 media.pause();assert(!wakeRetry.hidden);assert.equal(wakeRetry.textContent,'点按常亮');
 rotate(false);assert(wakeRetry.hidden&&!media.src);assert.equal(requests.length,0);
 navigator.wakeLock={request:async()=>{throw Error('not allowed');}};
 rotate(true);await flush();assert(!media.paused&&wakeRetry['aria-pressed']==='true');
 rotate(false);assert(media.paused&&!media.src);
 delete navigator.audioSession;mediaAllowed=false;
 rotate(true);await flush();assert(media.paused&&!media.src);
 wakeRetry.onclick();assert(!media.paused);await flush();assert(mediaStarted);
 rotate(false);assert(media.paused&&!media.src);
})().catch(error=>{console.error(error);process.exitCode=1;});
"""
        subprocess.run(['node','-e',harness+source+cases],check=True)
