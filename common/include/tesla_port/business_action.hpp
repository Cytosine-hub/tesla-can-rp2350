// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "business_model.hpp"
namespace tesla_port {
// Upstream S3XY action numbers, restricted to implemented preview handlers.
constexpr uint32_t kBusinessActionMask=((1u<<25)-1)&~1u;
struct BusinessAction {uint32_t boot=0,generation=0,bridgeBoot=0,session=0,token=0;uint16_t age=0;uint8_t slot=0,gesture=0,action=0;};
inline bool businessActionValid(const BusinessAction& a){return a.slot<3&&a.gesture>=1&&a.gesture<=3&&a.action<32&&(kBusinessActionMask&(1u<<a.action))&&a.bridgeBoot&&a.session&&a.token&&a.age<=500;}
inline Packet businessActionPacket(const BusinessAction& a,uint16_t sequence){
  Packet p;p.type=PacketType::BusinessAction;p.sequence=sequence;if(!businessActionValid(a))return p;p.size=28;
  auto* d=p.payload;d[0]=1;d[1]=a.slot;d[2]=a.gesture;d[3]=a.action;put32(d+4,a.boot);put32(d+8,a.generation);put32(d+12,a.bridgeBoot);put32(d+16,a.session);put32(d+20,a.token);put16(d+24,a.age);return p;
}
inline bool readBusinessAction(const Packet& p,BusinessAction& out){
  if(p.type!=PacketType::BusinessAction||p.size!=28||p.payload[0]!=1||p.payload[26]||p.payload[27])return false;
  const auto* d=p.payload;BusinessAction a{get32(d+4),get32(d+8),get32(d+12),get32(d+16),get32(d+20),get16(d+24),d[1],d[2],d[3]};
  if(!businessActionValid(a))return false;
  out=a;return true;
}
class BusinessActionGate {
 public:
  bool admit(const BusinessAction& a,uint32_t boot,uint32_t generation){
    if(!businessActionValid(a)||a.boot!=boot||a.generation!=generation)return false;
    // Consume before handling. Failed prerequisites never cause a delayed retry
    // to turn into an action after new vehicle evidence arrives.
    for(const auto& e:seen_)if(e.bridge==a.bridgeBoot&&e.session==a.session&&e.token==a.token&&e.slot==a.slot)return false;
    seen_[next_++%32]={a.bridgeBoot,a.session,a.token,a.slot};return true;
  }
 private:struct Key{uint32_t bridge=0,session=0,token=0;uint8_t slot=0;};Key seen_[32]{};uint8_t next_=0;
};
}
