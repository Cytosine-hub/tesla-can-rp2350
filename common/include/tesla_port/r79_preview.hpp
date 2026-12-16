// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "frame_policy.hpp"
#include "r79_fixed_policy_pure.h"
#include "summon_state_pure.h"

namespace tesla_port {
struct R79PreviewOptions {
  FeatureConfiguration config{};
  uint8_t bit18=R79_BIT18_DEFAULT_PURE;
  bool preserveBit47=false,quietReinject=false;
  uint16_t quietDelayMs=R79_FIXED_QUIET_DELAY_MS_PURE;
  R79ApGateConfigPure apGate{false,R79_AP_GATE_BLOCK_PURE,2,false};
};
struct R79PreviewStatus {
  bool postApOffHold=false,apFresh=false,apActive=false,gearFresh=false,remoteStartup=false,summonConfirmed=false,authorized=false;
  uint8_t gear=TESLA_GEAR_INVALID,priority=SUMMON_PRIORITY_NORMAL,reason=R79_TX_REASON_DEFAULT;
  uint32_t virtualOk=0,virtualFail=0,deadlineSkips=0;
};
struct R79Proposal {CanFrame frame{};uint32_t generation=0,token=0,deadline=0;bool valid=false,quiet=false;};
// Portable source/session/quiet-slot adapter. Driver queue reservations and
// input-priority arbitration are deliberately NOT emulated as successful CAN.
class R79Preview {
 public:
  bool configure(const R79PreviewOptions& options){
    if(!featureConfigurationValid(options.config)||options.config.requested||
       (options.config.preview&~(featureBit(Feature::R79)|featureBit(Feature::Summon)))||
       options.bit18>1||options.quietDelayMs>R79_FIXED_QUIET_HARD_END_MS_PURE||
       !r79ApGateConfigValidPure(options.apGate))return false;
    options_=options;invalidate();return true;
  }
  uint32_t revocation()const{return revocation_;}
  void invalidate(){
    // AP-exit hold survives configuration and local CAN recovery. Only a
    // fresh AP/Summon/Park observation below can release it.
    ++revocation_;
    for(auto& e:epochs_)e=0;
    primary_={-1,0,false};fallback_={-1,0,false};primaryRaw_=fallbackRaw_=0;
    compat_={};manual_={};apSession_={};apSeen_=acaSeen_=sprSeen_=stockSeen_=false;
    apAt_=acaAt_=sprAt_=0;apState_=spr_=0;quiet_={};stock_={};lastAuthorized_=false;cancelPending();
  }
  void observe(const CanFrame& f){
    if(!featureVehicleSelectionValid(options_.config)||!validFrame(f)||f.flags||!f.epoch)return;
    if(epochs_[f.bus]&&epochs_[f.bus]!=f.epoch)invalidate();
    epochs_[f.bus]=f.epoch;
    const auto route=summonRoutePure(options_.config.vehicle,options_.config.topology);
    const uint8_t logical=featureLogicalBus(options_.config,f.bus);if(logical>1)return;
    const uint8_t mask=uint8_t(1u<<logical);
    if((route.gearBusMask&mask)&&(f.id==0x118||f.id==0x186)){
      const uint8_t raw=(f.data[2]>>5)&7;const bool valid=f.dlc==8&&raw>=1&&raw<=4;
      const SummonGearObservationPure observation{int8_t(valid?(raw==1?1:0):-1),f.timestampMs,valid};
      if(f.id==0x118){
        primary_=observation;primaryRaw_=raw;acaSeen_=valid;acaAt_=f.timestampMs;
        if(valid)summonV26CompatApply118Pure(compat_,observation.state,(f.data[6]&4)!=0,f.timestampMs);
      }else{fallback_=observation;fallbackRaw_=raw;
        if(valid)summonV26CompatApply186Pure(compat_,observation.state,f.timestampMs,5000,route.allow186Fallback);
      }
    }
    if((route.dasBusMask&mask)&&f.id==0x399){
      const auto das=dasStatus399DecodePure(f.data,f.dlc);
      if(apSeen_&&uint32_t(f.timestampMs-apAt_)>3000)apSession_={};
      if(apSeen_&&dasStateApActivePure(true,apState_)&&
         !dasStateApActivePure(das.valid,das.apState)){
        postApOffHold_=true;quiet_={};cancelPending();++revocation_;
      }
      apSeen_=das.valid;apAt_=f.timestampMs;apState_=das.apState;
      r79ApGateObservePure(apSession_,options_.apGate,f.timestampMs,das.valid,dasStateApActivePure(das.valid,das.apState));
    }
    if((route.sprBusMask&mask)&&f.id==0x3f8){
      sprSeen_=f.dlc==8;sprAt_=f.timestampMs;spr_=sprSeen_?(f.data[3]>>4)&15:0;
      if(sprSeen_)summonV26CompatApplySprPure(compat_,spr_);
    }
    if((route.transportBusMask&mask)&&f.id==0x3fd){
      cancelPending();
      if(f.dlc!=8){quiet_={};stockSeen_=false;return;}
      const uint8_t mux=f.data[0]&7;
      r79FixedQuietObserveStockPure(quiet_,mux,f.timestampMs,enabled()&&options_.quietReinject,options_.quietDelayMs);
      if(mux==1){stock_=f;stockSeen_=true;reactive_=true;}
    }
    updatePolicy(f.timestampMs);
  }
  R79PreviewStatus status(uint32_t now){return updatePolicy(now);}
  R79Proposal service(uint32_t now,bool virtualTransport=false){
    const auto policy=updatePolicy(now);
    const bool allowed=virtualTransport&&policy.authorized&&stockSeen_&&uint32_t(now-stock_.timestampMs)<=kStaleMs;
    if(awaiting_.valid){
      if(!r79FixedDeadlineExpiredPure(now,awaiting_.deadline))return {};
      awaiting_={};retry_=false;++deadlineSkips_;return {};
    }
    bool quiet=false;uint32_t deadline=0;
    if(retry_){
      if(!r79FixedTimeReachedPure(now,retryAt_))return {};
      quiet=retryQuiet_;deadline=retryDeadline_;retry_=false;
      if(!allowed||r79FixedDeadlineExpiredPure(now,deadline)||(quiet&&!r79FixedQuietRetrySafePure(quiet_,now))){++deadlineSkips_;return {};}
    }else if(reactive_){
      reactive_=false;deadline=stock_.timestampMs+100;
      if(!allowed||r79FixedDeadlineExpiredPure(now,deadline))return {};
      retryIndex_=0;
    }else{
      const auto action=r79FixedQuietStepPure(quiet_,now,allowed);
      if(action!=R79_FIXED_QUIET_FIRE_PURE){if(action==R79_FIXED_QUIET_GUARD_SKIP_PURE)++deadlineSkips_;return {};}
      quiet=true;deadline=r79FixedQuietHardDeadlinePure(quiet_);retryIndex_=0;
    }
    R79Proposal p;p.valid=true;p.quiet=quiet;p.generation=generation_;p.token=++token_;if(!p.token)p.token=++token_;
    p.deadline=deadline;p.frame=stock_;p.frame.timestampMs=now;
    r79FixedApplyBitsPure(p.frame.data,options_.bit18,options_.preserveBit47);
    awaiting_=p;return p;
  }
  bool reportVirtualResult(const R79Proposal& p,bool accepted,uint32_t now){
    if(!awaiting_.valid||p.generation!=generation_||p.token!=awaiting_.token)return false;
    const auto current=awaiting_;awaiting_={};
    if(accepted&&!r79FixedDeadlineExpiredPure(now,current.deadline)){++virtualOk_;return true;}
    ++virtualFail_;
    const uint16_t delay=r79RetryDelayMsPure(retryIndex_++);
    if(delay&&r79FixedDeadlineWaitBudgetPure(now,current.deadline,delay)==delay){
      retry_=true;retryAt_=now+delay;retryDeadline_=current.deadline;retryQuiet_=current.quiet;
    }
    return true;
  }
 private:
  bool enabled()const{return options_.config.preview!=0;}
  void cancelPending(){reactive_=retry_=false;awaiting_={};retryIndex_=0;++generation_;if(!generation_)++generation_;}
  R79PreviewStatus updatePolicy(uint32_t now){
    R79PreviewStatus out;const auto& c=options_.config;
    const auto route=summonRoutePure(c.vehicle,c.topology);
    const auto gear=summonFreshGearPure(now,primary_,fallback_,route.allow186Fallback,3000);
    out.gearFresh=gear.valid;out.gear=gear.valid?(gear.source==SUMMON_GEAR_118?primaryRaw_:fallbackRaw_):0;
    out.apFresh=apSeen_&&uint32_t(now-apAt_)<=3000;out.apActive=out.apFresh&&dasStateApActivePure(true,apState_);
    const bool acaFresh=acaSeen_&&uint32_t(now-acaAt_)<=750;
    const bool sprFresh=sprSeen_&&uint32_t(now-sprAt_)<=2500;
    out.remoteStartup=(acaFresh&&compat_.acaActive)||(sprFresh&&spr_!=0);
    out.summonConfirmed=acaFresh&&sprFresh&&compat_.summoning;
    if(out.apActive||out.summonConfirmed||(out.gearFresh&&out.gear==TESLA_GEAR_P))postApOffHold_=false;
    out.postApOffHold=postApOffHold_;
    r79ManualSuppressionUpdatePure(manual_,out.gearFresh,out.gear,out.apFresh,out.apActive,
        dasStateManualPure(out.apFresh,apState_),out.summonConfirmed,out.remoteStartup);
    const auto decision=r79TxDecisionPure(out.apActive,out.summonConfirmed,manual_,options_.apGate.allowManualDriving);
    out.reason=decision.reason;out.priority=summonTxPriorityStatePure(out.gearFresh,out.gear,out.remoteStartup,out.summonConfirmed);
    const auto ap=r79ApGateDecisionPure(options_.apGate,apSession_,now,out.apFresh,out.apActive);
    const bool selection=(c.preview&featureBit(Feature::R79))||((c.preview&featureBit(Feature::Summon))&&out.summonConfirmed);
    // Adaptation: a completely unknown source set never grants preview
    // permission, even though the upstream default-on policy can bypass it.
    const bool witnessed=out.apFresh||out.summonConfirmed||(out.gearFresh&&out.gear==TESLA_GEAR_P);
    out.authorized=selection&&route.valid&&witnessed&&decision.txEnabled&&ap.allowed&&!postApOffHold_;
    if(lastAuthorized_&&!out.authorized){cancelPending();quiet_={};++revocation_;}
    lastAuthorized_=out.authorized;
    out.virtualOk=virtualOk_;out.virtualFail=virtualFail_;out.deadlineSkips=deadlineSkips_;return out;
  }
  R79PreviewOptions options_{};uint32_t epochs_[3]{},generation_=1,token_=0;
  SummonGearObservationPure primary_{-1,0,false},fallback_{-1,0,false};uint8_t primaryRaw_=0,fallbackRaw_=0;
  SummonV26CompatStatePure compat_{};R79ManualSuppressionPure manual_{};R79ApGateSessionPure apSession_{};
  R79FixedQuietStatePure quiet_{};CanFrame stock_{};R79Proposal awaiting_{};
  bool apSeen_=false,acaSeen_=false,sprSeen_=false,stockSeen_=false,reactive_=false,retry_=false,retryQuiet_=false,lastAuthorized_=false;
  bool postApOffHold_=false;uint32_t revocation_=0;
  uint8_t apState_=0,spr_=0,retryIndex_=0;uint32_t apAt_=0,acaAt_=0,sprAt_=0,retryAt_=0,retryDeadline_=0;
  uint32_t virtualOk_=0,virtualFail_=0,deadlineSkips_=0;
};
}
