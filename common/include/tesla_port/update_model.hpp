// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "protocol.hpp"
namespace tesla_port {
constexpr uint8_t kProjectUpdateId[16]={0x54,0x65,0x73,0x6c,0x61,0x50,0x6f,0x72,0x74,0x52,0x50,0x32,0x33,0x35,0x30,1};
struct UpdateHeader {uint8_t target=0,format=0;uint32_t size=0;uint8_t sha[32]{};};
inline bool readUpdateHeader(const uint8_t* d,size_t size,UpdateHeader& out){if(size!=64||std::memcmp(d,"TPFW",4)||std::memcmp(d+4,kProjectUpdateId,16)||d[22]!=1||d[23]||get32(d+60)!=crc32(d,60))return false;
  UpdateHeader h;h.target=d[20];h.format=d[21];h.size=get32(d+24);std::memcpy(h.sha,d+28,32);
  if(h.target==1){if(h.format!=1||!h.size||h.size%512||h.size>2*1024*1024)return false;}
  else if(h.target==2){if(h.format!=2||h.size<1024||h.size>1966080)return false;}else return false;
  out=h;return true;
}
// Only this read-only query opts in to schema 2. Older clients require the
// last 16 bytes to be zero on all replies, including upload acknowledgements.
constexpr uint8_t kReadUpdateVersion=6;
struct UpdateRequest {uint8_t op=0;uint32_t boot=0,session=0,offset=0;uint16_t size=0;const uint8_t* data=nullptr;};
inline bool readUpdateRequest(const Packet& p,UpdateRequest& out){if(p.type!=PacketType::UpdateCommand||p.size<16||p.payload[0]!=1||p.payload[1]>kReadUpdateVersion||p.payload[2]||p.payload[3])return false;
  UpdateRequest r{p.payload[1],get32(p.payload+4),get32(p.payload+8),get32(p.payload+12),uint16_t(p.size-16),p.payload+16};
  if(r.op==0||r.op==kReadUpdateVersion){if(r.boot||r.session||r.offset||r.size)return false;}
  else if(r.op==1){UpdateHeader h;if(!r.boot||!r.session||r.offset||!readUpdateHeader(r.data,r.size,h)||h.target!=1)return false;}
  else if(r.op==2){if(!r.boot||!r.session||!r.size||r.size>224)return false;}
  else if(r.op==5){if(!r.boot||r.session||r.offset||r.size)return false;}
  else if(!r.boot||!r.session||r.offset||r.size)return false;
  out=r;return true;
}
inline Packet updateRequestPacket(uint8_t op,uint32_t boot,uint32_t session,uint32_t offset,const uint8_t* data,size_t size,uint16_t seq){Packet p;p.type=PacketType::UpdateCommand;p.sequence=seq;if(size>224)return p;p.size=16+size;p.payload[0]=1;p.payload[1]=op;put32(p.payload+4,boot);put32(p.payload+8,session);put32(p.payload+12,offset);if(size)std::memcpy(p.payload+16,data,size);return p;}
inline bool updateStateValid(const Packet& p){
  if(p.type!=PacketType::UpdateState||p.size!=48||(p.payload[0]!=1&&p.payload[0]!=2)||
     p.payload[1]>3||p.payload[2]>15||p.payload[3]>7)return false;
  for(unsigned n=p.payload[0]==2?35:32;n<48;++n)if(p.payload[n])return false;
  return get32(p.payload+12)<=get32(p.payload+16);
}
// UF2 code only. Absolute E10 workaround blocks are removed by the packager;
// destination is selected by ROM, never supplied by an HTTP/UART caller.
inline bool updateUf2Block(const uint8_t* d,uint32_t index,uint32_t count){return get32(d)==0x0a324655&&get32(d+4)==0x9e5d5157&&get32(d+8)==0x2000&&get32(d+12)==0x10000000+index*256&&get32(d+16)==256&&get32(d+20)==index&&get32(d+24)==count&&get32(d+28)==0xe48bff59&&get32(d+508)==0x0ab16f30;}
}
