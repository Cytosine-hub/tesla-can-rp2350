// SPDX-License-Identifier: GPL-3.0-or-later
#include "tesla_port/settings_policy.hpp"
#include <cassert>
#include <iostream>
using namespace tesla_port;
static CanFrame frame(uint32_t id,uint8_t bus,uint32_t now=100){CanFrame f;f.id=id;f.bus=bus;f.dlc=8;f.timestampMs=now;f.epoch=1;return f;}
static void checksum(CanFrame& f){f.data[7]=teslaAdditiveChecksumPure(uint16_t(f.id),f.data);}
int main(){
  SettingsPolicyComposer p;FramePolicyContext c{100,100,0,2,true,false};
  auto f=frame(0x334,0);f.data[0]=2<<5;checksum(f);
  assert(!p.evaluate(f,c).valid());assert(!p.requestPedal(0,c));
  SettingsPolicyOptions o;o.config=featureDefaultsForVehicle(VEHICLE_MODEL_3_HIGHLAND);o.config.turnSignal=TURN_SIGNAL_STALKLESS;
  o.config.preview=kSettingsPolicyMask;o.fsdValue=true;o.fsdSuspendAp=true;assert(p.configure(o));
  p.evaluate(f,c);assert(p.requestPedal(0,c));auto d=p.evaluate(f,c);
  assert(d.changed==featureBit(Feature::PedalMap)&&!(d.frame.data[0]&0x60));
  assert(d.frame.data[7]==teslaAdditiveChecksumPure(0x334,d.frame.data));
  c.apState=5;d=p.evaluate(f,c);assert(d.changed==featureBit(Feature::ApDriveProfile)&&d.frame.data[2]==10);
  c.apState=6;assert(!p.evaluate(f,c).valid()); // upstream excludes FSD state 6
  c.apState=2;assert(p.evaluate(f,c).changed==featureBit(Feature::PedalMap)); // session survives AP
  c.summonPriority=true;assert(!p.evaluate(f,c).valid());c.summonPriority=false;
  auto park=frame(0x118,1);park.data[2]=1<<5;p.evaluate(park,c);assert(!p.pedalSession().active);
  assert(!p.evaluate(f,c).valid());
  assert(p.requestPedal(1,c));assert(p.requestPedal(0xff,c));assert(!p.pedalSession().active);
  assert(!p.requestPedal(3,c));
  auto stale=c;stale.now=2000;assert(!p.requestPedal(1,stale));
  f=frame(0x331,1);f.dlc=6;f.data[0]=0xc0;d=p.evaluate(f,c);assert(d.frame.data[0]==0xdb&&d.changed==featureBit(Feature::ServiceSettings));
  f=frame(0x3fd,1);f.data[7]=0x80;d=p.evaluate(f,c);assert(d.changed==featureBit(Feature::FsdSettings)&&d.frame.data[5]==0x40);
  c.apState=5;assert(!p.evaluate(f,c).valid());c.apState=2;f.data[0]=1;assert(!p.evaluate(f,c).valid());
  o.config=featureDefaultsForVehicle(VEHICLE_MODEL_YL);o.config.preview=featureBit(Feature::ServiceSettings);assert(p.configure(o));
  // YL's chassis is logical extra -> physical CAN1; its logical B is body CAN0.
  f=frame(0x331,0);f.dlc=6;assert(!p.evaluate(f,c).valid());f.bus=1;assert(p.evaluate(f,c).valid());
  o.config.preview=0;assert(p.configure(o));assert(!p.evaluate(f,c).valid());
  std::cout<<"Settings: pedal/AP ownership, Park reset, Summon exclusion, service/FSD route and mux gates passed\n";
}
