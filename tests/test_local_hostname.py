"""Check domain-based management requests and advertised access links offline."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class LocalHostnameTests(unittest.TestCase):
    def test_domain_origin_keeps_cross_origin_protection(self):
        firmware = (ROOT / 'firmware/esp32-c3/src/main.cpp').read_text()
        source = next(line for line in firmware.splitlines() if line.startswith('static bool localOrigin()'))
        harness = r'''
#include <cassert>
#include <string>
using String=std::string;
static constexpr char kLocalDomain[]="zzb.local";
static bool mdnsReady=true,stationEnabled=true;
static constexpr int WL_CONNECTED=1;
struct Address {String toString(){return "172.20.10.2";}};
struct {int connected=1;int status(){return connected;} Address localIP(){return {};}} WiFi;
struct {
 String host,origin;bool hasOrigin=true;
 String hostHeader(){return host;}
 bool hasHeader(const char*){return hasOrigin;}
 String header(const char*){return origin;}
} server;
'''
        cases = r'''
int main(){
 server.host="zzb.local";server.origin="http://zzb.local";assert(localOrigin());
 server.origin="http://untrusted.example";assert(!localOrigin());
 server.origin="http://zzb.local.untrusted.example";assert(!localOrigin());
 server.host="zzb.local.untrusted.example";assert(!localOrigin());
 server.host="zzb.local";server.origin="http://zzb.local";
 mdnsReady=false;assert(!localOrigin());
 server.host="192.168.4.1";server.origin="http://192.168.4.1";assert(localOrigin());
 server.host="172.20.10.2";server.origin="http://172.20.10.2";assert(localOrigin());
 WiFi.connected=0;assert(!localOrigin());
 mdnsReady=true;server.host="zzb.local";server.hasOrigin=false;assert(localOrigin());
 server.host="untrusted.example";assert(!localOrigin());
}
'''
        with tempfile.TemporaryDirectory() as directory:
            cpp, binary = Path(directory)/'origin.cpp', Path(directory)/'origin'
            cpp.write_text(harness + source + cases)
            subprocess.run(['c++', '-std=c++17', str(cpp), '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True)

    def test_domain_link_tracks_connection_and_mdns_availability(self):
        page = (ROOT / 'web/index.html').read_text()
        source = page[page.index('function renderWiFi(state)'):page.index('function firmwareVersion(')]
        harness = r'''
const assert=require('node:assert/strict');
const document={hidden:false};
const fields=new Map();
const $=id=>{
 if(!fields.has(id))fields.set(id,{setAttribute(k,v){this[k]=v},removeAttribute(k){delete this[k]}});
 return fields.get(id);
};
let maintenanceBusy=false,firmwareTransfer=false,response=null,wifiScanPending=false;
function renderSavedNetworks(){}
async function readJson(){if(response instanceof Error)throw response;return response;}
'''
        cases = r'''
(async()=>{
const state={station_connected:true,station_ip:'172.20.10.2',mdns_ready:true,local_hostname:'zzb.local'};
renderWiFi(state);
assert.equal($('wifi-domain').hidden,false);
assert.equal($('wifi-access-link').href,'http://172.20.10.2/');
renderWiFi({...state,station_ip:'192.168.43.8'});
assert.equal($('wifi-domain').hidden,false);
assert.equal($('wifi-access-link').href,'http://192.168.43.8/');
renderWiFi({...state,mdns_ready:false});
assert.equal($('wifi-domain').hidden,true);
assert.equal($('wifi-access').hidden,false);
renderWiFi({...state,station_connected:false});
assert.equal($('wifi-domain').hidden,true);
assert.equal($('wifi-access').hidden,true);
assert.equal($('wifi-access-link').href,undefined);
for(const station_ip of ['0.0.0.0','999.2.3.4','javascript:alert(1)']){
 renderWiFi({...state,station_ip});assert.equal($('wifi-access').hidden,true);
 assert.equal($('wifi-domain').hidden,true);
}
response=state;await refreshWiFi();assert.equal($('wifi-domain').hidden,false);
response=new Error('offline');await refreshWiFi();
assert.equal($('wifi-domain').hidden,true);assert.equal($('wifi-access').hidden,true);
assert.equal(wifiReading,false);
})().catch(error=>{console.error(error);process.exitCode=1});
'''
        subprocess.run(['node', '-e', harness + source + cases], check=True)
