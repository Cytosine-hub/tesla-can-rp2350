// SPDX-License-Identifier: GPL-3.0-or-later
#include "tesla_port/research_capture.hpp"
#include <cassert>
#include <cstdio>
using namespace tesla_port;
static CanFrame frame(uint32_t now,uint32_t id=0x399){CanFrame f;f.timestampMs=now;f.id=id;f.dlc=8;f.epoch=1;return f;}
static void storageLifecycle(){
  ResearchCapture<512,2048> capture;
  constexpr size_t archive=(512+2048)*sizeof(ResearchRecord);
  assert(capture.memoryBytes()==0);
  for(unsigned mode=1;mode<=5;++mode){
    assert(capture.start(ResearchMode(mode),0));
    assert(capture.memoryBytes()==archive);
    assert(get32(capture.metadata(0).payload+44)==archive);
    assert(!capture.release());
  }
  assert(capture.start(ResearchMode::Snapshot,0));
  assert(capture.memoryBytes()==archive+105216);
  for(auto id:{2047,32,31,0}){
    for(int bus=2;bus>=0;--bus){
      auto f=frame(40,id);f.bus=bus;f.epoch=100+bus;
      capture.observe(f,40);
      f.data[7]=uint8_t(id);f.timestampMs=45;capture.observe(f,45);
    }
  }
  assert(capture.mark(3,60));
  capture.stop();
  assert(capture.memoryBytes()==archive&&capture.status().stored==12);
  unsigned index=0;
  for(unsigned bus=0;bus<3;++bus)for(auto id:{0,31,32,2047}){
    ResearchRecord r;
    assert(capture.record(capture.status().session,index++,r));
    assert(r.sourceMs==45&&r.id==id&&r.bus==bus&&r.epoch==100+bus);
    assert(r.dlc==8&&r.kind==1&&r.data[7]==uint8_t(id));
  }
  Packet page;
  assert(capture.page(capture.status().session,0,1,page,true)&&researchResponseValid(page));
  put32(page.payload+8,UINT32_MAX);assert(!researchResponseValid(page));
  assert(capture.start(ResearchMode::Snapshot,100));
  capture.observe(frame(101),101);
  assert(capture.reset(120)&&capture.mark(0,130)&&capture.status().stored==0);
  assert(capture.start(ResearchMode::Raw,140)&&capture.memoryBytes()==archive);
  capture.stop();assert(capture.release()&&capture.memoryBytes()==0);
  assert(get32(capture.metadata(1).payload+44)==0);
}
int main(){
  storageLifecycle();
  ResearchCapture<8,32> capture;auto f=frame(100);capture.observe(f,100);assert(!capture.status().seen&&!capture.mark(0,100));
  assert(capture.start(ResearchMode::Raw,0,0,2000,100));for(unsigned n=0;n<12;++n){f.timestampMs=100+n;capture.observe(f,f.timestampMs);}assert(capture.status().preOverwritten==4);
  assert(capture.mark(2,112));assert(capture.status().stored==8&&capture.segment(0)->truncated);f.timestampMs=120;capture.observe(f,120);capture.service(212);assert(!capture.status().collecting&&capture.segment(0)->complete);
  Packet p;assert(!capture.page(capture.status().session,0,2,p));capture.stop();assert(capture.page(capture.status().session,0,2,p)&&researchResponseValid(p)&&p.payload[2]==8);assert(!capture.page(capture.status().session-1,0,2,p));
  assert(capture.page(capture.status().session,0,2,p,true)&&researchResponseValid(p));assert(researchResponseValid(capture.metadata(3)));
  assert(capture.start(ResearchMode::UlcConfirm,0));f=frame(100,0x100);capture.observe(f,100);assert(capture.status().filtered==1);f=frame(101,0x3f8);capture.observe(f,101);assert(capture.mark(0,101));capture.service(7101);assert(!capture.status().collecting);
  assert(capture.start(ResearchMode::Snapshot,0));f=frame(100,0x247);capture.observe(f,100);capture.service(500);assert(capture.mark(0,600));capture.service(1100);capture.stop();ResearchRecord row;assert(capture.record(capture.status().session,0,row)&&row.kind==1&&row.sourceMs==100);
  ResearchCommand command{5,0,0,0,0,0,5,0},read;auto request=researchCommandPacket(command,5);assert(readResearchCommand(request,read));request.payload[17]=1;assert(!readResearchCommand(request,read));
  std::puts("Research bounded PRE/POST, snapshot, filters, truncation, frozen export, sessions and wire tests passed");
}
