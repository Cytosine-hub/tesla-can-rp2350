// SPDX-License-Identifier: GPL-3.0-or-later
#include "tesla_port/shift_preview.hpp"
#include <cassert>
#include <iostream>
using namespace tesla_port;
struct Fixture {
  ShiftPreview p;uint32_t now=100,tick=0;bool pressed=false;uint8_t gear=1;
  void feed(){
    using namespace gearhintv12live;
    for(uint8_t s=0;s<SignalCount;++s){
      CanFrame f;f.epoch=1;f.timestampMs=now;f.dlc=8;f.id=kSignalIds[s];f.bus=s<=Rear?1:0;
      if(s==Gear){f.data[2]=gear<<5;f.data[4]=0;}
      if(s==Brake)f.data[3]=pressed?0xcf:0x2f;
      if(s==Speed){f.data[1]=(500&15)<<4;f.data[2]=500>>4;}
      if(s==Steering){f.data[2]=0;f.data[3]=0x60;}
      if(s==LeftDoors)f.data[0]=0x22;
      if(s==RightDoors){f.data[0]=0x22;f.data[7]=2;}
      if(s==Buckle)f.data[6]=2|(2<<2);
      if(s==Front||s==Rear){uint64_t word=uint64_t(tick&3)<<54;for(unsigned n=0;n<6;++n)word|=uint64_t(n?500:s==Front?200:50)<<(9*n);for(unsigned n=0;n<7;++n)f.data[n]=uint8_t(word>>(8*n));}
      else if(counterValue(s,f.data)>=0)f.data[1]=uint8_t((f.data[1]&0xf0)|(tick&15));
      const int pos=checksumPosition(s);if(pos>=0)f.data[pos]=checksum(f.id,f.data,pos);p.observe(f);
    }
    CanFrame t;t.id=0x229;t.bus=0;t.dlc=3;t.epoch=1;t.timestampMs=now;t.data[1]=tick&15;t.data[0]=gearshift::v12Checksum(0,tick&15);t.data[2]=1;p.observe(t);
  }
  ShiftProposal step(){feed();auto out=p.service(now,true);now+=40;++tick;return out;}
};
static ShiftPreviewOptions options(bool enabled){ShiftPreviewOptions o;o.config=featureDefaultsForVehicle(3);o.config.preview=enabled?featureBit(Feature::SmartShift):0;o.shift.protocol=gearshift::Protocol::V12;o.shift.speedBus=0;return o;}
int main(){
  Fixture f;assert(f.p.configure(options(false)));for(unsigned n=0;n<30;++n)assert(!f.step().valid);
  assert(f.p.reason()==gearshift::Deny::Disabled);assert(f.p.configure(options(true)));
  for(unsigned n=0;n<30;++n)assert(!f.step().valid);
  f.pressed=true;auto shift=f.step();
  if(!shift.valid)std::cerr<<"deny="<<gearshift::denyName(f.p.reason())<<" prearm="<<gearhintv12live::reasonName(f.p.prearm().reason)<<" candidate="<<unsigned(f.p.prearm().candidate)<<" blocked="<<f.p.prearm().blockedSignal<<"\n";
  assert(shift.valid&&shift.frame.id==0x229&&shift.frame.bus==0);
  assert(((shift.frame.data[1]>>4)&7)==4);assert(f.p.reportVirtualResult(shift,true,f.now-40));
  for(unsigned n=0;n<5;++n)assert(!f.step().valid);
  f.gear=4;assert(!f.step().valid);assert(f.p.engineState().state==gearshift::ExecutionState::Confirmed);
  for(unsigned n=0;n<20;++n)assert(!f.step().valid); // held brake never creates another request
  auto source=CanFrame{};source.id=0x123;source.bus=0;source.epoch=2;source.timestampMs=f.now;f.p.observe(source);
  assert(!f.p.reportVirtualResult(shift,true,f.now));for(unsigned n=0;n<5;++n)assert(!f.step().valid);
  // Fresh enable with a held brake still needs a physical release and press.
  Fixture held;held.pressed=true;assert(held.p.configure(options(true)));for(unsigned n=0;n<40;++n)assert(!held.step().valid);
  auto bad=options(true);bad.shift.maxSpeedKph=99;assert(!held.p.configure(bad));
  std::cout<<"Shift: default-off, typed V12 proposal, brake epoch, confirmation, held brake and recovery passed\n";
}
