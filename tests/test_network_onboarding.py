"""Verify automatic management hotspot recovery and first-use guidance."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class NetworkOnboardingTests(unittest.TestCase):
    def test_hotspot_tracks_lan_and_preserves_maintenance_and_pairing(self):
        firmware = (ROOT / 'firmware/esp32-c3/src/main.cpp').read_text()
        networks = (ROOT / 'firmware/esp32-c3/src/wifi_networks.inc').read_text()
        online = networks[networks.index('static bool stationOnline()'):networks.index('static String wifiJson()')]
        policy = firmware[firmware.index('static bool networkMaintenanceActive(){'):firmware.index('static bool onManagementHotspot(')]
        harness = r'''
#include "connection_quality.hpp"
#include <cassert>
#include <cstdint>
#include <string>
static bool networkReady=false,apReady=false,stationEnabled=true,passwordRequired=false;
static StationQuality stationQuality;
static bool c3Trial=false,stationApplyPending=false,wifiScanning=false;
static uint32_t updateArmed=0,uploadStarted=0,resetToken=0,c3RestartAt=0;
static std::string ssid="custom-hotspot",apPassword="test-password";
namespace route_ble {static bool pairing=false;static bool pending(){return pairing;}}
static bool hotspotPasswordRequired(){return passwordRequired;}
static constexpr int WL_CONNECTED=1,WIFI_OFF=0,WIFI_STA=1,WIFI_AP=2,WIFI_AP_STA=3;
struct IPAddress{
 uint32_t value;
 IPAddress(unsigned a,unsigned b,unsigned c,unsigned d):value(a<<24|b<<16|c<<8|d){}
};
struct {
 int connected=0,currentMode=WIFI_STA,modeCalls=0,starts=0;
 uint32_t ip=0;
 bool canSwitch=true,configured=true;
 int status(){return connected;}
 uint32_t localIP(){return ip;}
 bool mode(int next){++modeCalls;if(canSwitch)currentMode=next;return canSwitch;}
 bool softAP(const char* name,const char* password){
   ++starts;assert(name==ssid && password==apPassword);return true;
 }
 bool softAPConfig(IPAddress ip, IPAddress gw, IPAddress mask){
   assert(ip.value==0xc0a80401 && gw.value==ip.value && mask.value==0xffffff00);
   return configured;
 }
} WiFi;
'''
        cases = r'''
int main(){
 uint32_t now=100;
 serviceManagementHotspot(now);assert(!WiFi.modeCalls); // Invalid/unloaded credentials.
 networkReady=true;serviceManagementHotspot(now);
 assert(apReady && WiFi.currentMode==WIFI_AP_STA && WiFi.starts==1);
 WiFi.connected=WL_CONNECTED;serviceManagementHotspot(now);assert(apReady); // No IP yet.
 WiFi.ip=0x0a000002;serviceManagementHotspot(now);assert(apReady); // Stale driver status.
 stationQuality.acquired();WiFi.ip=0;serviceManagementHotspot(now);assert(apReady);
 WiFi.ip=0x0a000002;
 for(auto* flag:{&passwordRequired,&route_ble::pairing,&c3Trial,&wifiScanning,&stationApplyPending}){
   *flag=true;serviceManagementHotspot(now);assert(apReady);*flag=false;
 }
 for(auto* flag:{&updateArmed,&uploadStarted,&resetToken,&c3RestartAt}){
   *flag=1;serviceManagementHotspot(now);assert(apReady);*flag=0;
 }
 serviceManagementHotspot(now);
 assert(!apReady && WiFi.currentMode==WIFI_STA);
 const int calls=WiFi.modeCalls;
 for(unsigned n=0;n<1000;++n)serviceManagementHotspot(now+=100);
 assert(WiFi.modeCalls==calls);
 stationQuality.disconnected(now,0);serviceManagementHotspot(now); // DHCP loss, stale WL_CONNECTED.
 assert(apReady && WiFi.currentMode==WIFI_AP_STA && WiFi.starts==2);
 for(unsigned n=0;n<1000;++n)serviceManagementHotspot(now+=100);
 assert(WiFi.starts==2);
 stationQuality.acquired();WiFi.canSwitch=false;now=UINT32_MAX-2000;
 serviceManagementHotspot(now);assert(apReady);
 WiFi.canSwitch=true;serviceManagementHotspot(now+4999);assert(apReady);
 serviceManagementHotspot(now+5000);assert(!apReady);
 now+=6000;
 WiFi.connected=0;WiFi.configured=false;serviceManagementHotspot(now);
 assert(!apReady && WiFi.currentMode==WIFI_STA);
 WiFi.configured=true;serviceManagementHotspot(now+4999);assert(!apReady);
 serviceManagementHotspot(now+5000);assert(apReady);
 WiFi.connected=1;serviceManagementHotspot(now+5100);assert(!apReady);
 stationEnabled=false;serviceManagementHotspot(now+5200);
 assert(apReady && WiFi.currentMode==WIFI_AP);
}
'''
        with tempfile.TemporaryDirectory() as directory:
            cpp, binary = Path(directory)/'network.cpp', Path(directory)/'network'
            cpp.write_text(harness+online+policy+cases)
            subprocess.run(['c++', '-std=c++17', '-I',str(ROOT/'firmware/esp32-c3/src'),
                            str(cpp), '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True)

    def test_first_use_routes_password_then_wifi_and_shows_shutdown(self):
        page = (ROOT / 'web/index.html').read_text()
        source = page[page.index('function renderWiFi(state)'):page.index('function firmwareVersion(')]
        harness = r'''
const assert=require('node:assert/strict');
const document={hidden:false};
const fields=new Map(),location={hash:''};
const $=id=>{
 if(!fields.has(id))fields.set(id,{setAttribute(k,v){this[k]=v},removeAttribute(k){delete this[k]}});
 return fields.get(id);
};
let maintenanceBusy=false,firmwareTransfer=false,wifiScanPending=false;
function renderSavedNetworks(){}
'''
        cases = r'''
renderWiFi({ap:true,password_change_required:true,station_configured:false});
assert.equal(location.hash,'devices');
assert.equal($('network-guide').hidden,false);
assert.equal($('wifi-save').disabled,true);
assert.match($('network-guide-title').textContent,/第 1 步/);
// A new page session after the password-change reboot advances to Wi-Fi.
networkGuideChecked=false;
renderWiFi({ap:true,password_change_required:false,station_configured:false});
assert.equal(location.hash,'wireless');
assert.equal($('wifi-save').disabled,false);
assert.match($('network-guide-title').textContent,/第 2 步/);
const connected={ap:true,password_change_required:false,station_configured:true,
 station_connected:true,station_ip:'172.20.10.2',mdns_ready:true,local_hostname:'zzb.local'};
renderWiFi({...connected,ap:false});
assert.equal($('network-guide').hidden,true);
assert.equal($('wifi-domain').hidden,false);
assert.match($('wifi-hotspot-state').textContent,/断开时会自动恢复/);
renderWiFi({...connected,station_connected:false});
assert.match($('wifi-hotspot-state').textContent,/192[.]168[.]4[.]1/);
assert.equal($('wifi-access').hidden,true);
renderWiFi({...connected,station_connected:false,station_enabled:true,station_retry_paused:true});
assert.match($('wifi-state').textContent,/直连.*暂停.*手动/);
renderWiFi(null);assert.equal($('network-guide').hidden,true);
'''
        subprocess.run(['node','-e',harness+source+cases], check=True)
