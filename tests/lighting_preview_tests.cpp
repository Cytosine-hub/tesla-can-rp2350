// SPDX-License-Identifier: GPL-3.0-or-later
#include "tesla_port/lighting_preview.hpp"
#include <cassert>
#include <iostream>
using namespace tesla_port;
static CanFrame frame(uint32_t id,uint8_t bus,uint32_t now){CanFrame f;f.id=id;f.bus=bus;f.dlc=8;f.epoch=77;f.timestampMs=now;return f;}
int main(){
  LightingPreview p;LightingPreviewOptions o;o.config=featureDefaultsForVehicle(VEHICLE_MODEL_3_HIGHLAND);o.config.turnSignal=TURN_SIGNAL_STALKLESS;o.brakeMode=1;
  LightingPreviewContext c;c.vehicle={100,100,0,5,true,false};c.gearValid=c.speedValid=true;c.gear=4;c.gearAt=c.speedAt=100;c.speedKphX100=1000;
  auto body=frame(0x3e9,0,100);body.data[1]=0xa5;body.data[7]=teslaAdditiveChecksumPure(0x3e9,body.data);
  auto brake=frame(0x145,1,100);brake.data[3]=0x40;
  assert(p.configure(o));p.observe(body,c);p.observe(brake,c);assert(!p.service(c,true).valid);
  o.config.preview=featureBit(Feature::Lighting);assert(p.configure(o));p.observe(body,c);p.observe(brake,c);
  assert(!p.service(c).valid); // transport permission is never implicit
  p.observe(body,c);p.observe(brake,c);auto raise=p.service(c,true);assert(raise.valid&&!raise.stalk);
  assert(raise.frame.epoch==77);
  assert(raise.frame.bus==0&&raise.frame.id==0x3e9&&(raise.frame.data[2]&0x40));
  assert(raise.frame.data[1]==0xa5&&raise.frame.data[7]==teslaAdditiveChecksumPure(0x3e9,raise.frame.data));
  assert(!p.service(c,true).valid);auto wrong=raise;++wrong.token;assert(!p.reportVirtualResult(wrong,true,100));
  assert(p.reportVirtualResult(raise,true,100));assert(!p.reportVirtualResult(raise,true,100));
  c.vehicle.now=c.gearAt=c.speedAt=130;brake.timestampMs=130;brake.data[3]=0;p.observe(brake,c);
  auto release=p.service(c,true);assert(release.valid&&!(release.frame.data[2]&0x40));p.reportVirtualResult(release,true,130);
  // With stale drive inputs a new lamp request must not be raised.
  c.vehicle.now=700;brake.timestampMs=700;brake.data[3]=0x40;p.observe(brake,c);assert(!p.service(c,true).valid);
  // Generation changes reject all feedback retained by the caller.
  p.invalidate();assert(!p.reportVirtualResult(raise,true,701));assert(!p.service(c,true).valid);
  o.brakeMode=3;assert(!p.configure(o));
  o.brakeMode=1;o.config=featureDefaultsForVehicle(VEHICLE_MODEL_YL);o.config.preview=featureBit(Feature::Lighting);
  assert(p.configure(o));p.observe(body,c);assert(!p.service(c,true).valid); // no Body controls on YL
  std::cout<<"Lighting: default-off, byte preservation, virtual feedback, release, stale inputs and generation passed\n";
}
