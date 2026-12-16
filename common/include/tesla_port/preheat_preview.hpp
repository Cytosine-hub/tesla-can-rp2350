// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "model.hpp"
#include "preheat_pure.h"

namespace tesla_port {
struct PreheatPreviewOptions {FeatureConfiguration config{};int16_t targetCx10=PREHEAT_TARGET_DEFAULT_CX10;};
struct PreheatPreviewStatus {
  bool enabled=false,heatWitness=false,averageValid=false,replyBreaker=false;
  uint8_t trip=PREHEAT_TRIP_UNKNOWN,skip=PREHEAT_SKIP_DISABLED,autoOff=PREHEAT_AUTOOFF_NONE;
  int16_t averageCx10=0;uint32_t virtualOk=0,virtualFail=0,bodyRx=0;
};
struct PreheatProposal {CanFrame frame{};uint32_t generation=0,token=0;bool valid=false,reply=false;};
// The payload selection and stop criteria follow the pinned flat-frame preheat
// runtime. This portable engine reports virtual attempts only, never heating or
// CAN success; thermal observers beyond the stop witnesses remain separate work.
class PreheatPreview {
 public:
  bool configure(const PreheatPreviewOptions& options,uint32_t now=0){
    if(!featureConfigurationValid(options.config)||options.config.requested||
       (options.config.preview&~featureBit(Feature::Preheat))||!preheatTargetInRangeCx10(options.targetCx10))return false;
    options_=options;stopped_=false;autoOff_=PREHEAT_AUTOOFF_NONE;invalidate(now);return true;
  }
  void invalidate(uint32_t now){
    for(auto& e:epochs_)e=0;
    initAt_=now;bodyRx_=0;bodySeen_=averageSeen_=hpSeen_=lastOkSeen_=attemptSeen_=replySeen_=false;
    for(unsigned i=0;i<2;++i){statorSeen_[i]=false;statorPower_[i]=statorAt_[i]=0;}
    trip_=PREHEAT_TRIP_UNKNOWN;replyArmed_=false;breaker_={};pending_={};lastOk_={};
    stallClock_=false;++generation_;if(!generation_)++generation_;
  }
  void observe(const CanFrame& f){
    if(!featureVehicleSelectionValid(options_.config)||!validFrame(f)||f.flags||!f.epoch)return;
    const auto& c=options_.config;const uint8_t logical=featureLogicalBus(c,f.bus);
    const uint8_t body=c.vehicle==VEHICLE_MODEL_YL?1:0;
    if(logical!=body)return;
    if(epochs_[f.bus]&&epochs_[f.bus]!=f.epoch)invalidate(f.timestampMs);
    epochs_[f.bus]=f.epoch;bodySeen_=true;bodyAt_=f.timestampMs;if(bodyRx_!=0xffffffffu)++bodyRx_;
    if(f.id==PREHEAT_SOURCE_ID||f.id==PREHEAT_TRIP_ID_ALT){
      if(lastOkSeen_&&preheatIsSelfEchoPure(true,uint32_t(f.timestampMs-lastOk_.timestampMs),f.data,lastOk_.data,f.dlc))return;
      trip_=preheatTripIdNextPure(trip_,f.id,f.dlc,f.data);
      if(enabled()&&trip_!=PREHEAT_TRIP_UNKNOWN&&preheatTripCanIdPure(trip_)==f.id&&
         preheatReplyArmPure(f.data,preheatTripFramePure(trip_),f.dlc))replyArmed_=true;
    }
    if(f.id==0x332){
      int16_t avg;if(preheatDecodeBrickTempAvgPure(f.data,f.dlc,avg)){averageSeen_=true;averageCx10_=avg;averageAt_=f.timestampMs;}
    }
    if(f.id==PREHEAT_STATOR_DIF_ID||f.id==PREHEAT_STATOR_DIR_ID){
      const unsigned i=f.id==PREHEAT_STATOR_DIF_ID?0:1;uint32_t value;
      if(preheatDecodeStatorHeatPure(f.data,f.dlc,value)){statorSeen_[i]=true;statorPower_[i]=value;statorAt_[i]=f.timestampMs;}
    }
    if(f.id==0x3a1){uint32_t value;if(preheatDecodeHpBattHeatPowerPure(f.data,f.dlc,value)){hpSeen_=true;hpW_=value;hpAt_=f.timestampMs;}}
  }
  PreheatProposal service(uint32_t now,bool virtualTransport=false){
    evaluateStop(now);
    const uint8_t reason=eligibility(now,virtualTransport);
    if(reason!=PREHEAT_SKIP_NONE){replyArmed_=false;pending_={};return {};}
    if(pending_.valid){if(uint32_t(now-pending_.frame.timestampMs)<=100)return {};pending_={};}
    bool reply=false;
    if(replyArmed_&&(!replySeen_||uint32_t(now-lastReplyAt_)>=PREHEAT_REPLY_MIN_GAP_MS)){
      reply=preheatReplyBreakerAllowPure(breaker_,now);if(!reply)replyArmed_=false;
    }
    // Explicit attempt bound also covers a virtual transport that keeps failing.
    if(!reply&&attemptSeen_&&uint32_t(now-lastAttemptAt_)<PREHEAT_PERIOD_MS)return {};
    PreheatProposal p;p.valid=true;p.reply=reply;p.generation=generation_;
    p.token=++token_;if(!p.token)p.token=++token_;
    p.frame.id=preheatTripCanIdPure(trip_);p.frame.bus=options_.config.buses[options_.config.vehicle==VEHICLE_MODEL_YL?1:0];
    p.frame.dlc=8;p.frame.epoch=epochs_[p.frame.bus];p.frame.timestampMs=now;
    std::memcpy(p.frame.data,preheatTripFramePure(trip_),8);pending_=p;attemptSeen_=true;lastAttemptAt_=now;
    if(reply){replyArmed_=false;replySeen_=true;lastReplyAt_=now;}return p;
  }
  bool reportVirtualResult(const PreheatProposal& p,bool accepted,uint32_t now){
    if(!pending_.valid||p.generation!=generation_||p.token!=pending_.token)return false;
    const auto current=pending_;pending_={};
    if(accepted&&uint32_t(now-current.frame.timestampMs)<=100){
      ++virtualOk_;lastOk_=current.frame;lastOk_.timestampMs=now;lastOkSeen_=true;
      if(!stallClock_){stallClock_=true;stallSince_=now;}
    }else ++virtualFail_;
    return true;
  }
  PreheatPreviewStatus status(uint32_t now,bool virtualTransport=false){
    evaluateStop(now);PreheatPreviewStatus s;s.enabled=enabled();s.trip=trip_;s.skip=eligibility(now,virtualTransport);
    s.autoOff=autoOff_;s.heatWitness=heatWitness(now);s.averageValid=averageSeen_&&uint32_t(now-averageAt_)<=PREHEAT_PACK_FRESH_MS;
    s.averageCx10=averageCx10_;s.replyBreaker=breaker_.tripped;s.virtualOk=virtualOk_;s.virtualFail=virtualFail_;s.bodyRx=bodyRx_;return s;
  }
 private:
  bool enabled()const{return !stopped_&&(options_.config.preview&featureBit(Feature::Preheat));}
  bool supported()const{return vehicleProfilePreheatSupported(options_.config.vehicle,options_.config.topology);}
  uint8_t eligibility(uint32_t now,bool transport)const{
    const auto reason=preheatEligibilityReasonPure(enabled(),supported(),uint32_t(now-initAt_)>=PREHEAT_BOOT_DELAY_MS,
        bodyRx_>PREHEAT_BODY_WARMUP_FRAMES,bodySeen_&&uint32_t(now-bodyAt_)<=3000,trip_!=PREHEAT_TRIP_UNKNOWN);
    return reason==PREHEAT_SKIP_NONE&&!transport?uint8_t(PREHEAT_SKIP_TX_BLOCKED):reason;
  }
  bool heatWitness(uint32_t now)const{
    bool hot=false;for(unsigned i=0;i<2;++i)hot|=statorSeen_[i]&&uint32_t(now-statorAt_[i])<=PREHEAT_STATOR_PAIR_FRESH_MS&&statorPower_[i]>0;
    return preheatHeatWitnessHotPure(trip_,hot,hpSeen_,uint32_t(now-hpAt_),hpW_);
  }
  void evaluateStop(uint32_t now){
    if(!enabled()||!supported())return;
    if(preheatTargetReachedPure(averageSeen_,uint32_t(now-averageAt_),averageCx10_,options_.targetCx10,PREHEAT_PACK_FRESH_MS)){
      stopped_=true;autoOff_=PREHEAT_AUTOOFF_TARGET;pending_={};replyArmed_=false;return;
    }
    if(stallClock_){
      if(heatWitness(now))stallSince_=now;
      else if(uint32_t(now-stallSince_)>=PREHEAT_STATOR_STALL_OFF_MS){stopped_=true;autoOff_=PREHEAT_AUTOOFF_STATOR_STALL;pending_={};replyArmed_=false;}
    }
  }
  PreheatPreviewOptions options_{};uint32_t epochs_[3]{},generation_=1,token_=0,initAt_=0,bodyRx_=0,bodyAt_=0;
  uint8_t trip_=PREHEAT_TRIP_UNKNOWN,autoOff_=PREHEAT_AUTOOFF_NONE;bool stopped_=false,bodySeen_=false,averageSeen_=false,hpSeen_=false;
  int16_t averageCx10_=0;uint32_t averageAt_=0,hpAt_=0,hpW_=0,statorPower_[2]{},statorAt_[2]{};bool statorSeen_[2]{};
  bool lastOkSeen_=false,attemptSeen_=false,replySeen_=false,replyArmed_=false,stallClock_=false;
  uint32_t lastAttemptAt_=0,lastReplyAt_=0,stallSince_=0,virtualOk_=0,virtualFail_=0;
  CanFrame lastOk_{};PreheatReplyBreakerPure breaker_{};PreheatProposal pending_{};
};
}
