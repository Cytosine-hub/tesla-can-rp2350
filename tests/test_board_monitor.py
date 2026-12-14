"""Compile the C3 monitor with fake NVS, chip sensors and UART samples."""
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class BoardMonitorTests(unittest.TestCase):
    def test_storage_and_sampling(self):
        shim = r"""
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
using std::isfinite;
static uint32_t now=200, writes=0, tempReads=0;
static uint32_t millis(){return now;}
static float temperatureRead(){++tempReads;return 37.5f;}
static uint32_t getCpuFrequencyMhz(){return 160;}
static int esp_reset_reason(){return 1;}
static struct {uint32_t getHeapSize(){return 215040;}} ESP;
struct String:std::string{
  using std::string::string;
  using std::string::operator+=;
  String(float f,int):std::string(std::to_string(f)){}
  void operator+=(int n){append(std::to_string(n));}
  void operator+=(unsigned n){append(std::to_string(n));}
};
static std::string record;
struct Preferences {
  bool begin(const char*,bool){return true;}
  bool isKey(const char*){return !record.empty();}
  size_t getBytesLength(const char*){return record.size();}
  size_t getBytes(const char*,void* out,size_t n){memcpy(out,record.data(),n);return n;}
  size_t putBytes(const char*,const void* data,size_t n){
    ++writes;record.assign(static_cast<const char*>(data),n);return n;
  }
  void end(){}
};
"""
        code = r"""
#include "board_monitor.hpp"
using namespace tesla_port;
static Status s;
static void report(BoardMonitor& m){
  String json("{\"supported\":true");m.append(json,s,now-10,true);json+='}';puts(json.c_str());
}
int main(){
  BoardMonitor m;m.begin();
  assert(writes==1);
  s.bootId=123;s.uptimeMs=3500;m.observe(s.bootId);
  BoardHealth h;h.boot=123;h.uptime=3500;h.freeHeap=120000;h.heapSize=250000;
  h.temperature=384;h.mhz=150;h.service=true;h.completed=2;h.queued=3;
  m.sample(healthPacket(h,4),s,now);report(m);
  now=6000;m.loop(now,true);assert(writes==1);
  m.loop(now,false);assert(writes==2);
  for(unsigned i=0;i<100;++i){m.observe(123);m.loop(++now,false);}
  report(m);report(m);assert(writes==2&&tempReads==2);
  BoardMonitor rebooted;rebooted.begin();rebooted.observe(123);
  report(rebooted);assert(writes==3);
  s.bootId=124;rebooted.observe(s.bootId);
  rebooted.sample(healthPacket(h,5),s,now);report(rebooted);
  now+=6000;rebooted.loop(now,false);assert(writes==4);
  BoardMonitor both;both.begin();both.observe(125);report(both);
  record="bad";BoardMonitor unavailable;unavailable.begin();unavailable.observe(126);
  report(unavailable);assert(writes==5);
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            (directory/'Arduino.h').write_text(shim)
            for name in ['Preferences.h', 'esp_system.h']:
                (directory/name).touch()
            source, exe = directory/'monitor.cpp', directory/'monitor'
            source.write_text(code)
            subprocess.run(['c++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-I', tmp,
                            '-Icommon/include', '-Ifirmware/esp32-c3/src', '-isystem', 'third_party/p4can',
                            str(source), '-o', str(exe)],
                           check=True, cwd=ROOT)
            rows = [json.loads(line) for line in subprocess.check_output([exe], text=True).splitlines()]
        first, stable, again, only_c3, rp, both, corrupt = rows
        self.assertEqual(first['restarts'], 0)
        self.assertTrue(first['counts_pending'])
        self.assertEqual(stable, again)
        self.assertFalse(stable['counts_pending'])
        self.assertEqual(stable['rp_health']['service_completed'], 2)
        self.assertAlmostEqual(stable['rp_health']['temp_c'], 38.4, places=3)
        self.assertEqual(stable['temp_c'], 37.5)
        self.assertEqual((only_c3['restarts'], only_c3['rp_restarts']), (1, 0))
        self.assertNotIn('rp_health', rp)
        self.assertEqual(rp['rp_restarts'], 1)
        self.assertEqual((both['restarts'], both['rp_restarts']), (2, 2))
        self.assertNotIn('restarts', corrupt)
        self.assertNotIn('rp_restarts', corrupt)
