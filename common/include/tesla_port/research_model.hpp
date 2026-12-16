// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "model.hpp"
namespace tesla_port {
struct ResearchCommand {uint8_t op=0,mode=0,bus=0,label=0;uint16_t preMs=0,postMs=0;uint32_t session=0,index=0;};
inline Packet researchCommandPacket(const ResearchCommand& c,uint16_t sequence){Packet p;p.type=PacketType::ResearchCommand;p.sequence=sequence;p.size=20;p.payload[0]=1;p.payload[1]=c.op;p.payload[2]=c.mode;p.payload[3]=c.bus;put16(p.payload+4,c.preMs);put16(p.payload+6,c.postMs);put32(p.payload+8,c.session);put32(p.payload+12,c.index);p.payload[16]=c.label;return p;}
inline bool readResearchCommand(const Packet& p,ResearchCommand& out){
  if(p.type!=PacketType::ResearchCommand||p.size!=20||p.payload[0]!=1||p.payload[1]>6||p.payload[17]||p.payload[18]||p.payload[19])return false;
  ResearchCommand c{p.payload[1],p.payload[2],p.payload[3],p.payload[16],get16(p.payload+4),get16(p.payload+6),get32(p.payload+8),get32(p.payload+12)};
  if(c.op==1){if(c.mode>5||c.bus>2||c.preMs>5000||c.postMs>60000||c.label||c.session||c.index)return false;}
  else{if(c.mode||c.bus||c.preMs||c.postMs)return false;
    if(c.op<=3){if(c.label||c.session||c.index)return false;}
    else if(c.op==4){if(!c.session||c.label>5||c.index)return false;}
    else if(!c.session||c.label||(c.op==5?c.index>8192:c.index>=32))return false;}
  out=c;return true;
}
inline bool researchResponseValid(const Packet& p){
  if(p.type!=PacketType::ResearchData||p.size<20||p.payload[0]!=1)return false;
  const auto* d=p.payload;
  if(d[1]==1){if(p.size!=64||d[2]>5||d[3]>15||get32(d+36)>1024||get32(d+40)>8192||d[50]>32||d[51]>2)return false;for(unsigned n=52;n<64;++n)if(d[n])return false;return true;}
  if(d[1]!=2&&d[1]!=3)return false;
  const unsigned width=d[1]==2?28:24;
  const auto index=get32(d+8),total=get32(d+12);
  if(d[2]>8||d[3]!=width||p.size!=20+width*d[2]||total>(d[1]==2?8192u:32u)||
     index>total||d[2]>total-index)return false;
  for(unsigned n=16;n<20;++n)if(d[n])return false;
  for(unsigned n=0;n<d[2];++n){const auto* row=d+20+n*width;
    if(d[1]==2){if(get16(row+12)>0x7ff||row[15]>2||row[16]>8||row[17]||row[18]>4||row[19]>5)return false;}
    else{if(row[16]>5||row[17]>3)return false;for(unsigned b=18;b<24;++b)if(row[b])return false;}}
  return true;
}
}
