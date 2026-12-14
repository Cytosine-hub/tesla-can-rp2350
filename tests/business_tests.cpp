// SPDX-License-Identifier: GPL-3.0-or-later
#include "tesla_port/business_runtime.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>
using namespace tesla_port;
using F=BusinessField;
static BusinessSettings configured(uint32_t mask=0){BusinessSettings s;s[F::Vehicle]=4;s[F::Turn]=2;s[F::PreviewMask]=mask;s[F::ContinuousMethod]=2;return s;}
static CanFrame frame(uint32_t id,uint32_t at=100,uint8_t bus=1){CanFrame f;f.id=id;f.dlc=8;f.bus=bus;f.epoch=1;f.timestampMs=at;return f;}
static BusinessState fixture(){BusinessState s;s.settings=configured(featureBit(Feature::Tlssc)|featureBit(Feature::FsdSettings));s.generation=9;s.at=1700;s.observed=123;s.decisions=2;s.lastFeatures=featureBit(Feature::Tlssc);s.lastAt=1600;s.last=frame(0x3fd,1600);s.last.data[4]=0xc0;s.apFresh=true;s.apState=5;s.counts[21]=2;s.reasons[21]=2;return s;}
static void wire(){
  uint8_t raw[kBusinessSettingsSize]{};BusinessSettings s,out;
  assert(writeBusinessSettings(s,raw,sizeof(raw))&&readBusinessSettings(raw,sizeof(raw),out));
  assert(out[F::PreviewMask]==0&&out.configuration().requested==0&&!BusinessRuntime{}.execution());
  raw[95]=1;out=configured();assert(!readBusinessSettings(raw,sizeof(raw),out)&&out[F::Vehicle]==4);
  auto p=businessSnapshotPacket(fixture(),123);BusinessState state;
  assert(readBusinessSnapshot(p,state)&&state.lastFeatures==featureBit(Feature::Tlssc)&&state.counts[21]==2);
  for(size_t offset: {size_t(0),size_t(116),size_t(133),size_t(135),size_t(253)}){
    auto bad=p;bad.payload[offset]=255;assert(!readBusinessSnapshot(bad,state));
  }
  uint8_t wire[kWireCapacity];auto n=encodePacket(p,wire,sizeof(wire));assert(n&&n<=kWireCapacity);Decoder decoder;Packet decoded;bool found=false;
  for(size_t i=0;i<n;++i)if(decoder.feed(wire[i],decoded))found=true;
  assert(found&&decoded.size==254&&readBusinessSnapshot(decoded,state));
  BusinessState fresh;auto restore=businessRestorePacket(configured(),7,1);
  assert(restore.size==100&&readBusinessConfiguration(restore,fresh,out)&&out[F::PreviewMask]==0);
  fresh.generation=2;assert(!readBusinessConfiguration(restore,fresh,out));fresh.generation=1;fresh.settings=configured();assert(!readBusinessConfiguration(restore,fresh,out));
  fresh={};restore.payload[6]=1;assert(!readBusinessConfiguration(restore,fresh,out));
  auto cmd=commandPacket(1,{Operation::GetBusinessSnapshot,0,0});Command c;assert(readCommand(cmd,c));cmd.payload[1]=1;assert(!readCommand(cmd,c));
}
static void configRanges(){
  // Public schema acceptance must agree with every subordinate adapter. Invalid
  // forms leave the previous configuration and generation unchanged.
  BusinessRuntime r;auto base=configured(kBusinessPreviewMask);assert(r.configure(base,100));
  for(size_t n=0;n<size_t(F::Count);++n)for(auto value:{kBusinessFields[n].minimum,kBusinessFields[n].maximum}){
    auto s=base;s.values[n]=value;const auto before=r.snapshot(100);
    if(businessSettingsValid(s))assert(r.configure(s,100));
    else {assert(!r.configure(s,100));assert(r.snapshot(100).generation==before.generation);}
  }
  for(uint8_t model=1;model<=5;++model){auto s=base;s[F::Vehicle]=model;s[F::Turn]=model==4?2:1;s[F::ContinuousMethod]=(model==3||model==5)?1:2;
    if(model==1)s[F::PreviewMask]&=~featureBit(Feature::ContinuousAp);
    assert(businessSettingsValid(s)&&r.configure(s,100));}
  auto s=base;s[F::PreviewMask]=featureBit(Feature::S3xyBle);assert(!businessSettingsValid(s));
}
static void composedAndOff(){
  BusinessRuntime r;auto s=configured(featureBit(Feature::Tlssc)|featureBit(Feature::FsdSettings));s[F::FsdValue]=1;assert(r.configure(s,0));
  auto ap=frame(0x399);ap.data[0]=5;r.observe(ap,100);auto mux=frame(0x3fd);mux.data[7]=0x80;r.observe(mux,100);
  auto state=r.snapshot(100);assert(state.decisions==1&&state.counts[20]==1&&state.counts[21]==1);
  assert(state.last.data[4]==0xc0&&state.last.data[5]==0x40); // one shared MUX0 proposal
  s.disarm();assert(r.configure(s,101));mux.timestampMs=102;r.observe(mux,102);
  state=r.snapshot(102);assert(state.decisions==2&&state.lastFeatures==featureBit(Feature::Tlssc)&&state.last.data[4]==0);
  r.observe(mux,102);r.service(5000);assert(r.snapshot(5000).decisions==2); // cleanup is once
  auto bad=s;bad[F::BusB]=0;assert(!r.configure(bad,6000)&&!r.configuration()[F::PreviewMask]);
}
static void epochAndIndependentPolicies(){
  BusinessRuntime r;auto s=configured(featureBit(Feature::AutoLaneChange));assert(r.configure(s,0));
  auto initialAp=frame(0x399);initialAp.data[0]=5;r.observe(initialAp,100);auto f=frame(0x293);f.data[3]=3;f.data[7]=teslaAdditiveChecksumPure(0x293,f.data);r.observe(f,100);auto a=r.snapshot(100);assert(a.counts[1]==1);
  f.timestampMs=200;f.epoch=2;initialAp.timestampMs=200;initialAp.epoch=2;r.observe(initialAp,200);r.observe(f,200);auto b=r.snapshot(200);assert(b.generation==a.generation+1&&b.counts[1]==2);
  auto ap=frame(0x399,210);ap.epoch=2;ap.data[0]=3;r.observe(ap,210);assert(r.snapshot(210).apFresh);assert(!r.snapshot(1711).apFresh);
  r.invalidate(1800);assert(!r.snapshot(1800).lastFeatures&&!r.snapshot(1800).apFresh);
  s=configured(featureBit(Feature::R79)|featureBit(Feature::AutoLaneChange));s[F::R79Quiet]=1;assert(r.configure(s,0));
  ap=frame(0x399,100);ap.data[0]=3;r.observe(ap,100);
  auto mux=frame(0x3fd,101);mux.data[0]=1;r.observe(mux,101);mux.timestampMs=110;mux.data[0]=2;r.observe(mux,110);
  const auto before=r.snapshot(110);f=frame(0x293,260);f.data[3]=3;f.data[7]=teslaAdditiveChecksumPure(0x293,f.data);r.observe(f,260);auto after=r.snapshot(260);
  assert(after.counts[1]==before.counts[1]+1); // quiet R79 must not swallow this frame
  assert(after.counts[3]>before.counts[3]);
}
static void actions(){
  BusinessActionGate gate;BusinessAction a{1,2,3,4,5,500,0,1,8};BusinessAction decoded;
  auto p=businessActionPacket(a,123);assert(readBusinessAction(p,decoded)&&decoded.token==5);
  assert(!gate.admit(a,2,2)&&!gate.admit(a,1,3));assert(gate.admit(a,1,2)&&!gate.admit(a,1,2));
  ++a.token;a.age=501;assert(!gate.admit(a,1,2));a.age=0;assert(gate.admit(a,1,2));
  p.payload[26]=1;assert(!readBusinessAction(p,decoded));a.action=255;assert(!businessActionValid(a));
  BusinessRuntime r;auto s=configured(featureBit(Feature::UlcSnooze));assert(r.configure(s,0));assert(!r.action(1,100));
  auto ap=frame(0x399);ap.data[0]=5;r.observe(ap,100);auto request=frame(0x24a);request.data[7]=2;r.observe(request,100);
  assert(r.action(1,100));auto mux=frame(0x3fd,110);mux.data[0]=1;r.observe(mux,110);auto state=r.snapshot(110);
  assert(state.counts[2]==1&&(state.last.data[4]&0x10));r.observe(mux,110);assert(r.snapshot(110).counts[2]==1);
  assert(r.action(1,200));mux.timestampMs=701;r.observe(mux,701);assert(r.snapshot(701).counts[2]==1);
  assert(r.action(8,800));assert(r.configuration()[F::PreviewMask]&featureBit(Feature::Tlssc));
  assert(r.action(8,801));assert(!(r.configuration()[F::PreviewMask]&featureBit(Feature::Tlssc)));
  assert(!r.action(3,802)&&r.action(14,802));
}
static void readOnlyGear() {
  BusinessRuntime r;assert(r.configure(configured(),0));
  assert(r.currentGear(0)==0xff);
  auto f=frame(0x118);f.data[2]=4<<5;
  r.observe(f,100);assert(r.currentGear(100)==4);
  assert(r.snapshot(100).decisions==0&&!r.execution());
  assert(r.currentGear(1601)==0xff);
  f.timestampMs=2000;f.data[2]=2<<5;r.observe(f,2000);assert(r.currentGear(2000)==2);
  f.bus=0;f.data[2]=1<<5;r.observe(f,2001);assert(r.currentGear(2001)==2);
  f.bus=1;f.dlc=3;r.observe(f,2002);assert(r.currentGear(2002)==0xff);
  f.dlc=8;f.data[2]=0;r.observe(f,2003);assert(r.currentGear(2003)==0xff);
  f.data[2]=3<<5;f.timestampMs=2010;r.observe(f,2010);assert(r.currentGear(2010)==3);
  r.invalidate(2011);assert(r.currentGear(2011)==0xff);
  auto s=configured();s[F::BusA]=1;s[F::BusB]=0;assert(r.configure(s,2020));
  f.bus=0;f.timestampMs=2030;r.observe(f,2030);assert(r.currentGear(2030)==3);
}
static void serviceMonitoring(){
  static_assert(uint8_t(Feature::ServiceSettings)==19);
  BusinessRuntime r;
  const auto on=configured(featureBit(Feature::ServiceSettings));
  assert(r.configure(on,10));
  r.startServiceMonitoring();
  assert(r.configure(on,11)&&r.serviceChanges()==0);
  auto input=frame(0x331);input.dlc=6;
  r.observe(input,100);
  assert(r.serviceProposed()==1&&r.serviceMatched()==0&&!r.execution());
  // A frame already matching the target is observed but not re-emitted.
  input.data[0]=0xdb;
  r.observe(input,101);r.observe(input,201);
  input.bus=0;r.observe(input,102);
  assert(r.serviceProposed()==1&&r.serviceMatched()==1);
  r.invalidate(210);r.synchronizeExecution(true,false,215);
  assert(r.serviceEnabled()&&r.serviceChanges()==0);
  assert(r.configure(configured(),220)&&!r.serviceEnabled()&&r.serviceChanges()==1);
  input.bus=1;input.timestampMs=230;r.observe(input,230);
  assert(r.serviceMatched()==1&&r.serviceProposed()==1);
  assert(r.configure(on,250)&&r.serviceChanges()==2);
}
int main(int argc,char** argv){
  serviceMonitoring();
  if(argc==2&&std::strcmp(argv[1],"--business-golden")==0){auto s=fixture();uint8_t wire[kWireCapacity];size_t n=encodePacket(businessSnapshotPacket(s,123),wire,sizeof(wire));for(size_t i=0;i<n;++i)std::printf("%02x",wire[i]);std::puts("");return 0;}
  wire();configRanges();composedAndOff();epochAndIndependentPolicies();actions();readOnlyGear();std::puts("Business configuration, wire, unified composition, OFF cleanup and epoch tests passed");
}
