// SPDX-License-Identifier: GPL-3.0-or-later
#include "tesla_port/business_runtime.hpp"
#include "tesla_port/update_model.hpp"
#include "tesla_port/research_capture.hpp"
#include "tesla_port/system_model.hpp"
#include <cassert>
#include <cstdio>
using namespace tesla_port;
struct Fake {CanFrame frame;uint32_t token=0,generation=0,deadline=0,barrier=0;uint8_t kind=0;bool admit=true;unsigned submitted=0;uint16_t revokedMask=0;uint32_t revokedToken=0;unsigned revocations=0;};
static bool submit(void* owner,const CanFrame& f,uint32_t token,uint32_t generation,uint8_t kind,uint32_t deadline){auto& peer=*static_cast<Fake*>(owner);peer.frame=f;peer.token=token;peer.generation=generation;peer.kind=kind;peer.deadline=deadline;++peer.submitted;return peer.admit;}
static void barrier(void* owner,uint32_t generation){static_cast<Fake*>(owner)->barrier=generation;}
static void revoke(void* owner,uint16_t mask,uint32_t token){auto& p=*static_cast<Fake*>(owner);p.revokedMask=mask;p.revokedToken=token;++p.revocations;}
static void hex(const Packet& p){for(unsigned n=0;n<p.size;++n)std::printf("%02x",p.payload[n]);std::puts("");}
static void deadlineTests(){
  Fake peer;BusinessRuntime runtime;runtime.bindExecution(submit,barrier,&peer);
  using F=BusinessField;BusinessSettings s;s[F::Vehicle]=4;s[F::Turn]=2;s[F::R79Quiet]=1;
  s[F::PreviewMask]=featureBit(Feature::R79);assert(runtime.configure(s,0));runtime.execution(true,0);
  CanFrame f;f.bus=1;f.epoch=1;f.dlc=8;f.timestampMs=100;f.id=0x399;f.data[0]=3;runtime.observe(f,100);
  f.id=0x3fd;f.data[0]=1;runtime.observe(f,190);
  assert(peer.submitted==1&&peer.kind==0&&peer.deadline==200);
  runtime.executionResult(peer.token,peer.generation,true,191);
  f.timestampMs=210;f.data[0]=2;runtime.observe(f,210);runtime.service(545);
  assert(peer.submitted==2&&peer.deadline==550);
  DeferredSink sink;sink.bind(submit,barrier,&peer);sink.enable(true);
  auto cb=[](bool ok,uint32_t){assert(!ok);};
  sink.send(0,f,100,cb,99);assert(peer.submitted==2);
  sink.send(0,f,0xfffffff0u,cb,0u);assert(peer.submitted==3&&peer.deadline==0);
  sink.send(1,f,0xfffffff0u,cb,100u);assert(peer.submitted==4&&peer.deadline==64);
}
static void r79RevocationTests(){
  Fake peer;BusinessRuntime runtime;runtime.bindExecution(submit,barrier,&peer,revoke);
  using F=BusinessField;BusinessSettings s;s[F::Vehicle]=4;s[F::Turn]=2;
  s[F::PreviewMask]=featureBit(Feature::R79);assert(runtime.configure(s,0));runtime.execution(true,0);
  CanFrame f;f.bus=1;f.epoch=19;f.dlc=8;f.timestampMs=100;f.id=0x399;f.data[0]=3;runtime.observe(f,100);
  f.id=0x3fd;f.data[0]=1;runtime.observe(f,100);assert(peer.submitted==1);
  const auto staleToken=peer.token,staleGeneration=peer.generation,before=peer.revocations;
  f.id=0x399;f.data[0]=1;f.timestampMs=101;runtime.observe(f,101);
  assert(peer.revocations>before&&peer.revokedMask==((1u<<0)|(1u<<10))&&peer.revokedToken==staleToken);
  runtime.executionResult(staleToken,staleGeneration,true,102); // late admission must not revive old work
  f.id=0x3fd;f.data[0]=1;f.timestampMs=103;runtime.observe(f,103);runtime.service(104);
  assert(peer.submitted==1);
  f.id=0x399;f.data[0]=3;f.timestampMs=105;runtime.observe(f,105);
  f.id=0x3fd;f.data[0]=1;f.timestampMs=106;runtime.observe(f,106);
  assert(peer.submitted==2&&peer.token>staleToken);
}
static void strobeRevocationTests(){
  Fake peer;BusinessRuntime runtime;runtime.bindExecution(submit,barrier,&peer,revoke);
  using F=BusinessField;BusinessSettings s;s[F::Vehicle]=VEHICLE_MODEL_3_LEGACY;s[F::Turn]=TURN_SIGNAL_STALK;
  s[F::PreviewMask]=featureBit(Feature::Lighting);s[F::LightingStrobe]=1;
  assert(runtime.configure(s,0));runtime.execution(true,0);assert(!runtime.action(23,0));
  CanFrame f;f.epoch=1;f.dlc=8;f.timestampMs=100;f.bus=1;f.id=0x118;f.data[2]=0x20;runtime.observe(f,100);
  f.bus=2;f.id=0x257;f.data[1]=0x40;f.data[2]=31;runtime.observe(f,100);
  f={};f.epoch=1;f.dlc=4;f.timestampMs=100;f.bus=0;f.id=0x249;f.data[0]=leftStalkChecksumPure(f.data,0);runtime.observe(f,100);
  assert(runtime.action(23,100));runtime.service(100);
  assert(peer.submitted==1&&peer.kind==12&&peer.deadline==120);
  const auto token=peer.token,generation=peer.generation;
  assert(runtime.action(24,101));assert(peer.revokedMask==(1u<<12)&&peer.revokedToken==token);
  runtime.executionResult(token,generation,true,102);runtime.service(120);assert(peer.submitted==1);
  assert(runtime.action(23,121));runtime.service(121);assert(peer.submitted==2);
  const auto secondToken=peer.token;
  f={};f.epoch=1;f.dlc=8;f.timestampMs=122;f.bus=1;f.id=0x118;f.data[2]=0x80;runtime.observe(f,122);
  f.timestampMs=123;f.bus=2;f.id=0x257;f.data[1]=0x50;f.data[2]=31;runtime.observe(f,123); // nonzero speed
  assert(peer.revokedToken!=secondToken&&!runtime.action(23,123)); // still running
  runtime.service(401); // stalk template is now older than 300 ms
  assert(peer.revokedMask==(1u<<12)&&peer.revokedToken==secondToken);
  assert(!runtime.action(23,401));
  f={};f.epoch=1;f.dlc=4;f.timestampMs=402;f.bus=0;f.id=0x249;f.data[0]=leftStalkChecksumPure(f.data,0);runtime.observe(f,402);
  assert(runtime.action(23,402));runtime.service(402);assert(peer.submitted==3);
}
int main(int argc,char**){
  deadlineTests();r79RevocationTests();strobeRevocationTests();
  if(argc>1){BusinessRuntime runtime;hex(advancedSnapshotPacket(runtime.advancedSnapshot(100),123));ResearchCapture<8,32> capture;capture.start(ResearchMode::Raw,100);CanFrame frame;frame.id=0x399;frame.epoch=1;frame.dlc=8;frame.timestampMs=110;capture.observe(frame,111);capture.mark(0,112);capture.stop();hex(capture.metadata(123));Packet p;assert(capture.page(capture.status().session,0,123,p));hex(p);SystemState s;s.boot=123;s.silent=false;s.execution=true;hex(systemStatePacket(s,123));hex(runtime.telemetry(0,100,123));hex(runtime.telemetry(1,100,123));return 0;}
  DeferredSink sink;Fake peer;sink.bind(submit,barrier,&peer);sink.generation(7);assert(peer.barrier==7&&!sink.enabled());CanFrame f;f.id=0x370;f.epoch=1;f.dlc=8;assert(businessFrameAllowed(f));f.id=0x123;assert(!businessFrameAllowed(f));f.id=0x370;f.flags=1;assert(!businessFrameAllowed(f));f.flags=0;
  f.id=0x229;f.dlc=3;assert(businessFrameAllowed(f));f.id=0x678;f.dlc=7;assert(businessFrameAllowed(f));f.id=0x39b;f.dlc=8;assert(businessFrameAllowed(f));f.id=0x370;
  unsigned completed=0;bool accepted=false;uint32_t at=0;auto callback=[&](bool ok,uint32_t now){++completed;accepted=ok;at=now;};sink.send(4,f,100,callback);assert(completed==1&&accepted&&peer.submitted==0);
  sink.enable(true);sink.send(4,f,100,callback);sink.send(4,f,101,callback);assert(completed==1&&peer.submitted==1&&peer.deadline==180);sink.complete(peer.token,6,true,103);assert(completed==1);sink.complete(peer.token,7,true,104);assert(completed==2&&at==104);sink.complete(peer.token,7,true,105);assert(completed==2);
  sink.send(4,f,110,callback);const auto stale=peer.token;sink.generation(8);sink.complete(stale,7,true,120);assert(completed==2);peer.admit=false;sink.send(4,f,120,callback);assert(completed==3&&!accepted&&sink.rejected()==1);
  BusinessRuntime runtime;runtime.bindExecution(submit,barrier,&peer);assert(!runtime.execution());runtime.execution(true,100);const auto generation=runtime.snapshot(100).generation;assert(runtime.execution()&&generation==peer.barrier);runtime.invalidate(110);assert(runtime.snapshot(110).generation!=generation);runtime.execution(false,120);assert(!runtime.execution());
  runtime.synchronizeExecution(true,false,121);assert(!runtime.execution());
  runtime.synchronizeExecution(false,false,122);assert(runtime.execution());
  const auto liveGeneration=runtime.snapshot(122).generation;
  runtime.synchronizeExecution(false,false,123);assert(runtime.snapshot(123).generation==liveGeneration);
  runtime.synchronizeExecution(true,false,124);assert(!runtime.execution());
  runtime.synchronizeExecution(false,true,125);assert(!runtime.execution());
  runtime.synchronizeExecution(false,false,126);assert(runtime.execution());
  runtime.action(22,127);assert(!runtime.execution());
  runtime.synchronizeExecution(false,false,128);assert(runtime.execution()); // function switches remain OFF
  assert(!runtime.snapshot(128).settings[BusinessField::PreviewMask]);
  uint8_t raw[64]{};std::memcpy(raw,"TPFW",4);std::memcpy(raw+4,kProjectUpdateId,16);raw[20]=1;raw[21]=1;raw[22]=1;put32(raw+24,512);put32(raw+60,crc32(raw,60));UpdateHeader h;assert(readUpdateHeader(raw,64,h));raw[20]=2;assert(!readUpdateHeader(raw,64,h));raw[20]=1;UpdateRequest r;auto p=updateRequestPacket(1,123,9,0,raw,64,1);assert(readUpdateRequest(p,r));p.payload[3]=1;assert(!readUpdateRequest(p,r));assert(!readUpdateRequest(updateRequestPacket(2,123,9,0,nullptr,0,1),r));
  uint8_t block[512]{};put32(block,0x0a324655);put32(block+4,0x9e5d5157);put32(block+8,0x2000);put32(block+12,0x10000000);put32(block+16,256);put32(block+24,1);put32(block+28,0xe48bff59);put32(block+508,0x0ab16f30);assert(updateUf2Block(block,0,1));assert(!updateUf2Block(block,1,1));put32(block+12,0x10002000);assert(!updateUf2Block(block,0,1));
  Telemetry telemetry;f.id=0x332;f.bus=0;f.timestampMs=100;f.data[2]=120;f.data[3]=100;f.data[4]=111;auto c=featureDefaultsForVehicle(4);c.turnSignal=2;telemetry.observe(f,c);auto t=telemetry.packet(0,150,1,0);assert(telemetryValid(t)&&int32_t(get32(t.payload+8))==100&&get32(t.payload+12)==50&&int32_t(get32(t.payload+24))==155);telemetry.reset();t=telemetry.packet(0,151,1,0);assert(get32(t.payload+12)==0xffffffffu);
  std::puts("Execution asynchronous admission/cancellation, closed image/UF2 and fresh thermal telemetry tests passed");
}
