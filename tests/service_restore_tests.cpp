// SPDX-License-Identifier: GPL-3.0-or-later
#include "tesla_port/business_runtime.hpp"
#include "tesla_port/system_model.hpp"
#include <cassert>
#include <cstdio>
using namespace tesla_port;
static CanFrame raw(uint32_t at=100,uint8_t bus=1,uint32_t epoch=1){CanFrame f;f.id=0x331;f.dlc=6;f.bus=bus;f.epoch=epoch;f.timestampMs=at;f.data[0]=0x24;for(unsigned n=1;n<6;++n)f.data[n]=uint8_t(30+n);return f;}
static SettingsPolicyOptions options(bool burst=false,uint8_t mode=0){SettingsPolicyOptions o;o.config=featureDefaultsForVehicle(VEHICLE_MODEL_3_HIGHLAND);o.config.turnSignal=TURN_SIGNAL_STALKLESS;o.config.preview=featureBit(Feature::ServiceSettings);o.serviceBurst=burst;o.serviceMode=mode;return o;}
static FramePolicyContext context(uint32_t now){FramePolicyContext c;c.now=now;return c;}
static void modes(){
 for(unsigned m=0;m<4;++m){SettingsPolicyComposer p;assert(p.configure(options(false,m)));auto f=raw();
  for(unsigned b=0;b<256;++b){f.data[0]=b;const auto expected=m<2?uint8_t((b&0xc0)|(m==0?0x1b:0x12)):uint8_t((b&0xf8)|(m==2?3:2));auto d=p.evaluate(f,context(100));
   assert(d.valid()==(b!=expected));if(d.valid()){assert(d.frame.data[0]==expected);for(unsigned i=1;i<6;++i)assert(d.frame.data[i]==f.data[i]);}
  }
  assert(!p.service(context(200)).valid());
 }
 auto o=options();o.serviceMode=4;SettingsPolicyComposer p;assert(!p.configure(o));
}
static void timing(){
 SettingsPolicyComposer p;assert(p.configure(options(true)));assert(!p.service(context(99)).valid());
 assert(p.evaluate(raw(),context(100)).valid());assert(!p.service(context(100)).valid());assert(!p.service(context(199)).valid());
 assert(p.service(context(200)).valid());assert(!p.service(context(200)).valid());
 auto f=raw(210);f.data[1]=90;assert(p.evaluate(f,context(210)).valid());auto d=p.service(context(300));assert(d.valid()&&d.frame.data[1]==90&&d.frame.epoch==1&&d.frame.timestampMs==300);
 assert(p.service(context(2710)).valid()&&p.serviceDeadline(2710)==2710);assert(!p.service(context(2711)).valid());
 assert(!p.service(context(2800)).valid());assert(p.evaluate(raw(2900),context(2900)).valid());
 auto summon=context(3000);summon.summonPriority=true;assert(!p.service(summon).valid());assert(!p.service(context(3100)).valid());
 assert(p.evaluate(raw(3200),context(3200)).valid());p.invalidate();assert(!p.service(context(3400)).valid());
 auto o=options();assert(p.configure(o));assert(p.evaluate(raw(3500),context(3500)).valid());assert(!p.service(context(3600)).valid());
 assert(p.configure(options(true)));assert(p.evaluate(raw(0xfffffff0),context(0xfffffff0)).valid());assert(!p.service(context(0x53)).valid());assert(p.service(context(0x54)).valid());
 assert(p.configure(options(true)));assert(p.evaluate(raw(0),context(0)).valid());assert(p.service(context(100)).valid());
 // Corrupt, stale and wrong-bus samples cannot populate the replay template.
 for(unsigned n=0;n<5;++n){assert(p.configure(options(true)));auto f2=raw(4000);if(n==0)f2.bus=0;if(n==1)f2.flags=1;if(n==2)f2.dlc=5;if(n==3)f2.epoch=0;if(n==4)f2.timestampMs=3899;
  assert(!p.evaluate(f2,context(4000)).valid());assert(!p.service(context(4100)).valid());}
 assert(p.configure(options(true)));assert(p.evaluate(raw(5000),context(5000)).valid());
 auto other=raw(5010);other.id=0x123;other.epoch=2;p.evaluate(other,context(5010));assert(!p.service(context(5100)).valid());
 // All normal and remapped YL variants use the physical chassis mapping.
 auto yl=options(true,3);yl.config=featureDefaultsForVehicle(VEHICLE_MODEL_YL);yl.config.preview=featureBit(Feature::ServiceSettings);assert(p.configure(yl));
 assert(!p.evaluate(raw(6000,0),context(6000)).valid());assert(p.evaluate(raw(6000,1),context(6000)).valid());assert(p.service(context(6100)).frame.bus==1);
 // Faster stock traffic retains every normal reply with burst enabled.
 // Both paths must keep the same bytes, bus and DLC for all four modes.
 for(unsigned mode=0;mode<4;++mode){
  SettingsPolicyComposer normal,burst;assert(normal.configure(options(false,mode)));assert(burst.configure(options(true,mode)));
  for(uint32_t at=7000;at<7200;++at){auto stock=raw(at);stock.data[0]=uint8_t(at);stock.data[1]=uint8_t(at>>2);
   auto a=normal.evaluate(stock,context(at)),b=burst.evaluate(stock,context(at));
   assert(a.valid()==b.valid());
   if(a.valid()){assert(a.frame.bus==b.frame.bus&&a.frame.id==b.frame.id&&a.frame.dlc==b.frame.dlc);assert(!std::memcmp(a.frame.data,b.frame.data,6));}
   auto extra=burst.service(context(at));if(extra.valid()){assert(at==7100);assert(extra.frame.data[0]==serviceRestoreByte(stock.data[0],mode));assert(extra.frame.data[1]==stock.data[1]);}
  }
 }
}
struct Wire{
 BusinessRuntime* runtime=nullptr;unsigned attempts=0;uint32_t token=0,generation=0,deadline=0;CanFrame last{};
 static bool submit(void* owner,const CanFrame& f,uint32_t t,uint32_t g,uint8_t kind,uint32_t end){auto& w=*static_cast<Wire*>(owner);assert(kind==11);++w.attempts;w.token=t;w.generation=g;w.deadline=end;w.last=f;return true;}
 void ack(uint32_t now){runtime->executionResult(token,generation,true,now);}
};
static void runtime(){
 using A=AdvancedField;using B=BusinessField;BusinessRuntime r;BusinessSettings b;b[B::Vehicle]=VEHICLE_MODEL_3_HIGHLAND;b[B::Turn]=TURN_SIGNAL_STALKLESS;b[B::PreviewMask]=featureBit(Feature::ServiceSettings);
 assert(r.configure(b,1));AdvancedSettings a;a[A::ServiceRestoreBurst]=1;a[A::ServiceRestoreMode]=1;assert(r.configureAdvanced(a,2));
 Wire w;w.runtime=&r;r.bindExecution(Wire::submit,nullptr,&w);
 r.observe(raw(100),100);r.service(200);assert(w.attempts==0); // default virtual/silent execution
 r.synchronizeExecution(false,false,300);r.service(400);assert(w.attempts==0); // fresh input required after enabling output
 r.observe(raw(500),500);assert(w.attempts==1&&w.last.data[0]==0x12);w.ack(500);
 unsigned echoes=1;
 for(uint32_t at=501;at<=1500;++at){if(at%7==0){r.observe(raw(at),at);++echoes;w.ack(at);}r.service(at);w.ack(at);}
 assert(w.attempts==echoes+10); // normal replies plus ten independent timer attempts
 const unsigned before=w.attempts;
 r.synchronizeExecution(true,false,1600);r.service(1700);assert(w.attempts==before);
 r.synchronizeExecution(false,false,1800);r.service(1900);assert(w.attempts==before);
 r.observe(raw(2000),2000);assert(w.attempts==before+1);w.ack(2000);
 r.synchronizeExecution(false,true,2010);r.service(2200);assert(w.attempts==before+1);
 r.synchronizeExecution(false,false,2300);r.observe(raw(2400),2400);assert(w.attempts==before+2);w.ack(2400);
 assert(r.action(22,2450));assert(!r.advancedConfiguration()[A::ServiceRestoreBurst]);r.service(2600);assert(w.attempts==before+2);
 // Legacy 128-byte settings migrate with mode=0 and burst=0, and packet sizes stay fixed.
 AdvancedSettings def,decoded;uint8_t bytes[128];assert(writeAdvancedSettings(def,bytes,sizeof bytes));assert(!bytes[84]&&!bytes[85]);assert(readAdvancedSettings(bytes,sizeof bytes,decoded));
 bytes[84]=4;assert(!readAdvancedSettings(bytes,sizeof bytes,decoded));bytes[84]=0;bytes[85]=2;assert(!readAdvancedSettings(bytes,sizeof bytes,decoded));
}
static void logger(){
 ServiceRestoreLog log;assert(!log.allocated());assert(log.start(1));assert(!log.start(2));
 for(unsigned n=0;n<70;++n)log.observe(raw(100+n),100+n);
 assert(log.count()==64&&log.recording());log.freeze();
 auto p=log.page(10,0,7);assert(systemResponseValid(p)&&p.payload[16]==2&&get32(p.payload+20)==106);
 assert(!log.page(10,65,7).size);assert(systemResponseValid(log.page(10,64,7)));
 for(unsigned n=0;n<64;n+=8)assert(systemResponseValid(log.page(10,n,7)));
 p.payload[34]=3;assert(!systemResponseValid(p));
 log.expire(120000);assert(log.allocated());log.expire(120001);assert(!log.allocated());
 assert(log.start(0xfffffff0));log.expire(0xfffffff0+uint32_t(30000));assert(!log.recording()&&log.allocated());log.release();assert(!log.allocated());
 BusinessRuntime r;assert(!r.serviceLogCommand(1,0));BusinessSettings b;b[BusinessField::Vehicle]=VEHICLE_MODEL_3_HIGHLAND;b[BusinessField::Turn]=TURN_SIGNAL_STALKLESS;assert(r.configure(b,0));
 assert(r.serviceLogCommand(1,1));r.observe(raw(100,0),100);r.observe(raw(100,1),100);auto page=r.serviceLogPage(1,0,1,100);assert(get32(page.payload+12)==1); // record even when service is off
 r.service(120001);assert(r.serviceLogPage(1,0,1,120001).payload[16]==0);
 assert(r.serviceLogCommand(1,120002));r.invalidate(120003);assert(r.serviceLogPage(1,0,1,120003).payload[16]==0);
 SystemCommand command;for(unsigned op=15;op<=16;++op){assert(readSystemCommand(systemCommandPacket({uint8_t(op),op==15?2u:64u,9},1),command));assert(!readSystemCommand(systemCommandPacket({uint8_t(op),op==15?3u:65u,9},1),command));assert(!readSystemCommand(systemCommandPacket({uint8_t(op),0,0},1),command));}
}
int main(){modes();timing();runtime();logger();std::puts("Service restore modes, replay bounds, execution gates, legacy settings and leased capture passed");}
