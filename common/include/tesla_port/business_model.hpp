// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "model.hpp"
#include "business_settings.hpp"

namespace tesla_port {
enum class BusinessReason:uint8_t {Disabled,Waiting,PreviewDecision,Unsupported,Stale,Stopped,Conflict};
struct BusinessState {
  BusinessSettings settings{};uint32_t generation=1,observed=0,decisions=0,lastFeatures=0,lastAt=0,at=0;
  uint32_t counts[uint8_t(Feature::Count)]{};uint8_t reasons[uint8_t(Feature::Count)]{};
  CanFrame last{};bool apFresh=false;uint8_t apState=0xff;
};
constexpr size_t kBusinessSnapshotSize=144+5*uint8_t(Feature::Count);
static_assert(kBusinessSnapshotSize<=kMaxPayload);
inline Packet businessConfigurationPacket(const BusinessSettings& s,uint16_t sequence){
  Packet p;p.type=PacketType::BusinessConfig;p.sequence=sequence;
  if(writeBusinessSettings(s,p.payload,kBusinessSettingsSize))p.size=kBusinessSettingsSize;
  return p;
}
inline Packet businessRestorePacket(BusinessSettings s,uint16_t sequence,uint32_t expectedGeneration){
  s.disarm();auto p=businessConfigurationPacket(s,sequence);
  if(p.size&&expectedGeneration){put32(p.payload+kBusinessSettingsSize,expectedGeneration);p.size=kBusinessSettingsSize+4;}else p.size=0;
  return p;
}
inline bool readBusinessConfiguration(const Packet& p,const BusinessState& current,BusinessSettings& out){
  if(p.type!=PacketType::BusinessConfig||(p.size!=kBusinessSettingsSize&&p.size!=kBusinessSettingsSize+4))return false;
  BusinessSettings s;
  if(!readBusinessSettings(p.payload,kBusinessSettingsSize,s))return false;
  if(p.size==kBusinessSettingsSize+4&&(!get32(p.payload+kBusinessSettingsSize)||get32(p.payload+kBusinessSettingsSize)!=current.generation||
     current.settings[BusinessField::Vehicle]||current.settings[BusinessField::PreviewMask]||s[BusinessField::PreviewMask]))return false;
  out=s;return true;
}
inline Packet businessSnapshotPacket(const BusinessState& s,uint16_t sequence){
  Packet p;p.type=PacketType::BusinessSnapshot;p.sequence=sequence;p.size=kBusinessSnapshotSize;
  writeBusinessSettings(s.settings,p.payload,kBusinessSettingsSize);auto* d=p.payload;
  put32(d+96,s.generation);put32(d+100,s.at);put32(d+104,s.observed);put32(d+108,s.decisions);
  put32(d+112,kBusinessPreviewMask);put32(d+116,0);put32(d+120,s.lastFeatures);put32(d+124,s.last.id);put32(d+128,s.lastAt);
  d[132]=s.last.dlc;d[133]=s.last.bus;d[134]=s.apState;d[135]=s.apFresh;std::memcpy(d+136,s.last.data,8);
  for(unsigned n=0;n<uint8_t(Feature::Count);++n){put32(d+144+4*n,s.counts[n]);d[144+4*uint8_t(Feature::Count)+n]=s.reasons[n];}
  return p;
}
inline bool readBusinessSnapshot(const Packet& p,BusinessState& out){
  if(p.type!=PacketType::BusinessSnapshot||p.size!=kBusinessSnapshotSize)return false;
  const auto* d=p.payload;BusinessState s;
  if(!readBusinessSettings(d,kBusinessSettingsSize,s.settings)||get32(d+112)!=kBusinessPreviewMask||get32(d+116)||
     (get32(d+120)&~kBusinessPreviewMask)||d[132]>8||d[133]>2||d[135]>1)return false;
  s.generation=get32(d+96);s.at=get32(d+100);s.observed=get32(d+104);s.decisions=get32(d+108);
  s.lastFeatures=get32(d+120);s.last.id=get32(d+124);s.lastAt=get32(d+128);s.last.dlc=d[132];s.last.bus=d[133];s.apState=d[134];s.apFresh=d[135];
  if(s.last.id>0x7ff)return false;
  std::memcpy(s.last.data,d+136,8);
  for(unsigned n=0;n<uint8_t(Feature::Count);++n){s.counts[n]=get32(d+144+4*n);s.reasons[n]=d[144+4*uint8_t(Feature::Count)+n];if(s.reasons[n]>uint8_t(BusinessReason::Conflict))return false;}
  out=s;return true;
}
}
