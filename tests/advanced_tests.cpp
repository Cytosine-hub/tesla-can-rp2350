// SPDX-License-Identifier: GPL-3.0-or-later
#include "tesla_port/business_runtime.hpp"
#include <cassert>
#include <cstdio>
using namespace tesla_port;
static FeatureConfiguration config(uint8_t model=4){auto c=featureDefaultsForVehicle(model);c.turnSignal=model==4?2:1;return c;}
static CanFrame frame(uint32_t id,uint32_t now=100,uint8_t bus=0){CanFrame f;f.id=id;f.timestampMs=now;f.bus=bus;f.dlc=8;f.epoch=1;return f;}
static void stalk(){
  BlinkerPreview b;auto c=config(3);assert(b.configure(c,true,0));auto f=frame(0x249);f.dlc=4;f.data[1]=0xa5;f.data[2]=0x30;f.data[3]=0x91;f.data[0]=leftStalkChecksumPure(f.data,5);
  assert(b.request(1,2,1,100));auto p=b.observe(f,100);assert(p.valid&&p.frame.dlc==4&&(p.frame.data[2]&15)==6&&(p.frame.data[1]&15)==6&&p.frame.data[3]==0x91);assert(b.reportResult(p,true,100));
  assert(!b.observe(f,101).valid&&!b.request(1,2,1,101));
  assert(b.request(2,3,2,110));f.timestampMs=110;p=b.observe(f,110);assert(p.valid&&(p.frame.data[2]&15)==4);b.reportResult(p,true,110);
  assert(b.request(1,2,3,120));f.timestampMs=371;assert(!b.observe(f,371).valid);
  assert(b.configure(c,true,1));assert(b.request(2,2,4,400));f.timestampMs=400;b.observe(f,400);p=b.service(400);assert(p.valid);b.reportResult(p,true,400);assert(!b.service(419).valid);assert(b.service(420).valid);assert(!b.service(750).valid);
  assert(b.configure(c,true,0));assert(b.request(1,2,5,800));f.timestampMs=800;f.data[0]^=1;assert(!b.observe(f,800).valid);
}
static void stalkless(){
  BlinkerPreview b;auto c=config();assert(b.configure(c,true,0));auto f=frame(0x3c2);f.data[0]=1;vcleftSetLeftButtonPure(f.data,1);vcleftSetRightButtonPure(f.data,1);
  assert(b.request(1,2,1,100));auto p=b.observe(f,100);assert(p.valid&&vcleftLeftButtonPure(p.frame.data)==2);b.reportResult(p,true,100);assert(b.busy());
  f.timestampMs=110;p=b.observe(f,110);assert(p.valid&&p.release&&vcleftLeftButtonPure(p.frame.data)==1);b.reportResult(p,true,110);assert(!b.busy());
  assert(!b.request(1,3,2,120));assert(b.configure(c,true,1));assert(b.request(2,2,3,200));f.timestampMs=200;p=b.observe(f,200);assert(p.valid&&vcleftRightButtonPure(p.frame.data)==2);b.reportResult(p,true,200);
  f.timestampMs=500;p=b.observe(f,500);assert(p.valid&&p.release);b.reportResult(p,true,500);f.timestampMs=700;assert(!b.observe(f,700).valid);
  assert(b.request(1,2,4,800));vcleftSetRightButtonPure(f.data,2);f.timestampMs=800;assert(!b.observe(f,800).valid&&!b.busy());
}
static void input(){
  InputPreview p;auto c=config();c.preview=featureBit(Feature::NagTsl9);AdvancedSettings a;a[AdvancedField::InputEnabled]=1;assert(p.configure(c,a));
  auto ap=frame(0x399,100,1);ap.data[0]=3;ap.data[5]=3<<2;p.observe(ap);auto f=frame(0x3c2);f.data[0]=1;p.observe(f);
  auto q=p.service(100);assert(q.valid&&q.command.leftTick==1);p.reportResult(q,true,100,0);
  f.timestampMs=200;p.observe(f);q=p.service(200);assert(q.valid&&q.command.leftTick==0);p.reportResult(q,true,200,0);
  f.timestampMs=300;f.data[2]=1;p.observe(f);q=p.service(300);if(q.valid)p.reportResult(q,true,300);assert(!p.service(301).valid);
  p.invalidate();assert(!p.service(1000).valid);
}
static void windowService(){
  AuxiliaryPreview p;auto c=config(1);c.preview=featureBit(Feature::ServiceSettings);AdvancedSettings a;a[AdvancedField::Window]=1;assert(p.configure(c,a));
  const auto fc=c.buses[0],body=c.buses[1];auto gear=frame(0x118,100,fc);gear.data[2]=1<<5;p.observe(gear,100);auto f=frame(0x3c2,100,body);f.data[6]=4;p.observe(f,100);
  assert(p.requestWindow(100));f.timestampMs=101;auto q=p.observe(f,101);assert(q.valid&&(q.frame.data[6]&12)==8);f.timestampMs=102;assert(!p.observe(f,102).valid);p.reportResult(q,true,102);
  f.timestampMs=201;q=p.observe(f,201);assert(q.valid);p.reportResult(q,true,201);assert(!p.windowPending());
  assert(p.requestService(210));q=p.service(210);assert(q.valid&&q.frame.id==0x339&&q.frame.bus==body&&q.frame.data[5]==0x80);p.reportResult(q,true,210);assert(!p.service(211).valid);
  assert(p.requestWindow(220));f.timestampMs=230;f.data[4]=1;assert(!p.observe(f,230).valid&&!p.windowPending());
}
static void settingsAndRuntime(){
  AdvancedSettings a,b;uint8_t raw[kAdvancedSettingsSize];assert(advancedSettingsValid(a));assert(a.modeH().hoPolicy==modeHDefaultConfigPure().hoPolicy);
  assert(writeAdvancedSettings(a,raw,sizeof(raw))&&readAdvancedSettings(raw,sizeof(raw),b));raw[127]=1;assert(!readAdvancedSettings(raw,sizeof(raw),b));
  a[AdvancedField::HPeakMin]=300;a[AdvancedField::HPeakMax]=100;assert(!advancedSettingsValid(a));a={};a[AdvancedField::ManualBlinker]=1;
  BusinessRuntime r;BusinessSettings base;base[BusinessField::Vehicle]=4;base[BusinessField::Turn]=2;assert(r.configure(base,0)&&r.configureAdvanced(a,0));assert(r.action(11,100));
  auto f=frame(0x3c2);f.data[0]=1;f.data[3]=0x40;f.data[5]=0x10;r.observe(f,100);auto s=r.advancedSnapshot(100);assert(s.counts[0]==1&&s.counts[7]==1);
  auto packet=advancedSnapshotPacket(s,12);AdvancedState read;assert(readAdvancedSnapshot(packet,read)&&read.counts[7]==1);packet.payload[191]=1;assert(!readAdvancedSnapshot(packet,read));
  assert(r.action(14,100));assert(r.configuration()[BusinessField::PreviewMask]&featureBit(Feature::FsdSettings));
  a.disarm();assert(r.configureAdvanced(a,110));assert(!r.action(12,110));
}
int main(int argc,char** argv){if(argc==2&&std::strcmp(argv[1],"--golden")==0){AdvancedState s;s.generation=9;s.at=100;s.counts[0]=7;auto p=advancedSnapshotPacket(s,123);for(unsigned n=0;n<p.size;++n)std::printf("%02x",p.payload[n]);std::puts("");return 0;}stalk();stalkless();input();windowService();settingsAndRuntime();std::puts("Advanced full-path tests passed");}
