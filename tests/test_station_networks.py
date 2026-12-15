"""Exercise the C3 network store, HTTP mutations and nonblocking reconnect loop."""
from pathlib import Path
import subprocess
import tempfile
import unittest
ROOT = Path(__file__).resolve().parents[1]

class StationNetworksTests(unittest.TestCase):
    def test_store_routes_scan_and_driver_rotation(self):
        harness = r'''
#include "tesla_port/station_profiles.hpp"
#include "connection_quality.hpp"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <map>
#include <string>
#include <vector>
using namespace tesla_port;
struct String:std::string {
 using std::string::string;
 String(const std::string& s):std::string(s){}
 String(unsigned n):std::string(std::to_string(n)){}
 String(int n):std::string(std::to_string(n)){}
 bool isEmpty()const{return empty();}
 void toCharArray(char* d,size_t n)const{const auto c=std::min(n-1,size());memcpy(d,data(),c);d[c]=0;}
};
static std::map<std::string,std::vector<char>> store;
static bool rejectWrite=false;
struct Preferences {
 bool begin(const char* name,bool){assert(std::string(name)=="port-wifi");return true;}
 void end(){}
 size_t getBytesLength(const char* key){return store[key].size();}
 size_t getBytes(const char* key,void* out,size_t n){if(store[key].size()!=n)return 0;memcpy(out,store[key].data(),n);return n;}
 size_t putBytes(const char* key,const void* in,size_t n){if(rejectWrite)return 0;const auto p=static_cast<const char*>(in);store[key].assign(p,p+n);return n;}
 String getString(const char*,const char* fallback){return fallback;}
 void remove(const char* key){store.erase(key);}
};
static StationQuality stationQuality;
static uint32_t now=100;
static uint32_t millis(){return now;}
static bool stationEnabled=false,apReady=true,mdnsReady=true,passwordRequired=false,maintenance=false,origin=true;
static String stationSsid,stationPass;
static constexpr char kLocalDomain[]="zzb.local";
static bool hotspotPasswordRequired(){return passwordRequired;}
static bool networkMaintenanceActive(){return maintenance;}
static bool localOrigin(){return origin;}
static bool validHotspotName(const String& s){return s.size()>0&&s.size()<=32&&validUtf8Label(s.c_str(),s.size());}
static bool parseNumber(const String& s,uint32_t& n){if(s!="0"&&s!="1")return false;n=s=="1";return true;}
static constexpr int WL_CONNECTED=1,WIFI_OFF=0,WIFI_STA=1,WIFI_AP=2,WIFI_AP_STA=3,WIFI_SCAN_RUNNING=-1,WIFI_SCAN_FAILED=-2,WIFI_AUTH_OPEN=0;
static constexpr int AP_HAS_CLIENT_BIT=4,ESP_OK=0;
struct wifi_sta_list_t{int num;};
struct {String toString(){return "172.20.10.2";}} address;
struct {
 int connected=0,currentMode=WIFI_AP,starts=0,scanState=WIFI_SCAN_FAILED;
 int clients=0,clientChecks=0,disconnects=0,scans=0;
 bool delayedEvent=false,listFailed=false;
 int getStatusBits(){return clients && !delayedEvent ? AP_HAS_CLIENT_BIT : 0;}
 String name;bool async=false;std::vector<String> found;
 int status(){return connected;}
 bool mode(int next){currentMode=next;return true;}
 void begin(const char* n,const char*){name=n;++starts;connected=0;}
 void disconnect(bool,bool){++disconnects;connected=0;}
 auto localIP(){return address;}
 int scanComplete(){return scanState;}
 void scanDelete(){scanState=WIFI_SCAN_FAILED;}
 int scanNetworks(bool a,bool,bool,int){++scans;async=a;scanState=WIFI_SCAN_RUNNING;return scanState;}
 String SSID(int i){return found.at(i);}
 int RSSI(int){return -55;}
 int encryptionType(int){return 3;}
} WiFi;
static int esp_wifi_ap_get_sta_list(wifi_sta_list_t* list){
 ++WiFi.clientChecks;list->num=WiFi.clients;return WiFi.listFailed?-1:ESP_OK;
}
static void esp_wifi_scan_stop(){WiFi.scanState=WIFI_SCAN_FAILED;}
struct {
 std::vector<std::pair<String,String>> form;int code=0;String response;
 int args(){return int(form.size());}
 String argName(int n){return form.at(n).first;}
 String arg(const char* name){for(auto& p:form)if(p.first==name)return p.second;return "";}
 bool hasArg(const char* name){for(auto& p:form)if(p.first==name)return true;return false;}
 void send(int status,const char*,const String& body){code=status;response=body;}
 void sendHeader(const char*,const char*){}
} server;
struct StationSettings{uint8_t enabled=0;char ssid[33]{};char password[64]{};};
'''
        cases = r'''
static void add(const char* name,const char* password="test-password"){
 server.form={{"enabled","1"},{"ssid",name},{"password",password}};stationHttp();if(server.code==200){now+=500;serviceStationNetworks();}
}
static void op(const char* action,const char* name){server.form={{"op",action},{"ssid",name}};stationHttp();if(server.code==200){now+=500;serviceStationNetworks();}}
static void reboot(){stationProfiles={};stationEnabled=false;stationSsid="";stationPass="";loadStationSettings();}
int main(){
 // Prior firmware's saved network migrates once and survives boot.
 StationSettings old;old.enabled=1;strcpy(old.ssid,"driver-a");strcpy(old.password,"test-password");
 Preferences p;p.putBytes("station",&old,sizeof(old));reboot();
 assert(stationProfiles.count==1 && stationEnabled && stationSsid=="driver-a");
 assert(store.count("station")==0 && store["networks"].size()==295);
 add("driver-b");assert(server.code==200 && stationProfiles.count==2 && WiFi.name=="driver-b");
 add("driver-c");assert(server.code==200 && stationProfiles.count==3);
 auto bytes=store["networks"];
 add("driver-d");assert(server.code==409 && store["networks"]==bytes);
 add("driver-c","changed-password");assert(server.code==200 && stationProfiles.count==3);
 assert(server.response.find("changed-password")==String::npos);
 reboot();assert(stationProfiles.count==3 && stationProfiles.preferred==2 && stationPass=="changed-password");
 // A failed NVS write never applies the requested connection or forget.
 rejectWrite=true;op("forget","driver-a");assert(server.code==500 && stationProfiles.count==3);
 rejectWrite=false;
 // A direct client need not open the web page. No RF activity or driver
 // list polling during a long session, even with two clients and millis wrap.
 now=UINT32_MAX-20000;WiFi.clients=2;op("connect","driver-a");
 const int initial=WiFi.starts,manualDisconnects=WiFi.disconnects;
 tryAutomaticStation(1); // An automatic attempt at boot is gated too.
 for(int tick=1;tick<=2400;++tick){
   if(tick==1200)WiFi.clients=1;
   now+=100;serviceStationNetworks();
   assert(WiFi.starts==initial && !WiFi.clientChecks && !WiFi.scans && !stationAutoAttempts);
   assert(WiFi.disconnects==manualDisconnects);
 }
 assert(wifiJson().find("\"station_retry_paused\":true")!=String::npos);
 assert(wifiJson().find("\"connecting\":true")==String::npos);
 // An explicit scan remains available. Reading its result cannot start one.
 server.form={};stationScanHttp(true);assert(wifiScanning && WiFi.scans==1);
 WiFi.scanState=0;serviceStationNetworks();stationScanHttp(false);
 assert(!wifiScanning && WiFi.scans==1 && WiFi.starts==initial);
 // Only the last departure starts a full minute. A returning client resets it.
 WiFi.clients=0;serviceStationNetworks();
 now+=59999;serviceStationNetworks();assert(WiFi.starts==initial);
 WiFi.clients=1;now++;serviceStationNetworks();
 WiFi.clients=0;now=UINT32_MAX-15000;serviceStationNetworks();
 now+=59999;serviceStationNetworks();assert(WiFi.starts==initial);
 ++now;serviceStationNetworks();
 assert(WiFi.starts==initial+1 && WiFi.name=="driver-b" && stationAutoAttempts==1 && lastStationAutoAt==now);
 // Cancel only an automatic attempt in flight, once. Do not skip any profiles.
 const int beforeJoin=WiFi.disconnects;
 WiFi.clients=1;now+=100;serviceStationNetworks();
 const int cancelled=WiFi.disconnects;
 assert(cancelled==beforeJoin+1 && !automaticAttempt);
 now+=60000;serviceStationNetworks();assert(WiFi.disconnects==cancelled);
 WiFi.clients=0;serviceStationNetworks();now+=59999;serviceStationNetworks();assert(WiFi.starts==initial+1);
 ++now;serviceStationNetworks();assert(WiFi.name=="driver-c" && stationAutoAttempts==2);
 // On a late association event or failed client lookup the retry is deferred.
 WiFi.clients=1;WiFi.delayedEvent=true;now+=60000;serviceStationNetworks();
 assert(WiFi.starts==initial+2);
 WiFi.clients=0;WiFi.delayedEvent=false;WiFi.listFailed=true;now+=60000;serviceStationNetworks();
 assert(WiFi.starts==initial+2);
 WiFi.listFailed=false;
 // A manual connection bypasses the countdown, and normal rotation resumes after 60 s.
 op("connect","driver-a");assert(WiFi.name=="driver-a" && WiFi.starts==initial+3);
 now+=59999;serviceStationNetworks();assert(WiFi.name=="driver-a");
 ++now;serviceStationNetworks();assert(WiFi.name=="driver-b");
 apReady=false;connectStation(2);const int starts=WiFi.starts,checks=WiFi.clientChecks;
 WiFi.connected=WL_CONNECTED;stationQuality.acquired();serviceStationNetworks();
 tryAutomaticStation(0);assert(WiFi.starts==starts && WiFi.connected==WL_CONNECTED);
 now+=360000;serviceStationNetworks();assert(WiFi.starts==starts);
 stationQuality.disconnected(now,0);serviceStationNetworks();assert(WiFi.starts==starts);
 assert(wifiJson().find("172.20.10.2")==String::npos);
 WiFi.connected=0;stationQuality.disconnected(now+100,4);
 now+=59999;serviceStationNetworks();assert(WiFi.starts==starts);
 now++;serviceStationNetworks();assert(WiFi.name=="driver-c" && WiFi.starts==starts+1);
 now+=60000;serviceStationNetworks();assert(WiFi.name=="driver-a");
 maintenance=true;now+=60000;serviceStationNetworks();assert(WiFi.name=="driver-a");maintenance=false;
 assert(WiFi.clientChecks==checks);
 // Forget another driver does not interrupt the current connection.
 WiFi.connected=WL_CONNECTED;stationQuality.acquired();op("forget","driver-b");assert(server.code==200 && WiFi.connected==WL_CONNECTED && stationProfiles.count==2);
 op("forget","driver-a");assert(server.code==200 && WiFi.name=="driver-c");
 // Disabled automatic connection retains profiles across reboot.
 server.form={{"enabled","0"}};stationHttp();assert(stationEnabled && stationApplyPending);now+=500;serviceStationNetworks();assert(server.code==200 && !stationEnabled && WiFi.currentMode!=WIFI_OFF);
 reboot();assert(!stationEnabled && stationProfiles.count==1);
 apReady=true;WiFi.clients=1;const int beforeEnable=WiFi.starts;
 server.form={{"enabled","1"}};stationHttp();now+=500;serviceStationNetworks();assert(server.code==200 && stationEnabled);
 now+=60000;serviceStationNetworks();assert(WiFi.starts==beforeEnable);
 op("connect","driver-c");assert(WiFi.starts==beforeEnable+1);
 apReady=false;WiFi.clients=0;serviceStationNetworks();
 // Invalid, duplicate, foreign-origin and onboarding requests are rejected.
 add("bad","short");assert(server.code==400);
 server.form={{"enabled","1"},{"enabled","0"}};stationHttp();assert(server.code==400);
 origin=false;add("bad");assert(server.code==403);origin=true;
 passwordRequired=true;add("bad");assert(server.code==409);passwordRequired=false;
 // Scanning never forces an extra connection attempt.
 server.form={};stationScanHttp(true);assert(server.code==200 && wifiScanning && WiFi.async && WiFi.currentMode==WIFI_STA);
 const int before=WiFi.starts;now+=1000;serviceStationNetworks();assert(WiFi.starts==before);
 add("blocked");assert(server.code==409);
 WiFi.found={"phone\"<>&","phone\"<>&","driver-c",""};WiFi.scanState=4;
 serviceStationNetworks();assert(!wifiScanning && WiFi.starts==before);
 assert(wifiScanResult.find("phone\\\"<>&")!=String::npos);
 stationScanHttp(false);assert(server.response==wifiScanResult && server.response.find("password")==String::npos);
 server.form={};stationScanHttp(true);now+=20000;serviceStationNetworks();assert(!wifiScanning && wifiScanResult.find("\"failed\":true")!=String::npos);
 // Last deletion disables retries and clears credentials, including old legacy keys.
 op("forget","driver-c");assert(server.code==200 && stationProfiles.count==0 && !stationEnabled);
 assert(WiFi.currentMode!=WIFI_OFF);
 apReady=true;WiFi.clients=1;server.form={};stationScanHttp(true);assert(WiFi.currentMode==WIFI_AP_STA);
 WiFi.scanState=0;serviceStationNetworks();assert(!wifiScanning && WiFi.currentMode==WIFI_AP);
 reboot();assert(stationProfiles.count==0 && !stationEnabled);
 // Forgetting the selected profile while direct must not scan for another.
 add("one");add("two");const int added=WiFi.starts;op("forget","two");
 now+=61000;serviceStationNetworks();assert(WiFi.starts==added && stationSsid=="one");
 WiFi.clients=0;serviceStationNetworks();now+=60000;serviceStationNetworks();
 assert(WiFi.starts==added+1 && WiFi.name=="one");
 // A real IP lease supersedes the pending attempt. Do not tear it down
 // during a handover, even while the AP still has a client.
 WiFi.clients=1;WiFi.connected=WL_CONNECTED;stationQuality.acquired();
 serviceStationNetworks();now+=90000;serviceStationNetworks();
 assert(WiFi.connected==WL_CONNECTED && WiFi.starts==added+1);
 stationQuality.disconnected(now,4);WiFi.connected=0;
 serviceStationNetworks();now+=90000;serviceStationNetworks();assert(WiFi.starts==added+1);
 WiFi.clients=0;serviceStationNetworks();now+=59999;serviceStationNetworks();
 assert(WiFi.starts==added+1);
 ++now;serviceStationNetworks();assert(WiFi.starts==added+2 && WiFi.name=="one");
 // Timer rollover, fixed capacity and corrupt persisted structure validation.
 add("two");now=UINT32_MAX-10000;connectStation(0);now+=59999;serviceStationNetworks();assert(WiFi.name=="one");now++;serviceStationNetworks();assert(WiFi.name=="two");
 StationProfiles bad=stationProfiles;bad.count=4;assert(!bad.valid());bad=stationProfiles;bad.preferred=2;assert(!bad.valid());
 bad=stationProfiles;bad.entries[0].ssid[32]='x';assert(!bad.valid());
 bad=stationProfiles;bad.entries[1]=bad.entries[0];assert(!bad.valid());
 store["networks"][0]=99;reboot();assert(!stationEnabled && !stationProfiles.count);
}
'''
        source = (ROOT/'firmware/esp32-c3/src/wifi_networks.inc').read_text()
        with tempfile.TemporaryDirectory() as directory:
            cpp, binary = Path(directory)/'wifi.cpp', Path(directory)/'wifi'
            cpp.write_text(harness+source+cases)
            subprocess.run(['c++','-std=c++17','-I',str(ROOT/'common/include'),
                            '-I',str(ROOT/'firmware/esp32-c3/src'),str(cpp),'-o',str(binary)],check=True)
            subprocess.run([str(binary)],check=True)

    def test_page_lists_limits_scan_and_failed_save(self):
        page=(ROOT/'web/index.html').read_text()
        source=page[page.index('async function c3Action('):page.index('let hotspotEditable')]
        harness=r'''
const assert=require('node:assert/strict');
class Element {
 constructor(){this.children=[];this.dataset={};this.value='';this.hidden=false;this.textContent='';}
 append(...items){this.children.push(...items);}
 replaceChildren(...items){this.children=items;}
 scrollIntoView(){} focus(){}
 set innerHTML(value){throw Error('Network names must never become HTML');}
}
const fields=new Map();const $=id=>{if(!fields.has(id))fields.set(id,new Element());return fields.get(id);};
const document={createElement(){return new Element()},querySelectorAll(){return []}};
let maintenanceBusy=false,firmwareTransfer=false,result={},error=null,calls=[];
const updateErrors={};
function updateControls(){wifiControls();}
function renderWiFi(state){renderSavedNetworks(state);}
async function readJson(path,body){calls.push({path,body});if(error)throw error;return result;}
'''
        cases=r'''
(async()=>{
const saved=[{ssid:'<img src=x onerror=alert(1)>',secured:true},{ssid:'司机二',secured:true}];
let warnings=0;
globalThis.confirm=msg=>{warnings++;assert.match(msg,/自动开启/);assert.doesNotMatch(msg,/重启 C3/);return false;};
renderSavedNetworks({ap:false,saved:[saved[1]],station_enabled:true,station_ssid:'司机二'});
await c3Action('/api/wifi',{op:'forget',ssid:'司机二'});
await c3Action('/api/wifi',{enabled:0});
assert.equal(warnings,2);assert.equal(calls.length,0);
renderSavedNetworks({saved,station_enabled:true});
assert.equal($('wifi-saved-count').textContent,'2 / 3');
assert.equal($('wifi-saved').children[0].children[0].children[0].textContent,saved[0].ssid);
openWiFiEditor('司机二',true);assert.equal($('station-ssid').value,'司机二');assert.equal($('wifi-editor').hidden,false);
$('wifi-save').onclick();assert.equal(calls.length,0);assert.match($('wifi-editor-message').textContent,/密码/);
$('station-password').value='test-password';error=Error('wifi_save_failed');
await c3Action('/api/wifi',{enabled:1,ssid:'司机二',password:'test-password'},'wifi-editor-message');
assert.equal($('wifi-editor').hidden,false);assert.match($('wifi-editor-message').textContent,/保存失败/);assert.equal(maintenanceBusy,false);
error=null;result={saved:[...saved,{ssid:'第三位',secured:true}],station_enabled:true};
await c3Action('/api/wifi',{enabled:1,ssid:'第三位',password:'test-password'});
assert.equal($('wifi-saved-count').textContent,'3 / 3');assert.equal($('station-password').value,'');assert.equal($('wifi-editor').hidden,true);
openWiFiEditor('第四位',true);assert.equal($('wifi-editor').hidden,true);assert.match($('maintenance-message').textContent,/最多保存 3/);
openWiFiEditor('司机二',true);assert.equal($('wifi-editor').hidden,false);$('wifi-cancel').onclick();assert.equal($('station-password').value,'');
result={scanning:true,networks:[]};await scanWiFi();assert.equal(wifiScanPending,true);assert.equal($('wifi-add').disabled,true);
result={scanning:false,networks:[{ssid:'手机热点',secured:true,rssi:-40}]};await scanWiFi(false);assert.equal(wifiScanPending,false);assert.equal($('wifi-found').children.length,1);
assert.equal($('wifi-add').disabled,false);
error=Error('offline');await scanWiFi();assert.equal(wifiScanPending,false);assert.match($('wifi-scan-state').textContent,/失败/);
renderSavedNetworks(null);assert.equal($('wifi-add').disabled,true);assert.equal($('wifi-saved').children.length,1);
renderSavedNetworks({saved:[],password_change_required:true});assert.equal($('wifi-save').disabled,true);
})().catch(error=>{console.error(error);process.exitCode=1});
'''
        subprocess.run(['node','-e',harness+source+cases],check=True)
