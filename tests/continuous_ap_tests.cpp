// SPDX-License-Identifier: GPL-3.0-or-later
#include "tesla_port/continuous_ap_preview.hpp"
#include <cassert>
#include <iostream>
using namespace tesla_port;
static CanFrame frame(uint32_t id,uint8_t bus,uint32_t now) {
  CanFrame f;f.id=id;f.bus=bus;f.timestampMs=now;f.epoch=77;f.dlc=8;return f;
}
static void feed(ContinuousApPreview& p,uint32_t now,uint8_t ap,uint8_t turn=0,bool brake=false){
  auto f=frame(0x399,1,now);f.data[0]=ap;p.observe(f);
  f=frame(0x3f5,1,now);f.data[0]=turn;p.observe(f);
  f=frame(0x39d,1,now);f.dlc=3;f.data[2]=brake?2:1;p.observe(f);
  f=frame(0x118,1,now);f.data[2]=4<<5;p.observe(f);
  f=frame(0x372,0,now);f.data[2]=8;f.data[3]=2;p.observe(f);
  f=frame(0x3c2,0,now);f.data[0]=0x29;f.data[1]=0x55;f.data[6]=0x10;p.observe(f);
}
static FeatureConfiguration config(bool enabled){
  auto c=featureDefaultsForVehicle(VEHICLE_MODEL_3_HIGHLAND);c.turnSignal=TURN_SIGNAL_STALKLESS;
  c.preview=enabled?featureBit(Feature::ContinuousAp):0;return c;
}
int main(){
  ContinuousApPreview p;assert(p.configure(config(false),ContApMethod::ScrollSingle));
  feed(p,100,5,1);assert(!p.service(100,true,true).valid);
  assert(p.status().reason==ContApReason::Disabled);
  auto invalid=config(true);invalid.requested=1;assert(!p.configure(invalid,ContApMethod::ScrollSingle));
  assert(!p.configure(config(true),ContApMethod::StalkDouble));
  assert(p.configure(config(true),ContApMethod::ScrollSingle));
  feed(p,100,5,1);assert(!p.service(100,true,true).valid);
  feed(p,110,2);assert(!p.service(110,true,true).valid);
  for(uint32_t now=210;now<1110;now+=100){feed(p,now,2);assert(!p.service(now,true,true).valid);}
  feed(p,1110,2);auto press=p.service(1110,true,true);assert(press.valid);
  assert(press.command.kind==ContApCommandKind::Press&&press.frame.bus==0&&press.frame.id==0x3c2);
  assert(press.frame.epoch==77);
  assert(((press.frame.data[1]>>4)&3)==2);p.reportVirtualResult(press,true,1110);
  assert(p.status().releaseOwed);
  // A brake interruption after an accepted press must request release cleanup.
  feed(p,1120,2,0,true);auto release=p.service(1120,true,true);
  assert(release.valid&&release.command.kind==ContApCommandKind::Release&&release.frame.epoch==77);
  assert(((release.frame.data[1]>>4)&3)==1);p.reportVirtualResult(release,true,1120);
  feed(p,1121,2,0,true);assert(!p.service(1121,true,true).valid);assert(!p.status().releaseOwed);
  assert(p.configure(config(true),ContApMethod::ScrollSingle));
  feed(p,2000,5,1);p.service(2000,true,true);feed(p,2010,2);p.service(2010,true,true);
  feed(p,3010,2);assert(!p.service(3010).valid); // no implicit virtual CAN admission
  assert(p.status().reason==ContApReason::Transport);
  assert(p.configure(config(true),ContApMethod::ScrollSingle));
  feed(p,4000,5,1);p.service(4000,true,true);feed(p,4010,2);p.service(4010,true,true);
  feed(p,5010,2);auto changed=frame(0x399,1,5010);changed.epoch=2;changed.data[0]=2;p.observe(changed);
  assert(!p.service(5010,true,true).valid);assert(!p.inputs().control.seen);
  // Independent brake sources: another source's release cannot clear braking.
  feed(p,5100,2);auto applied=frame(0x145,0,5100);applied.data[3]=2<<5;p.observe(applied);
  feed(p,5101,2);p.service(5101,true,true);assert(p.inputs().brake.value==2);
  // Uptime wrap is a normal bounded age difference.
  assert(p.configure(config(true),ContApMethod::ScrollSingle));feed(p,0xfffffff0u,5,1);
  p.service(0xfffffff0u,true,true);p.service(20,true,true);assert(p.inputs().templateFresh);
  assert(p.configure(config(true),ContApMethod::ScrollSingle));
  feed(p,6000,2);p.service(6000,true,true);
  feed(p,6020,5,1);feed(p,6030,2);p.service(6030,true,true);
  assert(p.status().state==ContApState::WaitDelayAndReady);
  std::cout<<"Continuous AP: default-off, inputs, virtual press/release, cancellation, epoch and brake ownership passed\n";
}
