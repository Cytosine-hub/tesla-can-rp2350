// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "advanced_settings.hpp"
#include "business_model.hpp"
namespace tesla_port {
struct AdvancedState {AdvancedSettings settings{};uint32_t generation=1,at=0,counts[10]{};uint8_t blinkerBusy=0,inputActive=0,windowPending=0,hPhase=0;uint16_t hRaw=0;uint8_t wakeCache=0,wakeWindow=0,wakeWriteFailed=0;uint16_t wakeAttempts=0;uint8_t strobeState=0,strobeReason=0;uint16_t strobeAccepted=0;};
constexpr size_t kAdvancedSnapshotSize=192;
inline Packet advancedConfigurationPacket(const AdvancedSettings& settings,uint16_t sequence){Packet p;p.type=PacketType::AdvancedConfig;p.sequence=sequence;if(writeAdvancedSettings(settings,p.payload,kAdvancedSettingsSize))p.size=kAdvancedSettingsSize;return p;}
inline Packet portRestorePacket(BusinessSettings business,AdvancedSettings advanced,uint32_t expectedGeneration,uint16_t sequence){
  Packet p;p.type=PacketType::AdvancedConfig;p.sequence=sequence;business.disarm();advanced.disarm();
  if(expectedGeneration&&writeBusinessSettings(business,p.payload,kBusinessSettingsSize)&&writeAdvancedSettings(advanced,p.payload+kBusinessSettingsSize,kAdvancedSettingsSize)){put32(p.payload+kBusinessSettingsSize+kAdvancedSettingsSize,expectedGeneration);p.size=kBusinessSettingsSize+kAdvancedSettingsSize+4;}return p;
}
inline Packet advancedSnapshotPacket(const AdvancedState& s,uint16_t sequence){Packet p;p.type=PacketType::AdvancedSnapshot;p.sequence=sequence;p.size=kAdvancedSnapshotSize;writeAdvancedSettings(s.settings,p.payload,kAdvancedSettingsSize);
  put32(p.payload+128,s.generation);put32(p.payload+132,s.at);for(unsigned n=0;n<10;++n)put32(p.payload+136+4*n,s.counts[n]);
  p.payload[176]=s.blinkerBusy;p.payload[177]=s.inputActive;p.payload[178]=s.windowPending;p.payload[179]=s.hPhase;put16(p.payload+180,s.hRaw);p.payload[182]=s.wakeCache;p.payload[183]=s.wakeWindow;put16(p.payload+184,s.wakeAttempts);p.payload[186]=s.wakeWriteFailed;p.payload[187]=s.strobeState;p.payload[188]=s.strobeReason;put16(p.payload+189,s.strobeAccepted);return p;
}
inline bool readAdvancedSnapshot(const Packet& p,AdvancedState& out){if(p.type!=PacketType::AdvancedSnapshot||p.size!=kAdvancedSnapshotSize)return false;AdvancedState s;
  if(!readAdvancedSettings(p.payload,kAdvancedSettingsSize,s.settings)||p.payload[176]>1||p.payload[177]>1||p.payload[178]>1||p.payload[179]>6||get16(p.payload+180)>4095)return false;
  if(p.payload[182]>3||p.payload[183]>1||get16(p.payload+184)>600||p.payload[186]>1)return false;
  if(p.payload[187]>4||p.payload[188]>7||p.payload[191])return false;
  s.generation=get32(p.payload+128);s.at=get32(p.payload+132);for(unsigned n=0;n<10;++n)s.counts[n]=get32(p.payload+136+4*n);
  s.blinkerBusy=p.payload[176];s.inputActive=p.payload[177];s.windowPending=p.payload[178];s.hPhase=p.payload[179];s.hRaw=get16(p.payload+180);s.wakeCache=p.payload[182];s.wakeWindow=p.payload[183];s.wakeAttempts=get16(p.payload+184);s.wakeWriteFailed=p.payload[186];s.strobeState=p.payload[187];s.strobeReason=p.payload[188];s.strobeAccepted=get16(p.payload+189);out=s;return true;
}
}
