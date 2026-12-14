// SPDX-License-Identifier: GPL-3.0-or-later
#include "tesla_port/r79_preview.hpp"
#include <cassert>
#include <iostream>
using namespace tesla_port;
static CanFrame frame(uint32_t id,uint32_t now){CanFrame f;f.id=id;f.bus=1;f.timestampMs=now;f.epoch=1;f.dlc=8;return f;}
static void inputs(R79Preview& p,uint32_t now,uint8_t ap=2,uint8_t gear=1,bool aca=false,uint8_t spr=0){
  auto f=frame(0x118,now);f.data[2]=gear<<5;f.data[6]=aca?4:0;p.observe(f);
  f=frame(0x399,now);f.data[0]=ap;p.observe(f);
  f=frame(0x3f8,now);f.data[3]=spr<<4;p.observe(f);
}
static void mux(R79Preview& p,uint32_t now,uint8_t value){auto f=frame(0x3fd,now);f.data[0]=value;f.data[2]=0x0c;p.observe(f);}
static R79PreviewOptions options(uint32_t mask){R79PreviewOptions o;o.config=featureDefaultsForVehicle(4);o.config.turnSignal=2;o.config.preview=mask;o.quietReinject=true;return o;}
int main(){
  R79Preview p;assert(p.configure(options(0)));inputs(p,100);mux(p,100,1);assert(!p.service(100,true).valid);
  auto o=options(featureBit(Feature::R79));assert(p.configure(o));mux(p,100,1);assert(!p.service(100,true).valid); // unknown sources
  inputs(p,200);mux(p,200,1);assert(!p.service(200).valid); // no implicit virtual transport
  mux(p,201,1);auto first=p.service(201,true);assert(first.valid&&!first.quiet);
  assert(first.frame.data[2]==4&&(first.frame.data[5]&0x80));assert(!p.service(202,true).valid);
  assert(p.reportVirtualResult(first,false,202));assert(!p.service(206,true).valid);
  auto retry=p.service(207,true);assert(retry.valid&&retry.token!=first.token);assert(p.reportVirtualResult(retry,true,207));
  assert(!p.reportVirtualResult(retry,true,207));assert(p.status(207).virtualOk==1);
  mux(p,210,2);assert(!p.service(359,true).valid);auto quiet=p.service(360,true);assert(quiet.valid&&quiet.quiet&&quiet.deadline==550);
  assert(p.reportVirtualResult(quiet,true,360));assert(!p.service(361,true).valid);
  mux(p,400,2);mux(p,500,0);assert(!p.service(550,true).valid); // next stock cycle cancels quiet slot
  mux(p,600,2);assert(!p.service(941,true).valid);assert(p.status(941).deadlineSkips>0);
  inputs(p,1000,2,4);mux(p,1000,1);assert(!p.service(1000,true).valid); // confirmed manual D
  inputs(p,1100,5,4);mux(p,1100,1);auto active=p.service(1100,true);assert(active.valid);
  inputs(p,1101,2,4);assert(!p.reportVirtualResult(active,true,1101)); // permission revoked, old work invalid
  assert(!p.status(5000).authorized); // stale sources do not release manual suppression
  assert(p.configure(options(featureBit(Feature::Summon))));inputs(p,6000,2,1,false,0);mux(p,6000,1);
  assert(!p.service(6000,true).valid);inputs(p,6100,2,1,true,1);assert(p.status(6100).summonConfirmed);
  mux(p,6100,1);auto summon=p.service(6100,true);assert(summon.valid&&p.status(6100).priority==SUMMON_PRIORITY_ACTIVE);
  p.reportVirtualResult(summon,true,6100);assert(!p.status(6900).summonConfirmed);
  // Recovery invalidates the old template and all source evidence.
  auto f=frame(0x123,7000);f.epoch=2;p.observe(f);assert(!p.status(7000).authorized);assert(!p.service(7000,true).valid);
  o=options(featureBit(Feature::R79));o.apGate={true,R79_AP_GATE_DELAY_PURE,2,false};assert(p.configure(o));
  inputs(p,8000,5,4);mux(p,8000,1);assert(!p.service(8000,true).valid);
  inputs(p,10000,5,4);mux(p,10000,1);assert(p.service(10000,true).valid);

  // AP exit holds even with unknown gear, neutral, manual override or recovery.
  o=options(featureBit(Feature::R79));o.apGate.allowManualDriving=true;assert(p.configure(o));
  inputs(p,11000,3,4);mux(p,11000,1);auto queued=p.service(11000,true);assert(queued.valid);
  const auto rev=p.revocation();
  auto off=frame(0x399,11001);off.data[0]=1;p.observe(off);
  assert(p.status(11001).postApOffHold&&!p.status(11001).authorized&&p.revocation()!=rev);
  assert(!p.reportVirtualResult(queued,true,11001));
  mux(p,11002,2);assert(!p.service(11152,true).valid);
  inputs(p,11200,1,3);assert(p.status(11200).postApOffHold&&!p.status(11200).authorized); // N cannot release
  p.invalidate();inputs(p,11300,1,4);mux(p,11300,1);assert(!p.service(11300,true).valid);
  assert(p.configure(o));inputs(p,11400,1,4);assert(p.status(11400).postApOffHold);
  inputs(p,11500,3,4);assert(!p.status(11500).postApOffHold);
  assert(!p.service(11500,true).valid); // old template lost, wait for fresh stock
  mux(p,11501,1);assert(p.service(11501,true).valid);
  off.timestampMs=11502;p.observe(off);assert(p.status(11502).postApOffHold);
  inputs(p,11600,1,1);assert(!p.status(11600).postApOffHold); // fresh real Park
  inputs(p,11700,3,4);off.timestampMs=11701;p.observe(off);
  inputs(p,11702,1,4,true,1);assert(p.status(11702).summonConfirmed&&!p.status(11702).postApOffHold);
  std::cout<<"R79/Summon: default-off, routes, witness gates, quiet cycle, bounded retry, revocation and recovery passed\n";
}
