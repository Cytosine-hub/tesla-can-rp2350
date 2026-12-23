// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "frame_policy.hpp"
#include "service_restore.hpp"

namespace tesla_port {
// Persist original payload, not the transformed value. Changing a restore
// mode must not destroy the original base tier used by the preserve modes.
struct ServiceRestoreCache {
  bool valid=false;
  uint8_t vehicle=0,turn=0,buses[3]{},data[6]{};
  bool matches(const FeatureConfiguration& c) const {
    return valid&&vehicle==c.vehicle&&turn==c.turnSignal&&std::memcmp(buses,c.buses,3)==0;
  }
  bool same(const ServiceRestoreCache& other) const {
    return valid==other.valid&&(!valid||(vehicle==other.vehicle&&turn==other.turn&&
      std::memcmp(buses,other.buses,3)==0&&std::memcmp(data,other.data,6)==0));
  }
};

class ServiceWakeReplay {
 public:
  static bool supported(const FeatureConfiguration& c) {
    return featureVehicleSelectionValid(c)&&vehicleProfileBodyControlsSupported(c.vehicle,c.topology)&&c.vehicle!=VEHICLE_MODEL_YL;
  }
  void configure(const FeatureConfiguration& c,bool enabled,uint8_t mode) {
    const bool wanted=enabled&&supported(c)&&(c.preview&featureBit(Feature::ServiceSettings));
    if(!wanted||!cache_.matches(c))clear();
    if(!wanted||!enabled_||mode_!=mode||config_.vehicle!=c.vehicle||config_.turnSignal!=c.turnSignal||
       std::memcmp(config_.buses,c.buses,3)!=0)pause();
    config_=c;enabled_=wanted;mode_=mode;
  }
  bool enabled() const {return enabled_;}
  void load(const ServiceRestoreCache& cache) {
    if(enabled_&&cache.matches(config_)){cache_=persisted_=cache;}
  }
  void clear() {cache_={};persisted_={};writeFailed_=false;pause();}
  void persistenceAttempted(uint32_t now) {writeAttempted_=true;lastWriteAttempt_=now;}
  void persistenceResult(bool ok) {
    if(ok)persisted_=cache_;
    writeFailed_=!ok;
  }
  uint8_t cacheState()const {
    if(!cache_.valid)return 0;
    if(!persisted_.valid)return 1;
    return cache_.same(persisted_)?2:3;
  }
  bool writeFailed()const{return writeFailed_;}
  bool windowOpen(uint32_t now)const{return window_&&trafficSeen_&&uint32_t(now-trafficAt_)<=1000&&uint32_t(now-armedAt_)<60000&&attempts_<600;}
  uint16_t attempts()const{return attempts_;}
  void closeWindow(){window_=false;}
  void pause() {
    epoch_=0;trafficSeen_=stockSeen_=window_=false;
    stockSequence_=0;echoOk_=false;learned_=false;attempts_=0;stableSamples_=0;
  }
  const ServiceRestoreCache& cache() const {return cache_;}
  bool persistReady(uint32_t now) const {
    // Do not consume a write opportunity for identical content. After a
    // failed write, apply the same cooldown to avoid a retry loop.
    if(!enabled_||!learned_||!stockSeen_||!cache_.valid||cache_.same(persisted_)||
       uint32_t(now-stockAt_)<50||uint32_t(now-stockAt_)>2500)return false;
    if(writeAttempted_&&uint32_t(now-lastWriteAttempt_)<kWriteIntervalMs)return false;
    if(!persisted_.valid)return true;
    // On a cold boot with an existing cache the previous write time is
    // unknowable. Wait a full interval of uptime before replacing it.
    if(!writeAttempted_&&now<kWriteIntervalMs)return false;
    return stableSamples_>=3&&uint32_t(stockAt_-stableSince_)>=2000;
  }
  uint32_t stockSequence() const {return stockSequence_;}
  void echoResult(uint32_t sequence,bool accepted) {
    if(sequence&&sequence==stockSequence_)echoOk_=accepted;
  }
  bool observe(const CanFrame& f,uint32_t now,uint8_t mode) {
    if(!enabled_||!validFrame(f)||f.flags||!f.epoch||f.bus!=config_.buses[1]||
       uint32_t(now-f.timestampMs)>100)return false;
    const bool resumed=!trafficSeen_||uint32_t(f.timestampMs-trafficAt_)>=6000;
    const bool epochChanged=trafficSeen_&&epoch_!=f.epoch;
    // A driver timeout can itself change epoch. Preserve an in-progress
    // window's budget across such restarts; real bus silence opens a new one.
    if(resumed||(epochChanged&&!window_&&(!attempts_||uint32_t(now-lastAttempt_)>=6000)))arm(now);
    if(resumed||epochChanged){stockSeen_=false;echoOk_=false;}
    trafficSeen_=true;trafficAt_=f.timestampMs;epoch_=f.epoch;
    if(f.id!=0x331||f.dlc!=6)return false;
    if(stockSeen_&&uint32_t(f.timestampMs-stockAt_)>=6000)arm(now);
    const bool sameStock=stockSeen_&&uint32_t(f.timestampMs-stockAt_)<=2500&&
      cache_.valid&&std::memcmp(cache_.data,f.data,6)==0;
    if(!sameStock){stableSamples_=1;stableSince_=f.timestampMs;}
    else if(stableSamples_<3)++stableSamples_;
    stockSeen_=true;stockAt_=f.timestampMs;
    if(!++stockSequence_)++stockSequence_;
    echoOk_=f.data[0]==serviceRestoreByte(f.data[0],mode);
    cache_.valid=true;cache_.vehicle=config_.vehicle;cache_.turn=config_.turnSignal;
    std::memcpy(cache_.buses,config_.buses,3);std::memcpy(cache_.data,f.data,6);
    learned_=true;
    return true;
  }
  uint32_t deadline(uint32_t now)const {
    const uint32_t remaining=60000u-uint32_t(now-armedAt_);
    return now+(remaining<20?remaining:20);
  }
  FramePolicyDecision service(const FramePolicyContext& c,uint8_t mode) {
    FramePolicyDecision out;
    const uint32_t now=c.now;
    if(c.summonPriority||(c.apValid&&uint32_t(now-c.apAt)<=kStaleMs&&teslaApStateActivePure(c.apState)))closeWindow();
    if(!enabled_||!window_||!cache_.matches(config_)||!trafficSeen_||!epoch_||uint32_t(now-trafficAt_)>1000)return out;
    const uint32_t age=uint32_t(now-armedAt_);
    if(age>=60000||attempts_>=600){window_=false;return out;}
    // A newly observed stock frame has first use of the bus. Successfully
    // handled fresh stock suppresses wake replay, including already-good data.
    if(stockSeen_){
      const uint32_t stockAge=uint32_t(now-stockAt_);
      if(stockAge<100||(stockAge<2000&&echoOk_))return out;
    }
    const uint32_t period=age<5000?50:100;
    if(attempts_&&uint32_t(now-lastAttempt_)<period)return out;
    ++attempts_;lastAttempt_=now;
    out.frame.id=0x331;out.frame.dlc=6;out.frame.bus=config_.buses[1];out.frame.epoch=epoch_;
    out.frame.timestampMs=now;std::memcpy(out.frame.data,cache_.data,6);
    out.frame.data[0]=serviceRestoreByte(out.frame.data[0],mode);
    out.changed=featureBit(Feature::ServiceSettings);
    return out;
  }
 private:
  void arm(uint32_t now) {window_=true;armedAt_=now;attempts_=0;}
  static constexpr uint32_t kWriteIntervalMs=300000;
  FeatureConfiguration config_{};
  ServiceRestoreCache cache_{},persisted_{};
  uint32_t epoch_=0,trafficAt_=0,stockAt_=0,armedAt_=0,lastAttempt_=0,stockSequence_=0,stableSince_=0,lastWriteAttempt_=0;
  uint16_t attempts_=0;uint8_t mode_=0,stableSamples_=0;
  bool writeAttempted_=false,writeFailed_=false,enabled_=false,trafficSeen_=false,stockSeen_=false,window_=false,echoOk_=false,learned_=false;
};
}
