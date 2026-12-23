// SPDX-License-Identifier: GPL-3.0-or-later
#include "tesla_port/lighting_strobe.hpp"
#include <cassert>
#include <iostream>
using namespace tesla_port;
static CanFrame frame(uint32_t id,uint8_t bus,uint32_t now){CanFrame f;f.id=id;f.bus=bus;f.dlc=8;f.epoch=77;f.timestampMs=now;return f;}
static LightingPreviewContext parked(uint32_t now){
  LightingPreviewContext c;c.vehicle.now=now;c.gearValid=c.speedValid=true;
  c.gear=1;c.gearAt=c.speedAt=now;return c;
}
static CanFrame stalk(uint32_t now,uint8_t direction,uint8_t counter=1){
  auto f=frame(0x249,0,now);f.dlc=4;f.data[1]=uint8_t((direction<<4)|counter);
  f.data[3]=0x43;f.data[0]=leftStalkChecksumPure(f.data,counter);return f;
}
static CanFrame wheel(uint32_t now,bool pressed){
  auto f=frame(0x3c2,0,now);f.data[0]=1;f.data[5]=pressed?0x84:0x44;f.data[7]=0x80;return f;
}
static void strobeTests(){
  auto cfg=featureDefaultsForVehicle(VEHICLE_MODEL_3_LEGACY);cfg.turnSignal=TURN_SIGNAL_STALK;
  cfg.preview=featureBit(Feature::Lighting);LightingStrobe p;
  p.configure(cfg,false,true);p.observe(stalk(100,0),parked(100));assert(!p.start(parked(100)));
  p.configure(cfg,true,true);auto corrupt=stalk(100,0);corrupt.data[0]^=1;
  p.observe(corrupt,parked(100));assert(!p.start(parked(100)));
  p.observe(stalk(100,0),parked(100));auto moving=parked(100);moving.speedKphX100=100;
  moving.gear=4;assert(p.start(moving)); // D gear with nonzero speed
  auto on=p.service(moving);assert(on.valid&&on.frame.id==0x249&&on.deadline==120);
  assert(lightingStalkDirPure(on.frame.data)==1&&on.frame.data[3]==0x43);
  assert(on.frame.data[0]==leftStalkChecksumPure(on.frame.data,on.frame.data[1]&15));
  assert(p.reportResult(on,true,100));assert(!p.service(parked(119)).valid);
  p.observe(stalk(150,0,5),parked(150));auto off=p.service(parked(170));
  assert(off.valid&&lightingStalkDirPure(off.frame.data)==0);
  const auto rev=p.revocation();moving=parked(171);moving.blinkerBusy=true;
  assert(!p.service(moving).valid&&p.revocation()!=rev&&!p.reportResult(off,true,171));

  p.configure(cfg,true,true);
  auto missing=parked(200);missing.gearValid=missing.speedValid=false;
  p.observe(stalk(200,0),missing);assert(p.start(missing));on=p.service(missing);
  assert(on.valid);p.reportResult(on,true,200);missing.vehicle.now=501;
  assert(!p.service(missing).valid&&!p.active());
  p.configure(cfg,true,true);
  for(unsigned n=0;n<3;++n){
    const uint32_t t=300+n*200;
    p.observe(stalk(t,0),parked(t));p.observe(stalk(t+50,1),parked(t+50));
    p.observe(stalk(t+60,1),parked(t+60)); // one held pull, one edge
    assert(!p.service(parked(t+60)).valid);
    p.observe(stalk(t+100,0),parked(t+100));
  }
  assert(p.active());on=p.service(parked(800));assert(on.valid);
  p.reportResult(on,true,800);p.cancel();assert(!p.active());
  p.invalidate();assert(!p.start(parked(810)));

  cfg=featureDefaultsForVehicle(VEHICLE_MODEL_3_HIGHLAND);cfg.turnSignal=TURN_SIGNAL_STALKLESS;
  cfg.preview=featureBit(Feature::Lighting);p.configure(cfg,true,true);
  p.observe(wheel(1000,false),parked(1000));assert(!p.start(parked(1000))); // observe a real press first
  p.observe(wheel(1050,true),parked(1050));p.observe(wheel(1100,false),parked(1100));
  auto drive=parked(1100);drive.gear=4;drive.speedKphX100=500;assert(p.start(drive));on=p.service(drive);assert(on.valid&&on.frame.id==0x3c2);
  assert(on.frame.data[5]==0x84&&on.frame.data[7]==0x80);
  p.reportResult(on,true,1100);p.observe(wheel(1150,false),parked(1150));
  off=p.service(parked(1170));assert(off.valid&&off.frame.data[5]==0x44);
  p.reportResult(off,true,1170);
  // No catch-up sends after the absolute duration, even with fresh stock.
  for(uint32_t t=1200;t<3900;t+=100){
    p.observe(wheel(t,false),parked(t));auto f=p.service(parked(t));if(f.valid)p.reportResult(f,true,t);
  }
  assert(!p.service(parked(3900)).valid&&!p.active());
  p.configure(cfg,true,true);
  for(unsigned n=0;n<3;++n){
    const uint32_t t=4000+n*200;
    p.observe(wheel(t,false),parked(t));p.observe(wheel(t+50,true),parked(t+50));
    p.observe(wheel(t+100,false),parked(t+100));
  }
  assert(p.active());on=p.service(parked(4500));assert(on.valid);
  p.reportResult(on,false,4500);assert(p.active());assert(!p.service(parked(4501)).valid);
  for(uint32_t t=4520;t<=4580;t+=20){
    p.observe(wheel(t,false),parked(t));auto retry=p.service(parked(t));assert(retry.valid);p.reportResult(retry,false,t);
  }
  assert(!p.active()&&p.reason()==uint8_t(LightingStrobe::Stop::TxFailed));
}
static void runStrobeWindow(LightingStrobe& p,uint32_t start,uint32_t duration,bool useWheel){
  unsigned sent=0;
  uint32_t lastPullAt=start;
  for(uint32_t elapsed=0;elapsed<duration;elapsed+=20){
    const uint32_t now=start+elapsed;
    if(elapsed%20==0){
      auto raw=useWheel?wheel(now,false):stalk(now,0,uint8_t(elapsed/40)&15);
      p.observe(raw,parked(now));
    }
    auto proposal=p.service(parked(now));
    assert(p.active());
    if(proposal.valid){
      assert(int32_t(proposal.deadline-(start+duration))<=0);
      if(duration==10000&&elapsed>=9940){
        const bool released=useWheel?(proposal.frame.data[5]>>6)!=2:lightingStalkDirPure(proposal.frame.data)==0;
        assert(released);
      }
      assert(p.reportResult(proposal,true,now));++sent;
      if(useWheel){
        const bool pull=(proposal.frame.data[5]>>6)==2;
        p.observe(wheel(now+1,false),parked(now+1));
        if(pull)lastPullAt=now;
        if(!pull&&now+2-lastPullAt<=120){auto echo=wheel(now+2,true);echo.data[7]^=1;p.observe(echo,parked(now+2));}
      }
    }
  }
  assert(sent>duration/40);
  p.observe(useWheel?wheel(start+duration,false):stalk(start+duration,0),parked(start+duration));
  assert(!p.service(parked(start+duration)).valid&&!p.active());
  assert(p.reason()==uint8_t(LightingStrobe::Stop::Complete)&&p.accepted()==sent);
}
static void strobeDurationTests(){
  LightingStrobe p;
  auto cfg=featureDefaultsForVehicle(VEHICLE_MODEL_3_LEGACY);cfg.turnSignal=TURN_SIGNAL_STALK;
  cfg.preview=featureBit(Feature::Lighting);
  const uint32_t presets[]={2800,5000,10000};
  for(uint8_t choice=0;choice<3;++choice){
    p.configure(cfg,true,false,choice);
    p.observe(stalk(100,0),parked(100));assert(p.start(parked(100)));
    runStrobeWindow(p,100,presets[choice],false);
  }
  // The same preset applies when starting from the wheel's triple-press gesture.
  cfg=featureDefaultsForVehicle(VEHICLE_MODEL_3_HIGHLAND);cfg.turnSignal=TURN_SIGNAL_STALKLESS;
  cfg.preview=featureBit(Feature::Lighting);p.configure(cfg,true,true,2);
  for(unsigned i=0;i<3;++i){
    const uint32_t t=1000+i*200;
    p.observe(wheel(t,false),parked(t));p.observe(wheel(t+50,true),parked(t+50));
    p.observe(wheel(t+100,false),parked(t+100));
  }
  assert(p.active());runStrobeWindow(p,1500,10000,true);
}
int main(){
  strobeTests();strobeDurationTests();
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
