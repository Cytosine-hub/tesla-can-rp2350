// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "model.hpp"

namespace tesla_port {
constexpr uint16_t kFeatureSnapshotSize = 48;
// At most one periodic read and one explicit configuration response may be
// pending on C3. Unsolicited/duplicate snapshots never refresh UI liveness.
class FeatureReplyGate {
 public:
  void reset(){for(auto& e:expected_)e.valid=false;}
  void expect(bool configuration,uint16_t sequence,uint32_t now){expected_[configuration?1:0]={sequence,now,true};}
  bool accept(uint16_t sequence,uint32_t now){
    for(auto& e:expected_)if(e.valid&&e.sequence==sequence&&uint32_t(now-e.at)<=kStaleMs){e.valid=false;return true;}
    return false;
  }
 private:
  struct Expected {uint16_t sequence=0;uint32_t at=0;bool valid=false;} expected_[2]{};
};
struct FeatureSnapshot {
  FeaturePreviewSettings settings{};
  uint32_t generation = 1, observed = 0, decisions = 0;
  uint32_t lastDecisionAt = 0, lastToken = 0, at = 0;
  uint32_t previewSupported = featureBit(Feature::AutoBlinker), actuators = 0;
  uint8_t lastDirection = 0, noaPhase = 0;
  bool apFresh = false, armed = false;
};
inline Packet featureSnapshotPacket(const FeatureSnapshot& s, uint16_t sequence) {
  Packet p; p.type = PacketType::FeaturePreview; p.sequence = sequence; p.size = kFeatureSnapshotSize;
  auto* d = p.payload; d[0] = 1; d[1] = s.settings.config.vehicle; d[2] = s.settings.config.turnSignal;
  d[3] = s.settings.config.preview != 0;
  for (unsigned n = 0; n < 3; ++n) d[4+n] = s.settings.config.buses[n];
  d[7] = s.settings.stabilizationSeconds; put32(d+8,s.settings.delayMs);
  put32(d+12,s.generation); put32(d+16,s.observed); put32(d+20,s.decisions);
  put32(d+24,s.lastDecisionAt); put32(d+28,s.lastToken); put32(d+32,s.at);
  d[36]=s.lastDirection;d[37]=s.apFresh;d[38]=s.noaPhase;d[39]=s.armed;
  put32(d+40,s.previewSupported);put32(d+44,s.actuators);return p;
}
inline bool readFeatureSnapshot(const Packet& p, FeatureSnapshot& out) {
  if (p.type != PacketType::FeaturePreview || p.size != kFeatureSnapshotSize) return false;
  const auto* d=p.payload;
  if(d[0]!=1||d[3]>1||d[36]>2||d[37]>1||d[38]>3||d[39]>1)return false;
  FeatureSnapshot s;
  s.settings.config.vehicle=d[1];s.settings.config.turnSignal=d[2];
  s.settings.config.topology=vehicleProfileDefaultTopology(d[1]);
  s.settings.config.preview=d[3]?featureBit(Feature::AutoBlinker):0;
  for(unsigned n=0;n<3;++n)s.settings.config.buses[n]=d[4+n];
  s.settings.stabilizationSeconds=d[7];s.settings.delayMs=get32(d+8);
  if(!featurePreviewSettingsValid(s.settings))return false;
  s.generation=get32(d+12);s.observed=get32(d+16);s.decisions=get32(d+20);
  s.lastDecisionAt=get32(d+24);s.lastToken=get32(d+28);s.at=get32(d+32);
  s.lastDirection=d[36];s.apFresh=d[37];s.noaPhase=d[38];s.armed=d[39];
  s.previewSupported=get32(d+40);s.actuators=get32(d+44);
  if(s.previewSupported!=featureBit(Feature::AutoBlinker)||s.actuators!=0)return false;
  out=s;return true;
}
}
