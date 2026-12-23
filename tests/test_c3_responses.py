"""Exercise the C3 JSON encoders and PlatformIO assets without opening a device."""
import gzip
import json
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import advanced
import business
from firmware_version import VERSION


class C3Responses(unittest.TestCase):
    def test_versions_legacy_fallback_and_per_slot_timestamps(self):
        source = (ROOT / 'firmware/esp32-c3/src/ota_http.inc').read_text()
        helpers = source[source.index('static bool transactUpdate('):source.index('static bool confirmRpHeld(')]
        encode = source[source.index('static String updateInfoJson('):source.index('static void configureUpdates(')]
        harness = r"""
#include "tesla_port/model.hpp"
#include "tesla_port/update_model.hpp"
#include <cassert>
#include <cstdio>
#include <map>
#include <string>
using namespace tesla_port;
struct String:std::string {
  using std::string::operator+=;
  using std::string::operator=;
  void operator+=(uint8_t n){append(std::to_string(n));}
  void operator+=(uint32_t n){append(std::to_string(n));}
};
static std::map<std::string,uint32_t> times;
struct Preferences {
  bool begin(const char*,bool){return true;}
  void end(){}
  void putUInt(const char* k,uint32_t t){times[k]=t;}
  uint32_t getUInt(const char* k,uint32_t fallback){return times.count(k)?times.at(k):fallback;}
};
constexpr int ESP_PARTITION_SUBTYPE_APP_OTA_0=16,ESP_PARTITION_SUBTYPE_APP_OTA_1=17;
struct Partition{uint32_t subtype;} current{16},other{17};
static const auto *c3Target=&other;
static auto esp_ota_get_running_partition(){return &current;}
static uint8_t updateArmed=0,pairResumeState=0;
static uint32_t updateArmEpoch=1797139500,updateArmAt=UINT32_MAX-999,sequence;
static uint32_t millis(){return 1000;}
static UpdateHeader uploadHeader;
static constexpr uint32_t port_c3_build_epoch=1797139345;
static constexpr char port_c3_version[]="0.2.0";
static bool c3Trial=false,c3Previous=true,legacy=false,timeout=false,matching=false;
static unsigned queries=0;
static struct {uint32_t bootId=99;} latest;
static struct {bool acknowledged;ResultCode code;Packet data;} bridgeReply;
static bool linked(){return true;}
static bool exchangePacket(const Packet& p,PacketType type,uint32_t){
  ++queries;UpdateRequest r;assert(readUpdateRequest(p,r)&&!r.boot);
  assert(type==PacketType::UpdateState);
  bridgeReply.acknowledged=!timeout;
  bridgeReply.code=legacy&&r.op==6?ResultCode::Invalid:ResultCode::Ok;
  auto& d=bridgeReply.data.payload;d[0]=r.op==6?2:1;d[3]=7;
  put32(d+4,latest.bootId);put32(d+24,0x10200000);put32(d+28,1797139300);
  d[32]=matching?0:1;d[33]=matching?2:12;d[34]=matching?0:3;
  return !timeout;
}
"""
        cases = r"""
int main(){
  uploadHeader.target=1;put32(bridgeReply.data.payload+20,0x10200000);rememberUpdateTime();
  assert(!updateTime(1,0x10002000,1)&&!updateTime(1,0x10200000,1797139503));
  uploadHeader.target=2;updateArmEpoch+=10;rememberUpdateTime();
  assert(!updateTime(2,16,1)&&updateTime(2,17,1)==1797139512);
  current.subtype=17;
  puts(updateInfoJson().c_str());assert(queries==1);
  current.subtype=16;legacy=true;puts(updateInfoJson().c_str());assert(queries==3);
  timeout=true;puts(updateInfoJson().c_str());assert(queries==4);
  updateArmEpoch=0;rememberUpdateTime();assert(!updateTime(2,17,1));
  assert(!pairedFirmwareReady()&&queries==4); // cached mismatch, no repeated UART query
  ++latest.bootId;assert(!pairedFirmwareReady()&&queries==5); // timeout after reboot
  timeout=false;legacy=false;matching=true;assert(pairedFirmwareReady()&&queries==6);
  assert(pairedFirmwareReady()&&queries==6); // matching cached for this boot

}
"""
        with tempfile.TemporaryDirectory() as directory:
            cpp, exe = Path(directory) / 'update.cpp', Path(directory) / 'update'
            cpp.write_text(harness + helpers + encode + cases)
            subprocess.run(['c++', '-std=c++17', '-Icommon/include', '-isystem', 'third_party/p4can',
                            str(cpp), '-o', str(exe)],
                           cwd=ROOT, check=True)
            current, legacy, timeout = map(json.loads, subprocess.check_output([str(exe)], text=True).splitlines())
        self.assertEqual((current['c3_version'], current['rp_version']), ('0.2.0', '1.12.3'))
        self.assertEqual((current['c3_updated_epoch'], current['rp_updated_epoch']), (1797139512, 1797139502))
        self.assertNotIn('rp_version', legacy)
        self.assertEqual(legacy['rp_capabilities'], 7)
        self.assertEqual(legacy['c3_updated_epoch'], 0)
        self.assertNotIn('rp_build_epoch', timeout)
        self.assertEqual(timeout['rp_capabilities'], 0)

    def test_pair_resume_after_c3_restart_without_browser(self):
        source = (ROOT / 'firmware/esp32-c3/src/ota_http.inc').read_text()
        resume = source[source.index('static void servicePairResume(){'):source.index('static void updateAbort()')]
        harness = r"""
#include "tesla_port/model.hpp"
#include "tesla_port/system_model.hpp"
#include <cassert>
using namespace tesla_port;
static uint32_t now=1000,resumeStarted=0,resumeNext=0,resumeRequestedBoot=0,c3RestartAt=0,updateArmed=0;
static uint8_t pairResumeState=1;
static bool c3Trial=true,uploadStarted=false,online=true,pairedVersionMatches=true,held=true,failCommand=false;
static struct {uint32_t rpBuild=456;} pairResume;
static struct {uint32_t bootId=17;} latest;
static struct {Packet data;ResultCode code=ResultCode::Ok;bool received=true;bool held(){return ::held;}} bridgeReply;
static unsigned queries=0,reboots=0,clears=0;
static uint32_t rpBuild=456;
static uint32_t millis(){return now;}
static bool linked(){return online;}
static bool readRpUpdateInfo(){++queries;auto* d=bridgeReply.data.payload;put32(d+4,latest.bootId);put32(d+28,rpBuild);return true;}
static bool clearPairResume(){++clears;return true;}
static void cancelPairResume(bool failed){pairResumeState=failed?3:0;clearPairResume();}
static bool transactSystem(const SystemCommand& c){
 if(c.op==3){assert(c.boot==latest.bootId);++reboots;return !failCommand;}
 assert(c.op==0);return true;
}
"""
        cases = r"""
int main(){
 servicePairResume();assert(!queries&&!reboots); // Must wait for the C3 trial.
 c3Trial=false;online=false;servicePairResume();assert(!queries&&!reboots);
 now+=2000;online=true;servicePairResume();assert(queries==1&&reboots==1&&pairResumeState==1);
 now+=2000;servicePairResume();assert(reboots==1); // no duplicate reboot on the same boot
 latest.bootId++;held=false;now+=2000;servicePairResume();assert(pairResumeState==2&&clears==1);
 servicePairResume();assert(reboots==1&&clears==1);
 pairResumeState=1;resumeStarted=resumeNext=resumeRequestedBoot=0;held=true;rpBuild=999;
 servicePairResume();assert(pairResumeState==3&&reboots==1&&clears==2); // mismatched RP stays held
 pairResumeState=1;resumeStarted=resumeNext=resumeRequestedBoot=0;rpBuild=456;online=false;
 servicePairResume();now+=91000;servicePairResume();assert(pairResumeState==3&&reboots==1&&clears==3);
 pairResumeState=1;resumeStarted=resumeNext=resumeRequestedBoot=0;online=true;failCommand=true;
 servicePairResume();assert(reboots==2&&pairResumeState==1);now+=2000;failCommand=false;
 servicePairResume();assert(reboots==3&&pairResumeState==1);held=false;latest.bootId++;now+=2000;
 servicePairResume();assert(pairResumeState==2&&clears==4);
}
"""
        with tempfile.TemporaryDirectory() as directory:
            cpp, exe = Path(directory) / 'resume.cpp', Path(directory) / 'resume'
            cpp.write_text(harness + resume + cases)
            subprocess.run(['c++', '-std=c++17', '-Icommon/include', '-isystem', 'third_party/p4can',
                            str(cpp), '-o', str(exe)], cwd=ROOT, check=True)
            subprocess.run([str(exe)], check=True)

    def test_embedded_assets_match_usb_contract(self):
        with tempfile.TemporaryDirectory() as directory:
            class Env:
                def subst(self, key):
                    return {'$PROJECT_DIR': ROOT / 'firmware/esp32-c3', '$BUILD_DIR': directory}[key]

                def Append(self, **kwargs):
                    self.includes = kwargs['CPPPATH']

            env = Env()
            context = runpy.run_path(str(ROOT / 'tools/embed_web.py'),
                                     init_globals={'env': env, 'Import': lambda name: None})
            assets = context['assets']
            self.assertEqual(json.loads(gzip.decompress(assets['business_schema_gz'])), business.schema())
            self.assertEqual(json.loads(gzip.decompress(assets['advanced_schema_gz'])), advanced.SCHEMA)
            self.assertEqual(gzip.decompress(assets['dashboard_gz']), (ROOT / 'web/index.html').read_bytes())
            self.assertIn(f'port_c3_version[] = "{VERSION}"', (Path(env.includes[0]) / 'dashboard.hpp').read_text())

    def test_status_and_frozen_exports(self):
        source = (ROOT / 'firmware/esp32-c3/src/main.cpp').read_text()
        harness = r'''
#include "tesla_port/research_capture.hpp"
#include "bridge_reply.hpp"
#include <cstdio>
#include <string>
#include <cassert>
using namespace tesla_port;
struct String:std::string{
  using std::string::string;
  using std::string::operator+=;
  using std::string::operator=;
  String(const std::string& s):std::string(s){}
  String(unsigned n):std::string(std::to_string(n)){}
  String(int n):std::string(std::to_string(n)){}
  void operator+=(unsigned char n){append(std::to_string(n));}
  void operator+=(unsigned n){append(std::to_string(n));}
  void operator+=(int n){append(std::to_string(n));}
};
static BridgeReply bridgeReply;
static Status latest;
static Decoder decoder;
static bool statusSeen=false;
static uint32_t statusAt=10;
static uint32_t millis(){return 100;}
static bool linked(){return statusSeen;}
struct {
  bool compact=false,landscape=false;
  std::string header(std::string key)const{
    if(key=="X-Dashboard-Compact" && compact)return "1";
    if(key=="X-Dashboard-Screen" && landscape)return "home";
    return "";
  }
} server;
namespace route_ble {void appendStatus(String& j,bool wanted){if(wanted)j+=",\"navigation\":{\"active\":true}";}}
static String quotedApName(){return "\"TCAN\"";}
'''
        actions = r'''
int main(){
  puts(statusJson().c_str());
  statusSeen=true;
  latest.buses[2].lastRxAgeMs=0;
  latest.buses[0].rx=UINT32_MAX;
  latest.gear=4;
  for(int32_t speed:{0,1,-1,10005,INT32_MIN,INT32_MAX}){
    latest.speedKphX100=speed;
    puts(statusJson().c_str());
  }
  ResearchCapture<8,32> capture;
  assert(capture.start(ResearchMode::Raw,0));
  CanFrame f;f.bus=2;f.id=257;f.epoch=1;f.dlc=2;f.data[1]=0xfe;
  for(unsigned n=0;n<8;++n){
    f.timestampMs=n+1;
    capture.observe(f,n+1);
  }
  assert(capture.mark(5,100));
  capture.stop();
  for(bool segments:{false,true}){
    assert(capture.page(capture.status().session,0,1,bridgeReply.data,segments));
    puts(researchJson().c_str());
  }
  server.compact=true;
  puts(statusJson("ready").c_str());
  server.landscape=true;
  puts(statusJson().c_str());
  statusSeen=false;
  puts(statusJson().c_str());
}
'''
        fragments = [source[source.index('static String statusJson('):source.index('static String framesJson()')],
                     source[source.index('static String researchJson()'):source.index('static void researchHttp(')]]
        with tempfile.TemporaryDirectory() as directory:
            cpp = Path(directory) / 'test.cpp'
            exe = Path(directory) / 'test'
            cpp.write_text(harness + f'constexpr char port_c3_version[]="{VERSION}";\n' + ''.join(fragments) + actions)
            subprocess.run(['c++', '-std=c++17', '-Icommon/include', '-Ifirmware/esp32-c3/src',
                            '-isystem', 'third_party/p4can', str(cpp), '-o', str(exe)], cwd=ROOT, check=True)
            rows = [json.loads(line) for line in subprocess.check_output([str(exe)], text=True).splitlines()]
        self.assertIsNone(rows[0]['status_age_ms'])
        self.assertEqual(rows[0]['version'], VERSION)
        self.assertEqual([row['speed_kph'] for row in rows[1:7]], [0, .01, -.01, 100.05, -21474836.48, 21474836.47])
        self.assertEqual(rows[1]['buses'][0]['rx'], 0xffffffff)
        self.assertIsNone(rows[1]['buses'][0]['last_rx_age_ms'])
        self.assertEqual(rows[1]['buses'][2]['last_rx_age_ms'], 0)
        self.assertEqual(rows[1]['gear'], 4)
        self.assertEqual(rows[7]['kind'], 'records')
        self.assertEqual(rows[7]['rows'][-1]['data'], '00FE')
        self.assertEqual(rows[8]['kind'], 'segments')
        self.assertEqual(rows[8]['rows'], [dict(trigger_ms=100, first=0, count=8, events=1,
                                               label=5, truncated=True, complete=True)])
        full, compact, landscape, offline = rows[6], rows[9], rows[10], rows[11]
        self.assertTrue(compact['compact'])
        self.assertEqual(compact['setup_step'], 'ready')
        self.assertNotIn('setup_step',landscape)
        for key in ('gear', 'gear_valid', 'speed_kph', 'speed_valid', 'ap_state', 'ap_valid',
                    'boot_id', 'linked', 'status_age_ms', 'profile'):
            self.assertEqual(compact[key], full[key])
        for bus in compact['buses']:
            self.assertEqual(set(bus), {'index', 'mode', 'bitrate', 'last_rx_age_ms'})
            for key in bus:
                self.assertEqual(bus[key], full['buses'][bus['index']][key])
        self.assertLess(len(json.dumps(compact)), len(json.dumps(full)) * .6)
        self.assertNotIn('navigation', compact)
        self.assertTrue(landscape['navigation']['active'])
        self.assertFalse(offline['linked'])
        self.assertNotIn('navigation', offline)
