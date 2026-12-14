// SPDX-License-Identifier: GPL-3.0-or-later
#include "tesla_port/frame_policy.hpp"
#include <cassert>
#include <cstring>
#include <iostream>
using namespace tesla_port;
static FramePolicyOptions options(uint32_t mask) {
  FramePolicyOptions o;o.config=featureDefaultsForVehicle(VEHICLE_MODEL_3_HIGHLAND);
  o.config.turnSignal=TURN_SIGNAL_STALKLESS;o.config.preview=mask;return o;
}
static CanFrame frame(uint32_t id,uint8_t bus=1) {
  CanFrame f;f.bus=bus;f.id=id;f.dlc=8;f.epoch=1;f.timestampMs=100;return f;
}
static void checksum(CanFrame& f){f.data[7]=teslaAdditiveChecksumPure(uint16_t(f.id),f.data);}
int main(){
  FramePolicyContext context{100,100,100,5,true,false};FramePolicyComposer composer;
  for(auto id:{0x399u,0x293u,0x3f8u,0x238u,0x7ffu,0x3fdu})assert(!composer.evaluate(frame(id),context).valid());
  auto o=options(kFramePolicyMask);o.ulcOffHighway=1;o.blindSpot=2;o.confirmFree=true;o.alcOffHighway=true;
  o.country=COUNTRY_OVERRIDE_US_PURE;o.mapRegion=MAP_REGION_KR_PURE;
  assert(composer.configure(o));
  auto source=frame(0x399);source.data[0]=5;source.data[5]=4<<2;source.data[6]=0xf0;checksum(source);
  auto decision=composer.evaluate(source,context);
  assert(decision.changed==(featureBit(Feature::NagTsl9)|featureBit(Feature::IsaChime)));
  assert(decision.frame.data[5]==4&&decision.frame.data[1]==0x20&&decision.frame.data[6]==0);
  assert(decision.frame.data[7]==teslaAdditiveChecksumPure(0x399,decision.frame.data));
  assert(source.data[5]==16&&source.data[1]==0); // never edit the receive buffer
  source.data[7]^=1;assert(!composer.evaluate(source,context).valid());
  source=frame(0x399,0);source.data[0]=5;source.data[5]=16;checksum(source);
  assert(!composer.evaluate(source,context).valid()); // Highland uses B
  source=frame(0x293);source.data[3]=3;checksum(source);decision=composer.evaluate(source,context);
  assert(decision.changed==featureBit(Feature::AutoLaneChange));assert((decision.frame.data[3]&3)==1);
  source=frame(0x3f8);source.data[0]=2;decision=composer.evaluate(source,context);
  assert(decision.changed==featureBit(Feature::UlcSnooze));assert(!(decision.frame.data[0]&2));
  assert((decision.frame.data[1]&0x80)&&(decision.frame.data[6]&0x30)==0x20);
  auto stale=context;stale.apAt=100-1501u;assert(!composer.evaluate(source,stale).valid());
  source=frame(0x3fd);source.data[0]=1;source.data[5]=8;source.data[6]=2;decision=composer.evaluate(source,context);
  assert(decision.changed==(featureBit(Feature::DriverMonitoring)|featureBit(Feature::VisionControl)));
  assert(!decision.frame.data[5]&&!decision.frame.data[6]);
  source=frame(0x238);source.data[2]=156;checksum(source);
  assert(!composer.evaluate(source,context).valid()); // AP is not an R79 permission
  context.r79Authorized=true;decision=composer.evaluate(source,context);
  assert(decision.changed==featureBit(Feature::Country));assert(countryOverrideRead238CountryPure(decision.frame.data,8)==840);
  source=frame(0x7ff,0);source.data[0]=3;source.data[1]=0xa1;decision=composer.evaluate(source,context);
  assert(decision.changed==featureBit(Feature::MapRegion));assert(decision.frame.data[1]==0xa7);
  context.r79At=100-1501u;assert(!composer.evaluate(source,context).valid());context.r79At=100;
  for(unsigned n=0;n<3;++n){auto bad=source;bad.flags=n+1;assert(!composer.evaluate(bad,context).valid());}
  auto bad=source;bad.epoch=0;assert(!composer.evaluate(bad,context).valid());
  bad=source;bad.dlc=7;assert(!composer.evaluate(bad,context).valid());
  bad=source;bad.timestampMs=100-1501u;assert(!composer.evaluate(bad,context).valid());
  o.config.requested=1;assert(!composer.configure(o));o.config.requested=0;
  o.config.preview|=featureBit(Feature::Preheat);assert(!composer.configure(o));
  o=options(featureBit(Feature::NagTsl9));o.config.vehicle=VEHICLE_MODEL_3_LEGACY;o.config.turnSignal=TURN_SIGNAL_STALK;
  assert(composer.configure(o));source=frame(0x39b,0);source.data[0]=5;source.data[5]=16;checksum(source);
  assert(composer.evaluate(source,context).changed==featureBit(Feature::NagTsl9));
  // A new driver epoch discards the old AP-session downgrade window.
  o.tsl9Window=TSL9_DOWNGRADE_FIRST_12S_PURE;assert(composer.configure(o));
  composer.evaluate(source,context);
  for(uint32_t now=1000;now<13000;now+=1000){source.timestampMs=now;context.now=now;composer.evaluate(source,context);}
  source.timestampMs=13000;context.now=13000;
  assert(!composer.evaluate(source,context).valid());
  source.epoch=2;assert(composer.evaluate(source,context).valid());
  o=options(0);assert(composer.configure(o));assert(!composer.evaluate(source,context).valid());
  std::cout<<"Frame policy composition: default-off, 8 policies, routes, CRC, expiry and epoch passed\n";
}
