// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "frame_policy.hpp"
#include "mode_h_pure.h"

namespace tesla_port {
enum class TorqueMode:uint8_t {A=0,B=1,C=3,H=7};
struct TorquePreviewOptions {
  FeatureConfiguration config{};TorqueMode mode=TorqueMode::A;
  uint16_t burstMs=1000,pauseMs=1500,stepMs=200,rawA=0x8b6,rawB[4]{0x8b6,0x898,0x76c,0x74e},cMin=0x898,cMax=0x8b6,cStep=15;uint8_t handsOnPercent=100;
  bool pauseAtZero=false,ignoreAp=false;
  uint8_t hStopBehavior=nagModeHDefaultStopBehaviorPure();
  uint32_t seed=0x52345634u;ModeHConfigPure h=modeHDefaultConfigPure();
};
struct TorqueProposal {CanFrame frame{};uint32_t generation=0,token=0;bool valid=false;};
// Fixed stock IDs and default A/B/C tables only. Configurable arbitrary CAN
// selectors/tables are not exposed. Mode H uses the unchanged upstream engine.
class TorquePreview {
 public:
  bool configure(const TorquePreviewOptions& options,uint32_t now=0){
    const auto mode=options.mode;
    if(!featureConfigurationValid(options.config)||options.config.requested||
       (options.config.preview&~featureBit(Feature::NagTorque))||
       (mode!=TorqueMode::A&&mode!=TorqueMode::B&&mode!=TorqueMode::C&&mode!=TorqueMode::H)||
       options.handsOnPercent>100||options.burstMs>10000||options.pauseMs>10000||
       !options.stepMs||options.stepMs>10000||options.rawA>4093||options.cMin>options.cMax||options.cMax>4093||!options.cStep||options.cStep>4093||
       options.rawB[0]>4093||options.rawB[1]>4093||options.rawB[2]>4093||options.rawB[3]>4093||!nagModeHStopBehaviorValidPure(options.hStopBehavior)||!modeHConfigValidPure(options.h))return false;
    options_=options;invalidate(now);return true;
  }
  uint32_t revocation()const{return revocation_;}
  void invalidate(uint32_t now){
    ++revocation_;
    for(auto& e:epochs_)e=0;
    initAt_=now;partyRx_=0;apValid_=speedValid_=lastTxSeen_=phaseSeen_=false;warningActive_=false;
    apAt_=speedAt_=warningAt_=warningEpoch_=0;apState_=hands_=0xff;speed_=0;
    modeHInitPure(h_,options_.seed);walk_=uint16_t(options_.seed);if(!walk_)walk_=0xace1;
    cRaw_=uint16_t((uint32_t(options_.cMin)+options_.cMax)/2);index_=0;hoSequence_=0;pending_={};skip_=NAG_SKIP_DISABLED;++generation_;if(!generation_)++generation_;
  }
  TorqueProposal evaluate(const CanFrame& f,uint32_t now){
    if(!featureVehicleSelectionValid(options_.config)||!validFrame(f)||f.flags||!f.epoch)return {};
    if(epochs_[f.bus]&&epochs_[f.bus]!=f.epoch)invalidate(now);
    epochs_[f.bus]=f.epoch;
    const auto& c=options_.config;const uint8_t logical=featureLogicalBus(c,f.bus);
    const uint8_t party=c.vehicle==VEHICLE_MODEL_YL?0:2,apBus=c.vehicle==VEHICLE_MODEL_YL?0:1;
    if(logical==party&&partyRx_!=0xffffffffu)++partyRx_;
    if(logical==apBus&&f.id==0x399){
      const auto d=dasStatus399DecodePure(f.data,f.dlc);
      const bool wasAp=dasStateApActivePure(apValid_,apState_),isAp=dasStateApActivePure(d.valid,d.apState);
      if(isAp&&!wasAp&&options_.mode==TorqueMode::B){phaseSeen_=true;phaseAt_=f.timestampMs;}
      if(isAp!=wasAp&&!options_.ignoreAp){
        pending_={};++generation_;if(!generation_)++generation_;++revocation_;
        if(options_.mode==TorqueMode::H){
          lastTxSeen_=false;
          // Portable session seed; ESP32 hardware RNG is not available here.
          modeHReseedPure(h_,h_.base.rngState^f.timestampMs^generation_^options_.seed);
        }
      }
      apValid_=d.valid;apAt_=f.timestampMs;apState_=d.apState;
      if(d.valid){if(modeHVisualWarningEdgePure(hands_,d.handsOnState)){++warningEpoch_;if(!warningEpoch_)++warningEpoch_;warningAt_=f.timestampMs;}
        hands_=d.handsOnState;warningActive_=modeHVisualWarningActivePure(hands_);}
    }
    if(logical==party&&f.id==0x257){speedValid_=nagDecodePartySpeedRawPure(f.data,f.dlc,speed_);speedAt_=f.timestampMs;}
    if(logical!=party||f.id!=0x370||f.dlc!=8||uint32_t(now-f.timestampMs)>100)return {};
    const auto checksum=[](const uint8_t* data){uint16_t sum=0x73;for(unsigned n=0;n<7;++n)sum+=data[n];return uint8_t(sum);};
    if(f.data[7]!=checksum(f.data))return {};
    const uint8_t ho=f.data[4]>>6;const uint16_t raw=uint16_t((f.data[2]&15)<<8)|f.data[3];if(raw>=4094)return {};
    bool ours=false;
    if(options_.mode==TorqueMode::H)ours=nagExactRecentTxEchoPure(true,lastTxSeen_,uint32_t(now-lastTx_.timestampMs),f.data,lastTx_.data,8);
    else if(ho==1){if(options_.mode==TorqueMode::C)ours=raw==cRaw_;else for(unsigned n=0;n<tableSize();++n)ours|=raw==table(n);}
    const bool apFresh=apValid_&&uint32_t(now-apAt_)<=kStaleMs;
    skip_=nagEligibilityReasonPure(bool(c.preview&featureBit(Feature::NagTorque)),uint32_t(now-initAt_)>=15000,partyRx_>1000,
        ours,ho,apFresh,dasStateApActivePure(apFresh,apState_),options_.ignoreAp);
    if(skip_!=NAG_SKIP_NONE){if(options_.mode==TorqueMode::H&&skip_!=NAG_SKIP_SELF_FRAME)modeHResetRuntimePure(h_,MH_IDLE);return {};}
    if(pending_.valid&&uint32_t(now-pending_.frame.timestampMs)<=100)return {};
    pending_={};
    const bool speedFresh=speedValid_&&uint32_t(now-speedAt_)<=1000;
    bool setHo=false,overrideHo=false;uint8_t hoLevel=0;uint16_t target=raw;
    if(options_.mode==TorqueMode::H){
      auto d=modeHStepPure(h_,options_.h,now,raw,true,speedValid_,speedFresh,speed_,warningEpoch_,warningAt_,warningActive_);
      if(!d.tx){
        if(nagModeHUseStopCarrierPure(options_.hStopBehavior,d.blockReason==MH_BLOCK_STOPPED))d.tx=true;
        else {skip_=d.blockReason==MH_BLOCK_SPEED_STALE?NAG_SKIP_SPEED_STALE:NAG_SKIP_STOPPED;return {};}
      }
      target=d.raw;setHo=d.setHo;overrideHo=d.hoOverrideValid;hoLevel=d.hoLevel;
    }else{
      if(nagPauseAtZeroBlocksPure(options_.pauseAtZero,speedValid_,speedFresh,speed_)){skip_=NAG_SKIP_STOPPED;return {};}
      if(!phaseSeen_){phaseSeen_=true;phaseAt_=lastChangeAt_=now;}
      if(options_.mode==TorqueMode::A){target=table(index_++);setHo=(uint32_t(hoSequence_)*100u)/65536u<options_.handsOnPercent;hoSequence_=uint16_t(hoSequence_*1103u+12345u);}
      if(options_.mode==TorqueMode::B){const uint32_t cycle=uint32_t(options_.burstMs)+options_.pauseMs;
        if(uint32_t(now-phaseAt_)%(cycle?cycle:1)>=options_.burstMs){skip_=NAG_SKIP_DECISION;return {};}
        if(uint32_t(now-lastChangeAt_)>=options_.stepMs){index_=uint8_t((index_+1)%tableSize());lastChangeAt_=now;}target=table(index_);setHo=true;
      }
      if(options_.mode==TorqueMode::C){if(uint32_t(now-lastChangeAt_)>=options_.stepMs){cRaw_=nextC(cRaw_,walk_);lastChangeAt_=now;}target=cRaw_;setHo=true;}
    }
    TorqueProposal p;p.valid=true;p.frame=f;p.frame.timestampMs=now;p.generation=generation_;p.token=++token_;if(!p.token)p.token=++token_;
    p.frame.data[2]=uint8_t((p.frame.data[2]&0xf0)|((target>>8)&15));p.frame.data[3]=uint8_t(target);
    if(overrideHo)p.frame.data[4]=uint8_t((p.frame.data[4]&0x3f)|((hoLevel>2?2:hoLevel)<<6));else if(setHo)p.frame.data[4]|=0x40;
    p.frame.data[6]=uint8_t((p.frame.data[6]&0xf0)|((p.frame.data[6]+1)&15));p.frame.data[7]=checksum(p.frame.data);pending_=p;return p;
  }
  bool reportVirtualResult(const TorqueProposal& p,bool accepted,uint32_t now){
    if(!pending_.valid||p.generation!=generation_||p.token!=pending_.token)return false;
    if(accepted&&uint32_t(now-pending_.frame.timestampMs)<=100){lastTx_=pending_.frame;lastTx_.timestampMs=now;lastTxSeen_=true;}
    pending_={};return true;
  }
  const ModeHStatePure& hState()const{return h_;}
  NagSkipReasonPure skip()const{return skip_;}
 private:
  unsigned tableSize()const{return options_.mode==TorqueMode::B?4:1;}
  uint16_t table(unsigned n)const{return options_.mode==TorqueMode::A?options_.rawA:options_.rawB[n%4];}
  uint16_t nextC(uint16_t raw,uint16_t& seed)const{
    const uint16_t low=raw>options_.cMin&&raw-options_.cMin>options_.cStep?uint16_t(raw-options_.cStep):options_.cMin;
    const uint16_t high=options_.cMax>raw&&options_.cMax-raw>options_.cStep?uint16_t(raw+options_.cStep):options_.cMax;
    seed=uint16_t(seed*1103u+12345u);return uint16_t(low+seed%(high-low+1));
  }
  TorquePreviewOptions options_{};ModeHStatePure h_{};TorqueProposal pending_{};CanFrame lastTx_{};
  uint32_t epochs_[3]{},generation_=1,revocation_=0,token_=0,initAt_=0,partyRx_=0,apAt_=0,speedAt_=0,warningEpoch_=0,warningAt_=0,phaseAt_=0,lastChangeAt_=0;
  uint16_t speed_=0,cRaw_=0x8a7,walk_=0xace1,hoSequence_=0;uint8_t apState_=0xff,hands_=0xff,index_=0;
  bool apValid_=false,speedValid_=false,lastTxSeen_=false,phaseSeen_=false,warningActive_=false;NagSkipReasonPure skip_=NAG_SKIP_DISABLED;
};
}
