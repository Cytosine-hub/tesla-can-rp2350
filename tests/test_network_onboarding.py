"""Verify AP shutdown timing, reboot-only recovery, and first-use page guidance."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class NetworkOnboardingTests(unittest.TestCase):
    def test_ap_stays_closed_until_reboot_and_ota_defers_shutdown(self):
        firmware = (ROOT / 'firmware/esp32-c3/src/main.cpp').read_text()
        networks = (ROOT / 'firmware/esp32-c3/src/wifi_networks.inc').read_text()
        apply = networks[networks.index('static void applyStationConnection('):networks.index('static void connectStation(')]
        close = firmware[firmware.index('static void serviceHotspotClosure('):firmware.index('static bool onManagementHotspot(')]
        harness = r'''
#include <cassert>
#include <cstdint>
#include <string>
static bool apReady=true,stationEnabled=true,passwordRequired=false,c3Trial=false;
static uint32_t apCloseAt=0,now=100,updateArmed=0,uploadStarted=0,resetToken=0,c3RestartAt=0;
static std::string stationSsid="phone",stationPass="test-password";
static uint32_t millis(){return now;}
namespace route_ble {static bool pairing=false;static bool pending(){return pairing;}}
static bool hotspotPasswordRequired(){return passwordRequired;}
static constexpr int WL_CONNECTED=1,WIFI_OFF=0,WIFI_STA=1,WIFI_AP=2,WIFI_AP_STA=3;
struct {
 int connected=1,currentMode=WIFI_AP_STA,modeCalls=0;
 bool canSwitch=true;
 int status(){return connected;}
 bool mode(int next){++modeCalls;if(canSwitch)currentMode=next;return canSwitch;}
 void begin(const char*,const char*){connected=0;}
 void disconnect(bool,bool){connected=0;}
} WiFi;
'''
        cases = r'''
int main(){
 passwordRequired=true;serviceHotspotClosure();assert(apCloseAt==0&&apReady);
 passwordRequired=false;route_ble::pairing=true;serviceHotspotClosure();assert(apCloseAt==0&&apReady);
 route_ble::pairing=false;serviceHotspotClosure();assert(apCloseAt==30100);
 now=30099;serviceHotspotClosure();assert(apReady);
 c3Trial=true;serviceHotspotClosure();assert(apCloseAt==0&&apReady);
 now=40000;c3Trial=false;serviceHotspotClosure();assert(apCloseAt==70000);
 updateArmed=1;serviceHotspotClosure();assert(apCloseAt==0&&apReady);
 updateArmed=0;uploadStarted=1;serviceHotspotClosure();assert(apCloseAt==0&&apReady);
 uploadStarted=0;serviceHotspotClosure();
 WiFi.connected=0;serviceHotspotClosure();assert(apCloseAt==0&&apReady);
 WiFi.connected=1;now=50000;serviceHotspotClosure();assert(apCloseAt==80000);
 now=80000;WiFi.canSwitch=false;serviceHotspotClosure();assert(apReady);
 WiFi.canSwitch=true;serviceHotspotClosure();assert(!apReady&&WiFi.currentMode==WIFI_STA);
 WiFi.connected=0;now+=60000;const int calls=WiFi.modeCalls;
 serviceHotspotClosure();assert(!apReady&&WiFi.modeCalls==calls);
 applyStationConnection(false);assert(!apReady&&WiFi.currentMode==WIFI_OFF);
 applyStationConnection(true);assert(!apReady&&WiFi.currentMode==WIFI_STA);
 WiFi.connected=1;serviceHotspotClosure();assert(!apReady&&apCloseAt==0);
 // Boot alone restores the AP and a new connected grace period.
 apReady=true;WiFi.currentMode=WIFI_AP_STA;serviceHotspotClosure();assert(apCloseAt==now+30000);
 applyStationConnection(false);assert(apReady&&WiFi.currentMode==WIFI_AP&&apCloseAt==0);
 // uint32 timer rollover is handled with signed deadline comparison.
 stationEnabled=true;WiFi.connected=1;now=UINT32_MAX-10000;
 serviceHotspotClosure();now+=29999;serviceHotspotClosure();assert(apReady);
 now+=1;serviceHotspotClosure();assert(!apReady);
}
'''
        with tempfile.TemporaryDirectory() as directory:
            cpp, binary = Path(directory)/'network.cpp', Path(directory)/'network'
            cpp.write_text(harness+apply+close+cases)
            subprocess.run(['c++', '-std=c++17', str(cpp), '-o', str(binary)], check=True)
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
renderWiFi({...connected,ap_close_seconds:29});
assert.equal($('network-guide').hidden,true);
assert.equal($('wifi-domain').hidden,false);
assert.match($('wifi-hotspot-state').textContent,/29 秒/);
renderWiFi({...connected,ap:false,ap_close_seconds:0});
assert.match($('wifi-hotspot-state').textContent,/重启 C3/);
renderWiFi(null);assert.equal($('network-guide').hidden,true);
'''
        subprocess.run(['node','-e',harness+source+cases], check=True)
