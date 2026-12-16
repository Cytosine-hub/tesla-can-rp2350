// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "model.hpp"
namespace tesla_port {
struct SystemCommand {uint8_t op=0;uint32_t argument=0,boot=0;};
inline Packet systemCommandPacket(const SystemCommand& c,uint16_t sequence){Packet p;p.type=PacketType::SystemCommand;p.sequence=sequence;p.size=12;p.payload[0]=1;p.payload[1]=c.op;put32(p.payload+4,c.argument);put32(p.payload+8,c.boot);return p;}
inline bool readSystemCommand(const Packet& p,SystemCommand& out){if(p.type!=PacketType::SystemCommand||p.size!=12||p.payload[0]!=1||p.payload[1]>16||p.payload[2]||p.payload[3])return false;
  SystemCommand c{p.payload[1],get32(p.payload+4),get32(p.payload+8)};
  if(c.op==0){if(c.argument||c.boot)return false;}
  else if(c.op==4){if(!c.boot||!c.argument||c.argument>7)return false;}
  else if(c.op==9||c.op==11||c.op==14){if(!c.boot||c.argument>1)return false;}
  else if(c.op==10||c.op==13){if(c.argument>64)return false;}
  else if(c.op==15){if(!c.boot||c.argument>2)return false;}
  else if(c.op==16){if(!c.boot||c.argument>64)return false;}
  else if(c.argument||!c.boot)return false;
  out=c;return true;
}
struct JournalEntry {uint32_t at=0,first=0,second=0,epoch=0;uint8_t bus=0,kind=0;};
class DiagnosticJournal {
 public:
  void enable(bool enabled){enabled_=enabled;if(enabled){count_=head_=total_=0;}}
  void observe(const Status& s,uint32_t now){
    for(uint8_t n=0;n<kBusCount;++n){
      const auto& b=s.buses[n];
      auto& old=previous_[n];
      if(seen_){
        if(b.errors!=old.errors)append({now,b.errors-old.errors,b.errors,b.epoch,n,1});
        if(b.dropped!=old.dropped)append({now,b.dropped-old.dropped,b.dropped,b.epoch,n,2});
        if(b.epoch!=old.epoch)append({now,old.epoch,b.epoch,b.epoch,n,3});
      }
      old={b.errors,b.dropped,b.epoch};
    }
    seen_=true;
  }
  // A deliberate driver counter reset is not a 32-bit rollover.
  void resetBaseline(){seen_=false;}
  void transport(uint32_t now,uint8_t bus,uint32_t reason,uint32_t epoch){append({now,reason,0,epoch,bus,4});}
  bool enabled()const{return enabled_;}
  uint32_t total()const{return total_;}
  uint32_t count()const{return count_;}
  bool read(uint32_t index,JournalEntry& out)const{if(index>=count_)return false;out=entries_[(head_+index)%64];return true;}
 private:
  void append(JournalEntry e){if(!enabled_)return;++total_;if(count_<64)entries_[(head_+count_++)%64]=e;else{entries_[head_]=e;head_=(head_+1)%64;}}
  struct Counters {uint32_t errors,dropped,epoch;};
  JournalEntry entries_[64]{};Counters previous_[kBusCount]{};
  uint32_t count_=0,head_=0,total_=0;bool seen_=false,enabled_=false;
};
struct SystemState {uint32_t boot=0,uptime=0,loggerSession=0,loggerSeen=0,loggerQueued=0,loggerDropped=0,journalTotal=0,journalCount=0,freeHeap=0;bool hold=false,logger=false,journal=false,ota=false,execution=false,silent=true;uint8_t mask=7,tx[3]{2,4,6},rx[3]{3,5,7},bridgeTx=8,bridgeRx=9,bench=22;};
inline Packet systemStatePacket(const SystemState& s,uint16_t sequence){Packet p;p.type=PacketType::SystemState;p.sequence=sequence;p.size=64;auto* d=p.payload;d[0]=1;d[1]=1;d[2]=s.hold|(s.logger<<1)|(s.journal<<2)|(s.ota<<3)|(s.execution<<4)|(s.silent<<5)|64|128;d[3]=s.mask;
  const uint32_t fields[]={s.boot,s.uptime,s.loggerSession,s.loggerSeen,s.loggerQueued,s.loggerDropped,s.journalTotal,s.journalCount,s.freeHeap};for(unsigned n=0;n<9;++n)put32(d+4+4*n,fields[n]);
  std::memcpy(d+40,s.tx,3);std::memcpy(d+43,s.rx,3);d[46]=s.bridgeTx;d[47]=s.bridgeRx;d[48]=s.bench;return p;}
inline bool systemResponseValid(const Packet& p){if(p.type!=PacketType::SystemState||p.size<20||p.payload[0]!=1)return false;const auto* d=p.payload;
  if(d[1]==1){if(p.size!=64||((d[2]&160)&&!(d[2]&64))||d[3]>7||get32(d+32)>64)return false;for(unsigned n=40;n<=48;++n)if(d[n]>29)return false;for(unsigned n=49;n<64;++n)if(d[n])return false;return true;}
  const auto index=get32(d+8),total=get32(d+12);
  if(d[1]==4){
    if(d[2]>8||d[3]!=16||p.size!=20+16*d[2]||total>64||index>total||d[2]>total-index||d[16]>3||d[16]==1||d[17]||d[18]||d[19])return false;
    if(!(d[16]&2)&&total)return false;
    for(unsigned n=0;n<d[2];++n){const auto* r=d+20+16*n;if(!get32(r+4)||r[14]>2||r[15])return false;}
    return true;
  }
  if((d[1]!=2&&d[1]!=3)||d[2]>8||d[3]!=24||p.size!=20+24*d[2]||total>64||
     index>total||d[2]>total-index)return false;
  for(unsigned n=16;n<20;++n)if(d[n])return false;
  for(unsigned n=0;n<d[2];++n){const auto* r=d+20+24*n;if(r[16]>2||r[17]<1||r[17]>4)return false;for(unsigned b=18;b<24;++b)if(r[b])return false;}return true;
}
inline Packet journalPacket(const DiagnosticJournal& j,uint32_t boot,uint32_t index,uint16_t sequence){Packet p;p.type=PacketType::SystemState;p.sequence=sequence;if(index>j.count())return p;const uint32_t count=j.count()-index>8?8:j.count()-index;p.size=20+24*count;auto* d=p.payload;d[0]=1;d[1]=2;d[2]=count;d[3]=24;put32(d+4,boot);put32(d+8,index);put32(d+12,j.count());
  for(unsigned n=0;n<count;++n){JournalEntry e;j.read(index+n,e);auto* r=d+20+24*n;put32(r,e.at);put32(r+4,e.first);put32(r+8,e.second);put32(r+12,e.epoch);r[16]=e.bus;r[17]=e.kind;}return p;}
inline Packet fullFramePacket(const CanFrame& f,uint64_t timestampUs,uint32_t session,uint32_t index,uint16_t sequence){Packet p=framePacket(f,sequence);std::memmove(p.payload+20,p.payload,19);p.type=PacketType::FullFrame;p.size=39;put32(p.payload,session);put32(p.payload+4,index);put32(p.payload+8,f.epoch);put32(p.payload+12,uint32_t(timestampUs));put32(p.payload+16,uint32_t(timestampUs>>32));return p;}
}
