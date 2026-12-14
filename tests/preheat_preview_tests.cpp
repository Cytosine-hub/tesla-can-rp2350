// SPDX-License-Identifier: GPL-3.0-or-later
#include "tesla_port/preheat_preview.hpp"
#include <cassert>
#include <cstring>
#include <iostream>
using namespace tesla_port;
static CanFrame frame(uint32_t id,uint32_t now){CanFrame f;f.id=id;f.bus=0;f.timestampMs=now;f.epoch=1;f.dlc=8;return f;}
static PreheatPreviewOptions options(bool enable=true){PreheatPreviewOptions o;o.config=featureDefaultsForVehicle(4);o.config.turnSignal=2;o.config.preview=enable?featureBit(Feature::Preheat):0;return o;}
static void warm(PreheatPreview& p,uint32_t now,uint32_t id=0x82){
  auto f=frame(0x123,now);for(unsigned n=0;n<1001;++n)p.observe(f);
  f.id=id;p.observe(f);
}
int main(){
  PreheatPreview p;assert(p.configure(options(false)));warm(p,15000);assert(!p.service(15000,true).valid);
  assert(p.status(15000,true).skip==PREHEAT_SKIP_DISABLED);
  assert(p.configure(options()));warm(p,100);assert(!p.service(100,true).valid);
  assert(p.status(100,true).skip==PREHEAT_SKIP_BOOT_DELAY);
  auto f=frame(0x123,15000);p.observe(f);assert(!p.service(15000).valid);
  auto first=p.service(15000,true);assert(first.valid&&first.frame.id==0x82);
  assert(std::memcmp(first.frame.data,PREHEAT_REFERENCE_FRAME,8)==0);
  assert(!p.service(15000,true).valid);assert(p.reportVirtualResult(first,true,15000));
  assert(!p.service(15099,true).valid);auto periodic=p.service(15100,true);assert(periodic.valid);
  auto wrong=periodic;++wrong.token;assert(!p.reportVirtualResult(wrong,true,15100));
  assert(p.reportVirtualResult(periodic,false,15100));assert(!p.service(15101,true).valid);
  f=frame(0x332,15110);f.data[4]=160;p.observe(f);assert(!p.service(15110,true).valid);
  assert(!p.status(15110,true).enabled&&p.status(15110,true).autoOff==PREHEAT_AUTOOFF_TARGET);
  assert(p.configure(options()));warm(p,15000);first=p.service(15000,true);assert(first.valid);p.reportVirtualResult(first,true,15000);
  assert(!p.service(45000,true).valid);assert(p.status(45000,true).autoOff==PREHEAT_AUTOOFF_STATOR_STALL);
  assert(p.configure(options()));warm(p,15000,0x347);first=p.service(15000,true);assert(first.valid&&first.frame.id==0x347);
  assert(std::memcmp(first.frame.data,PREHEAT_REFERENCE_FRAME_347,8)==0);p.reportVirtualResult(first,true,15000);
  // HW4 uses heat-pump request as its witness; constant rear-stator power is insufficient.
  f=frame(0x266,15010);f.data[4]=20;p.observe(f);assert(!p.status(15010,true).heatWitness);
  f=frame(0x3a1,15010);f.data[0]=1;f.data[5]=2;p.observe(f);assert(p.status(15010,true).heatWitness);
  // The primary 0x082 identity wins over a previously seen 0x347.
  f=frame(0x82,15120);p.observe(f);assert(p.status(15120,true).trip==PREHEAT_TRIP_082);
  // Recovery discards warmup/identity and invalidates retained virtual feedback.
  f=frame(0x123,15130);f.epoch=2;p.observe(f);assert(p.status(15130,true).trip==PREHEAT_TRIP_UNKNOWN);
  assert(!p.reportVirtualResult(first,true,15130));assert(!p.service(15130,true).valid);
  auto invalid=options();invalid.targetCx10=501;assert(!p.configure(invalid));
  // A chassis copy cannot establish the body trip identity.
  assert(p.configure(options()));f=frame(0x82,15000);f.bus=1;p.observe(f);assert(p.status(15000,true).trip==PREHEAT_TRIP_UNKNOWN);
  std::cout<<"Preheat: default-off, boot/warmup, two trip IDs, virtual cadence, temperature/stall stops and recovery passed\n";
}
