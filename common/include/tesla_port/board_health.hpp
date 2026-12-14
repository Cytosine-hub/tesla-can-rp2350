// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "protocol.hpp"

namespace tesla_port {
// UART-only unsolicited SystemState subtype. Never accepted as a command reply.
struct BoardHealth {
  uint32_t boot=0, uptime=0, freeHeap=0, heapSize=0, mhz=0;
  uint32_t core0Gap=0, core1Gap=0, snapshotAge=0, portRestarts=0;
  uint32_t changes=0, matched=0, proposed=0, queued=0, completed=0;
  int16_t temperature=INT16_MIN; // tenths of a degree C
  uint8_t reset=0; // 0 unspecified, 1 watchdog mechanism, 2 enabled watchdog
  bool service=false, execution=false;
};
inline Packet healthPacket(const BoardHealth& h,uint16_t seq){
  Packet p;
  p.type=PacketType::SystemState;p.sequence=seq;p.size=64;
  auto* d=p.payload;
  d[0]=1;d[1]=4;d[2]=h.reset;d[3]=h.service|(h.execution<<1);
  const uint32_t values[]={h.boot,h.uptime,h.freeHeap,h.heapSize,h.mhz,h.core0Gap,h.core1Gap,
    h.snapshotAge,h.portRestarts,h.changes,h.matched,h.proposed,h.queued,h.completed};
  for(size_t i=0;i<14;++i)put32(d+4+i*4,values[i]);
  put16(d+60,uint16_t(h.temperature));
  return p;
}
inline bool readHealth(const Packet& p,uint32_t boot,uint32_t uptime,BoardHealth& out){
  const auto* d=p.payload;
  if(p.type!=PacketType::SystemState||p.size!=64||d[0]!=1||d[1]!=4||
     d[2]>2||d[3]>3||d[62]||d[63]||!boot||get32(d+4)!=boot||
     get32(d+8)!=uptime||!get32(d+16)||get32(d+12)>get32(d+16)||!get32(d+20))return false;
  const int16_t t=int16_t(get16(d+60));
  if(t!=INT16_MIN&&(t< -500||t>1500))return false;
  out={boot,uptime,get32(d+12),get32(d+16),get32(d+20),get32(d+24),get32(d+28),
       get32(d+32),get32(d+36),get32(d+40),get32(d+44),get32(d+48),get32(d+52),
       get32(d+56),t,d[2],bool(d[3]&1),bool(d[3]&2)};
  return true;
}

// One persistent record on C3. The first observation establishes the baseline.
// A UART gap, a duplicate status or restarting just C3 cannot increment RP.
struct BootCounts {
  uint32_t c3=0, rp=0, lastRp=0;
  bool observe(uint32_t id){
    if(!id||id==lastRp)return false;
    if(lastRp&&rp!=UINT32_MAX)++rp;
    lastRp=id;
    return true;
  }
};
}
