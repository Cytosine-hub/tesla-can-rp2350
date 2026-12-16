"""Visible-page polling must bound load and preserve the independent 500ms status path."""
from pathlib import Path
import subprocess
import unittest
ROOT=Path(__file__).resolve().parents[1]
class PagePollingTests(unittest.TestCase):
    def test_quality_report_distinguishes_page_and_device_and_omits_secrets(self):
        page=(ROOT/'web/index.html').read_text()
        source=page[page.index('const homeQuality='):page.index('function stopStatusLoop(')]
        source+=page[page.index('function healthRows('):page.index('function healthCard(')]
        source+=page[page.index('function qualityRows('):page.index('function showQuality(')]
        subprocess.run(['node','-e',"const assert=require('node:assert/strict');"+source+r'''
noteHomeRead(120);noteHomeRead(900);
noteHomeRead(0,new TypeError());noteHomeRead(0,new DOMException('timeout','AbortError'));
noteHomeRead(0,Error('bad response'));
noteHomeLink({linked:true,boot_id:98765432});
noteHomeLink({linked:false,boot_id:0});
noteHomeLink({linked:true,boot_id:98765432});
noteHomeLink({linked:true,boot_id:98765433});
const pageOnly=Object.fromEntries(qualityRows(null,100000));
assert(pageOnly['C3 有响应但主控离线'].startsWith('1 次'));
assert(pageOnly['首页观察到主控重启'].startsWith('1 次'));
assert(!JSON.stringify(pageOnly).includes('9876543'));
assert.equal(pageOnly['成功 / 失败'],'2 / 3 次');
assert.equal(pageOnly['超时 / 网络错误 / 响应异常'],'1 / 1 / 1');
assert.equal(pageOnly['平均 / 最慢'],'510 / 900 ms');
assert.equal(pageOnly['耗时 ≥ 500 ms'],'1 次');
assert(!('主控状态' in pageOnly));
const device={
 uptime_ms:1200,wifi_disconnects:1,wifi_last_disconnect_ms:0xffffffff-799,
 wifi_rssi_dbm:-50,wifi_last_reason:202,rp_status_timeouts:0,rp_max_gap_ms:513,
 uart_errors:0,rp_linked:true,http_slow_500ms:0,http_longest_ms:78,dashboard_reads:80,
 dashboard_reused:78,dashboard_write_failures:0,http_incomplete_headers:0,http_asset_failures:0,
 ssid:'hiddenSSID',vin:'hiddenVIN',password:'hiddenPASS',navigation:{km:123456}
};
const rows=Object.fromEntries(qualityRows(device,100000));
assert.equal(rows['主控状态'],'在线');
assert.equal(rows['最近断开原因码'],'202');
assert.equal(rows['本次诊断连接'],'未知');
assert.ok(!('自动连接 Wi-Fi 尝试次数' in rows));
Object.assign(device,{access_via:'ap',station_enabled:true,station_retry_paused:true,
 station_auto_attempts:2,last_station_auto_ms:1000,ap_departures:1,ap_last_departure_ms:700});
const direct=Object.fromEntries(qualityRows(device,100000));
assert.equal(direct['本次诊断连接'],'直连 C3 热点');
assert.equal(direct['外部 Wi-Fi 自动连接'],'直连中 · 暂停重试');
assert.ok(direct['自动连接 Wi-Fi 尝试次数'].startsWith('2 次'));
assert.ok(direct['设备离开 C3 热点（含主动断开）'].startsWith('1 次'));
device.access_via='sta';device.station_retry_paused=false;
assert.equal(Object.fromEntries(qualityRows(device,100000))['外部 Wi-Fi 自动连接'],'开');
assert.equal(Object.fromEntries(qualityRows(device,100000))['本次诊断连接'],'通过外部 Wi-Fi');
assert(rows['Wi-Fi 断开（含主动切换）'].includes(new Date(98000).toLocaleTimeString()));
assert(!/hidden|123456|undefined|NaN/.test(JSON.stringify(rows)));
Object.assign(device,{max_loop_ms:23,loop_stalls:0,restarts:0,rp_restarts:1,rp_status_age_ms:630,
  rp_decode_errors:0,rp_dropped:1,rp_uptime_ms:34202,heap_size:200*1024,free_heap:120*1024});
let health=Object.fromEntries(healthRows(device,false));
assert.equal(health['堆内存'],'80 / 200 KiB · 40%');
assert.equal(health['累计重启'],'0 次');
assert.equal(health['芯片温度'],'—');
health=Object.fromEntries(healthRows(device,true));
assert.equal(health['观测重启'],'1 次');
assert.equal(health['堆内存'],'—');
assert.equal(health['运行时长'],'00:00:34');
device.rp_health={age_ms:5000,core0_ms:2,core1_ms:1,snapshot_ms:37,port_restarts:1,
 service_enabled:true,execution:false,service_changes:3,service_matched:120,
 service_proposed:69,service_queued:40,service_completed:39};
const monitored=Object.fromEntries(qualityRows(device,100000));
assert.equal(monitored['驱动入队 / 发送完成'],'40 / 39');
assert(monitored['主控采样时间'].includes('已过期'));
assert(!/hidden|123456|undefined|NaN/.test(JSON.stringify(monitored)));
'''],check=True)

    def test_dashboard_delays_do_not_skip_ticks_or_extend_sample_lifetime(self):
        page=(ROOT/'web/index.html').read_text()
        source=page[page.index('// Status polling stays independent'):page.index('function screenRequests(')]
        harness=r'''
const assert=require('node:assert/strict');
const document={hidden:false,documentElement:{classList:{contains:()=>true}}};
const activeScreen='home',firmwareTransfer=false,busy=false,maintenanceBusy=false;
let fresh=false,current=null,shown=null,homeSync=null,networkGuideChecked=false;
const badge={},$=()=>badge,setText=(key,val)=>badge.text=val,renderOverview=s=>shown=s;
const controls=()=>{},homeStatus=()=>homeSync={},syncHome=()=>{},resetHomeSync=()=>homeSync=null;
function render(s){current=s;fresh=s.linked;shown=s;badge.text='online'}
function renderNetworkGuide(s){
 assert.equal(s.password_change_required,false);assert.equal(s.station_configured,true);
 networkGuideChecked=true;
}
let now=0,requests=0,pending=0,resolveRead;
const performance={now:()=>now},timers=new Map();
function setTimeout(callback,ms){const id={};timers.set(id,{at:now+ms,callback});return id;}
function clearTimeout(id){timers.delete(id);}
function fire(id){
 const t=timers.get(id);assert(t);assert(t.at>=now);
 timers.delete(id);now=t.at;return t.callback();
}
function fetch(path,{headers,signal}){
 assert.equal(path,'/api/status');assert(++pending<=2);
 assert.equal(headers['X-Dashboard-Init'],requests===0?'1':undefined);
 assert.equal(headers['X-Dashboard-Screen'],homeSync?'home':undefined);
 requests++;
 return new Promise((resolve,reject)=>{
  signal.addEventListener('abort',()=>{pending--;reject(new DOMException('cancelled','AbortError'))},{once:true});
  resolveRead=()=>{pending--;resolve({ok:true,json:async()=>({linked:true,buses:[],status_age_ms:350,setup_step:'ready'})})};
 });
}
'''
        cases=r'''
(async()=>{
 let read=runStatusLoop();now=20;resolveRead();await read;
 assert(networkGuideChecked&&fresh);
 assert.equal(timers.get(statusTimer).at,500);
 read=fire(statusTimer);now+=600;resolveRead();await read;
 assert.equal(timers.get(statusTimer).at,1100);
 assert.equal(homeQuality.slow,1);assert.equal(homeQuality.max,600);
 assert.equal(timers.get(statusExpiry).at,1650);
 read=fire(statusTimer);now+=20;resolveRead();await read;
 const expires=statusExpiry;
 read=fire(statusTimer);
 const [spare,deadline]=[...timers.keys()].filter(k=>k!==expires).sort((a,b)=>timers.get(a).at-timers.get(b).at);
 assert.equal(timers.get(deadline).at,now+1300);
 const last=now;
 fire(spare);assert.equal(pending,2);assert(now-last>=500);
 now+=35;resolveRead();await read;
 assert.equal(homeQuality.extra,1);assert.equal(homeQuality.timeout,0);
 assert.equal(pending,0);assert(!timers.has(expires));assert(!timers.has(deadline));
 assert.equal(timers.get(statusTimer).at,now+465);
 read=fire(statusTimer);
 const stale=statusExpiry;
 const [retry,limit]=[...timers.keys()].filter(k=>k!==stale).sort((a,b)=>timers.get(a).at-timers.get(b).at);
 fire(retry);assert.equal(pending,2);
 fire(stale);assert(shown.unavailable);assert.equal(badge.text,'等待刷新');
 assert.equal(homeQuality.expired,1);
 fire(limit);await Promise.resolve();
 fire([...timers.keys()][0]);await read;
 assert(!fresh);assert.equal(statusFailures,1);assert.equal(statusExpiry,null);
 assert.equal(homeQuality.timeout,2);assert.equal(badge.text,'正在重连');
 assert.equal(timers.get(statusTimer).at,now+150);
 read=fire(statusTimer);assert.equal(pending,1);
 now+=100;resolveRead();await read;assert(fresh&&!shown.unavailable);
 read=fire(statusTimer);const old=statusExpiry;fire(old);
 now+=550;resolveRead();await read;
 assert(!fresh&&shown.unavailable);assert.equal(statusExpiry,null);
 assert.equal(homeQuality.expired,3);
 read=fire(statusTimer);document.hidden=true;stopStatusLoop();await read;
 assert.equal(statusTimer,null);assert.equal(pending,0);assert.equal(statusFailures,0);
 assert.equal(homeQuality.timeout,2);assert.equal(homeQuality.network+homeQuality.invalid,0);
})().catch(e=>{console.error(e);process.exitCode=1});
'''
        subprocess.run(['node','-e',harness+source+cases],check=True)

    def test_status_gap_expiry_and_recovery(self):
        page=(ROOT/'web/index.html').read_text()
        source=page[page.index('// Status polling stays independent'):page.index('function screenRequests(')]
        harness=r'''
const assert=require('node:assert/strict'),document={hidden:false};
const activeScreen='home',firmwareTransfer=false,busy=false,maintenanceBusy=false;
let fresh=false,current=null,shown=null,disabled=true;
const homeSync=null,homeStatus=()=>{},syncHome=()=>{},networkGuideChecked=true;
const badge={},$=()=>badge,setText=(id,value)=>badge.text=value;
const renderOverview=s=>{shown=s},controls=()=>disabled=!fresh;
function render(s){current=s;fresh=s.linked;renderOverview(s);controls()}
const timers=new Map();
const performance={now:()=>0};
function setTimeout(callback,ms){timers.set(callback,ms);return callback}
function clearTimeout(id){timers.delete(id)}
const live={linked:true,status_age_ms:350,speed_kph:45,buses:[]};
let next=live;
async function fetch(){
 if(!next)throw TypeError('temporary network failure');
 return {ok:true,json:async()=>next};
}
'''
        cases=r'''
(async()=>{
 await pollStatus();assert(fresh&&!disabled);assert.equal(timers.get(statusExpiry),1150);
 next=null;await pollStatus();
 assert.equal(shown,live);assert(disabled);assert.notEqual(badge.text,'正在重连');
 assert.equal(homeQuality.network,1);assert.equal(homeQuality.timeout,0);
 const first=statusExpiry;next=live;await pollStatus();
 assert(!timers.has(first));assert.equal(statusFailures,0);assert(fresh&&!disabled);
 next=null;await pollStatus();await pollStatus();assert.equal(badge.text,'C3 无响应');
 const expire=statusExpiry;timers.delete(expire);expire();
 assert(shown.unavailable&&!shown.linked&&disabled);
 next={linked:false,buses:[]};await pollStatus();assert.equal(shown,next);
 assert.equal(statusExpiry,null);assert.equal(timers.size,0);assert(disabled);
 next=live;await pollStatus();assert(fresh&&!disabled);assert.equal(statusFailures,0);
})().catch(e=>{console.error(e);process.exitCode=1});
'''
        subprocess.run(['node','-e',harness+source+cases],check=True)

    def test_visibility_scoping_concurrency_and_status_independence(self):
        page=(ROOT/'web/index.html').read_text()
        source=page[page.index('// Home configuration is'):page.index("$('profile').addEventListener")]
        harness=r'''
const assert=require('node:assert/strict');function cancelServiceLog(){}
let instrument=false,boot=10,linked=true,failBusiness=0,failSchema=0;
let businessSchema=null,businessCurrent=null,systemState=null;
const businessControls=()=>{},silentControls=()=>{},renderQuickControls=()=>{};
async function loadBusinessSchema(signal){
 requests.push('/api/business/schema');
 if(!signal.aborted && !failSchema)businessSchema={};
}
const document={hidden:false,documentElement:{classList:{contains:s=>s==='instrument'&&instrument}}};
let activeScreen='home',firmwareTransfer=false,busy=false,maintenanceBusy=false;
let fresh=true,businessFresh=true,advancedFresh=true,researchFresh=true;
let advancedSchema={},loadAdvancedSchema=async()=>{};
let current={capture:true},networkGuideChecked=true,telemetryAt=0,otaCheckedBoot=null;
const detailDefinitions=[{id:'nag',sections:[{rows:[{domain:'advanced'}]}]}],telemetryScreens=new Set(['feature-preheat']);
const rendered=[],requests=[],fields=new Map();
const $=id=>{if(!fields.has(id))fields.set(id,{hidden:true});return fields.get(id)};
const setText=()=>{},controls=()=>{};
function render(state){current=state;fresh=state.linked;rendered.push('status');}
const renderOverview=()=>{},renderBusiness=s=>{businessCurrent=s;businessFresh=true;rendered.push('business')},renderAdvanced=()=>rendered.push('advanced');
const renderResearch=()=>rendered.push('research'),renderSystem=()=>rendered.push('system'),renderFrames=()=>rendered.push('frames');
const refreshOta=async()=>rendered.push('ota'),refreshWiFi=async()=>rendered.push('wifi'),refreshHotspot=async()=>{};
const loadDetailTelemetry=async()=>rendered.push('telemetry');
let waitingResearch=null,waitingStatus=null,networkDown=false;
async function fetch(path,options){
 requests.push(path);
 assert.equal(options.headers?.['X-Dashboard-Screen'],activeScreen==='home'&&(path==='/api/status'&&instrument&&homeSync||path==='/api/business'||path==='/api/system/rp')?'home':undefined);
 assert.equal(options.headers?.['X-Dashboard-Compact'],path==='/api/status'&&activeScreen==='home'?'1':undefined);
 if(path==='/api/business'&&networkDown)throw TypeError('network interrupted');
 if(path==='/api/business'&&failBusiness>0){--failBusiness;throw Error('busy')}
 if((path==='/api/research'&&waitingResearch)||(path==='/api/status'&&waitingStatus)){
  return new Promise((resolve,reject)=>{
   options.signal.addEventListener('abort',()=>reject(Error('aborted')),{once:true});
   const done=()=>resolve({ok:true,json:async()=>({capture:true})});
   if(path==='/api/research')waitingResearch=done;else waitingStatus=done;
  });
 }
 return {ok:true,json:async()=>({capture:true,supported:true,linked,boot_id:boot,buses:[],settings:{preview_mask:7}})};
}
'''
        cases=r'''
(async()=>{
assert.deepEqual(screenRequests('home'),[]);
assert.deepEqual(screenRequests('wireless'),[]);
assert(screenRequests('can').includes('/api/business')); // Needed for the associated vehicle label.
assert.deepEqual(screenRequests('settings'),['/api/business']);
assert.deepEqual(screenRequests('capture'),['/api/research']);
assert(screenRequests('feature-nag').includes('/api/advanced'));
assert(!screenRequests('feature-preheat').includes('/api/advanced'));
const settle=()=>new Promise(r=>setImmediate(r));
await poll();assert.deepEqual(requests,[]);
await pollStatus();await settle();
assert.deepEqual(requests,['/api/status','/api/business']);requests.length=0;
await pollStatus();await settle();
assert.deepEqual(requests,['/api/status','/api/business/schema']);requests.length=0;
await pollStatus();await settle();
assert.deepEqual(requests,['/api/status','/api/system/rp']);requests.length=0;
instrument=true;
for(let i=0;i<120;i++){await pollStatus();if(i%4===0)await poll();}
assert.deepEqual(requests,Array(120).fill('/api/status'));requests.length=0;
busy=true;await pollStatus();busy=false;
assert.deepEqual(requests,['/api/status']);requests.length=0;
// A reboot invalidates old controls. Only failed resources retry, with a limit.
boot++;failBusiness=1;await pollStatus();await settle();
assert(!businessFresh && !businessCurrent);
assert.deepEqual(requests,['/api/status','/api/business']);requests.length=0;
await pollStatus();await settle();
assert.deepEqual(requests,['/api/status','/api/system/rp']);requests.length=0;
await pollStatus();assert.deepEqual(requests,['/api/status']);requests.length=0;
homeSync.after=0;await pollStatus();await settle();
assert.deepEqual(requests,['/api/status','/api/business']);assert(businessFresh);requests.length=0;
const last=businessCurrent;
recheckHomeSwitches();failBusiness=10;
for(let i=0;i<10;i++){homeSync.after=0;await pollStatus();await settle();}
assert.equal(requests.filter(path=>path==='/api/business').length,3);
assert(!businessFresh);assert.equal(businessCurrent,last);requests.length=0;
linked=false;await pollStatus();await pollStatus();await settle();
assert.deepEqual(requests,['/api/status','/api/status']);requests.length=0;
linked=true;failBusiness=0;businessSchema=null;failSchema=1;
await pollStatus();await settle();
assert.deepEqual(requests,['/api/status','/api/business']);requests.length=0;
await pollStatus();await settle();
assert.deepEqual(requests,['/api/status','/api/business/schema']);requests.length=0;
await pollStatus();await settle();
assert.deepEqual(requests,['/api/status','/api/system/rp']);requests.length=0;
failSchema=0;homeSync.after=0;await pollStatus();await settle();
assert.deepEqual(requests,['/api/status','/api/business/schema']);requests.length=0;
// WebKit can tear down fetch before visibilitychange on a fast reload.
networkDown=true;boot++;await pollStatus();await settle();
assert.deepEqual(requests,['/api/status','/api/business']);requests.length=0;
networkDown=false;await pollStatus();await settle();
assert.deepEqual(requests,['/api/status','/api/system/rp']);requests.length=0;
homeSync.after=0;await pollStatus();await settle();
assert.deepEqual(requests,['/api/status','/api/business']);requests.length=0;
activeScreen='feature-lane';networkDown=true;await poll();
assert.deepEqual(requests,['/api/business']);requests.length=0;
networkDown=false;await poll();
assert.deepEqual(requests,['/api/business','/api/system/rp']);requests.length=0;
activeScreen='devices';await pollStatus();activeScreen='home';instrument=false;requests.length=0;
document.hidden=true;pageVisibilityChanged();await pollStatus();await poll();refreshVisiblePage();
assert.equal(requests.length,0);assert.equal(fresh,false);
document.hidden=false;pageVisibilityChanged();await new Promise(r=>setTimeout(r,10));
assert(requests.includes('/api/status'));assert(requests.includes('/api/business'));requests.length=0;
// A slow research request cannot serialize/block the separate speed read.
activeScreen='capture';waitingResearch=true;const slow=poll();
await pollStatus();assert(requests.includes('/api/status'));assert.equal(polling,true);
await poll();assert.equal(requests.filter(p=>p==='/api/research').length,1);
waitingResearch();await slow;assert(requests.includes('/api/frames'));waitingResearch=null;requests.length=0;
// Hiding during a request cancels it and prevents further reads/rendering.
waitingStatus=true;const status=pollStatus();const count=rendered.length;
document.hidden=true;pageVisibilityChanged();await status;
assert.equal(rendered.length,count);assert.equal(statusReading,false);requests.length=0;
await poll();assert.equal(requests.length,0);waitingStatus=null;
document.hidden=false;firmwareTransfer=true;await pollStatus();await poll();assert.equal(requests.length,0);stopStatusLoop();
})().catch(e=>{console.error(e);process.exitCode=1});
'''
        subprocess.run(['node','-e',harness+source+cases],check=True)

    def test_supplemental_fields_do_not_duplicate_focused_controls(self):
        page=(ROOT/'web/index.html').read_text()
        definitions=page[page.index('const switches ='):page.index('const detailControls =')]
        subprocess.run(['node','-e',"const assert=require('node:assert/strict');"+definitions+'''
const business=focusedFieldKeys('business'),advanced=focusedFieldKeys('advanced');
assert(business.has('tlssc_highway'));assert(!business.has('vehicle'));
assert(advanced.has('input_enabled'));assert(!advanced.has('vehicle'));
assert(!business.has('input_enabled'));assert(!advanced.has('tlssc_highway'));
'''],check=True)
