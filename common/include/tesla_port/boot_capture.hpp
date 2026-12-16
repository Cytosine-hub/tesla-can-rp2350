// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "system_model.hpp"
namespace tesla_port {
// Passive first-event timestamps; bounded metadata, no payload recording or TX.
class BootCapture {
 public:
  void stage(unsigned index,uint32_t at){if(index<6)once(index,{at,index,0,0,0,1});}
  void observe(const CanFrame& f,uint32_t at){once(6+f.bus,{at,f.id,f.dlc,f.epoch,f.bus,2});const unsigned group=f.id==0x399?9:f.id==0x24a?12:f.id==0x249?15:99;if(group<18)once(group+f.bus,{at,f.id,f.dlc,f.epoch,f.bus,3});}
  Packet packet(uint32_t boot,uint32_t index,uint16_t sequence)const{Packet p;p.type=PacketType::SystemState;p.sequence=sequence;if(index>count_)return p;const unsigned count=count_-index>8?8:count_-index;p.size=20+24*count;auto* d=p.payload;d[0]=1;d[1]=3;d[2]=count;d[3]=24;put32(d+4,boot);put32(d+8,index);put32(d+12,count_);
    for(unsigned n=0;n<count;++n){const auto& e=rows_[index+n];auto* r=d+20+24*n;put32(r,e.at);put32(r+4,e.first);put32(r+8,e.second);put32(r+12,e.epoch);r[16]=e.bus;r[17]=e.kind;}return p;}
  unsigned count()const{return count_;}
 private:void once(unsigned index,JournalEntry e){if(index>=18||(seen_&(1u<<index)))return;seen_|=1u<<index;rows_[count_++]=e;}JournalEntry rows_[18]{};uint32_t seen_=0,count_=0;
};
}
