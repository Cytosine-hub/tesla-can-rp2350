// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "model.hpp"
#include "automatic_shift/gear_shift_pure.h"
#include "automatic_shift/gear_hint_display_pure.h"
#include "automatic_shift/gear_hint_v12_live_pure.h"

namespace tesla_port {
struct ShiftPreviewOptions {FeatureConfiguration config{};gearshift::Config shift{};};
struct ShiftProposal {CanFrame frame{};uint32_t token=0,generation=0;bool valid=false;};
// Adapted input/candidate/actuation lifecycle from gear_shift_runtime.h. All
// actions are returned to the replay caller; there is no physical driver sink.
class ShiftPreview {
 public:
  bool configure(ShiftPreviewOptions options){
    options.shift.enabled=(options.config.preview&featureBit(Feature::SmartShift))!=0;
    if(!featureConfigurationValid(options.config)||options.config.requested||
       (options.config.preview&~featureBit(Feature::SmartShift))||!gearshift::configValid(options.shift))return false;
    options_=options;invalidate();return true;
  }
  void invalidate(){
    live_.reset();vision_={};vision_.brakeGated=false;templates_.reset();prearm_.reset();manual_.reset();radar_.reset();
    lastPrearm_={};pending_={};for(auto& e:epochs_)e=0;
    // Recovery/configuration cannot manufacture a new physical brake edge.
    brakeEpoch_.update(false,false);++generation_;if(!generation_)++generation_;
  }
  void observe(const CanFrame& f){
    if(!featureVehicleSelectionValid(options_.config)||!validFrame(f)||!f.epoch)return;
    if(epochs_[f.bus]&&epochs_[f.bus]!=f.epoch)invalidate();
    epochs_[f.bus]=f.epoch;
    const uint8_t logical=featureLogicalBus(options_.config,f.bus);
    live_.observe(logical,f.id,f.dlc,f.flags&1,f.flags&2,f.data,f.timestampMs);
    vision_.observe(logical,f.id,f.dlc,f.flags&1,f.flags&2,f.data,f.timestampMs);
    templates_.observe(logical,f.id,f.dlc,f.flags&1,f.flags&2,f.data,f.timestampMs);
  }
  ShiftProposal service(uint32_t now,bool virtualTransport=false){
    if(pending_.valid){
      if(uint32_t(now-pending_.frame.timestampMs)<=100)return {};
      fail(now);pending_={};
    }
    const auto& c=options_.config;const auto& cfg=options_.shift;
    const bool available=virtualTransport&&vehicleProfileCanAIsBody(c.vehicle,c.topology)&&vehicleProfileCanBIsChassis(c.vehicle,c.topology);
    auto in=live_.inputs(cfg.speedBus,now,false);safety_=safety(in,now,c.vehicle!=VEHICLE_MODEL_Y_JUNIPER);
    const bool speedCut=gearhintv12live::hardSpeedCut(in,now,cfg.hardCutSpeedKph);
    live_.setDecisionSpeedCut(speedCut||!safety_.speedValid);
    gearshift::Decision decision;lastPrearm_={};const auto lc=liveConfig();
    if(speedCut||!available||!safety_.speedValid){
      prearm_.reset();lastPrearm_.speedCut=speedCut;lastPrearm_.reason=speedCut?gearhintv12live::Reason::HardSpeedCut:
          !available?gearhintv12live::Reason::ReceiverUnavailable:gearhintv12live::Reason::SpeedInvalid;
    }else{
      in=live_.inputs(cfg.speedBus,now);gearhint::HintResult pair;
      if(cfg.protocol!=gearshift::Protocol::V12)pair=vision_.result(now,available,gearhint::kPrearmPairHoldMs);
      gearhintv12live::Proposal vp;
      if(pair.hint!=gearhint::DisplayHint::None){vp.candidate=pair.hint==gearhint::DisplayHint::Forward?
          gearhintv12live::Candidate::Forward:gearhintv12live::Candidate::Reverse;vp.reason=gearhintv12live::Reason::CandidateReady;vp.rule="V13V14_PAIR";}
      const bool vision=cfg.protocol==gearshift::Protocol::V13V14||
          (cfg.protocol==gearshift::Protocol::Auto&&vp.candidate!=gearhintv12live::Candidate::None&&!gearhintv12live::sameGear(vp.candidate,in.gear));
      bool conflict=false;
      if(cfg.protocol==gearshift::Protocol::Auto&&vision){
        auto rp=in.front.valid&&in.rear.valid?gearhintv12live::propose(in,lc):gearhintv12live::Proposal{};
        if(gearhintv12live::sameGear(rp.candidate,in.gear))rp={};
        conflict=rp.candidate!=gearhintv12live::Candidate::None&&rp.candidate!=vp.candidate;
      }
      if(conflict){prearm_.reset();lastPrearm_.reason=gearhintv12live::Reason::ProbeUnknown;}
      else{
        lastPrearm_=prearm_.update(in,now,lc,vision?&vp:nullptr);
        if(lastPrearm_.source==gearhintv12live::CandidateSource::VehiclePair&&pair.remainingMs<lastPrearm_.remainingMs)lastPrearm_.remainingMs=pair.remainingMs;
        if(lastPrearm_.ready&&!(lastPrearm_.radarSteeringRequired&&lastPrearm_.source==gearhintv12live::CandidateSource::Radar))decision=decisionFrom(lastPrearm_,false);
      }
    }
    const bool pressed=safety_.driverBrake==2;
    safety_.brakeEdge=brakeEpoch_.update(pressed,safety_.driverBrake==1||safety_.driverBrake==2);
    safety_.brakeEpoch=brakeEpoch_.epoch();safety_.brakeEpochValid=brakeEpoch_.armed(pressed);
    bool priority=false;
    if(cfg.requireSteering&&in.gear!=1&&!speedCut&&available){
      auto rp=radar_.update(in,now,lc,safety_.brakeEpoch,safety_.brakeEdge,safety_.brakeEpochValid,
          lastPrearm_.ready&&lastPrearm_.source==gearhintv12live::CandidateSource::Radar,lastPrearm_.candidate);
      if(rp.radarPriority){lastPrearm_=rp;priority=true;if(rp.ready)decision=decisionFrom(rp,true);}
    }
    if(!decision.valid&&!speedCut&&available&&!priority&&(in.gear==1?cfg.parkSteeringFallback:cfg.steeringFallback)){
      lastPrearm_=manual_.update(in,now,lc,safety_.brakeEpoch,safety_.brakeEdge,safety_.brakeEpochValid);
      if(lastPrearm_.ready)decision=decisionFrom(lastPrearm_,true);
    }
    const auto action=engine_.service(now,available,safety_,cfg,decision,templates_);
    lastDeny_=speedCut?gearshift::Deny::HardSpeedCut:action.reason;
    if(!action.send)return {};
    ShiftProposal p;p.valid=true;p.generation=generation_;p.token=++token_;if(!p.token)p.token=++token_;
    p.frame.id=action.canId;p.frame.bus=c.buses[0];p.frame.dlc=action.dlc;p.frame.timestampMs=now;p.frame.epoch=epochs_[p.frame.bus];
    std::memcpy(p.frame.data,action.data,8);pending_=p;return p;
  }
  bool reportVirtualResult(const ShiftProposal& p,bool accepted,uint32_t now){
    if(!pending_.valid||p.generation!=generation_||p.token!=pending_.token)return false;
    if(!accepted||uint32_t(now-pending_.frame.timestampMs)>100)fail(now);
    pending_={};return true;
  }
  gearshift::Deny reason()const{return lastDeny_;}
  const gearshift::EngineState& engineState()const{return engine_.state;}
  const gearhintv12live::PrearmResult& prearm()const{return lastPrearm_;}
 private:
  void fail(uint32_t now){engine_.state.state=gearshift::ExecutionState::Failed;engine_.state.resultMs=engine_.state.lastAttemptMs=now;
    if(engine_.state.failures!=0xffffffffu)++engine_.state.failures;
    lastDeny_=gearshift::Deny::TxFailed;}
  gearhintv12live::Config liveConfig()const{
    const auto& c=options_.shift;gearhintv12live::Config l;l.requireSeatbelt=c.requireSeatbelt;l.requireSteering=c.requireSteering;
    l.steeringFallback=c.steeringFallback;l.parkSteeringFallback=c.parkSteeringFallback;
    l.parkSteeringCalibrated=options_.config.vehicle==VEHICLE_MODEL_Y_LEGACY;l.parkSteeringLeftIsNegative=true;
    l.maxSpeedKph=c.maxSpeedKph;l.hardCutSpeedKph=c.hardCutSpeedKph;l.cooldownMs=c.cooldownMs;
    l.pConfirmDeg=c.parkConfirmDeg;l.drConfirmDeg=c.driveReverseConfirmDeg;l.obstacleDeg=c.obstacleConfirmDeg;l.obstacleThresholdCm=c.obstacleThresholdCm;return l;
  }
  static gearshift::Decision decisionFrom(const gearhintv12live::PrearmResult& p,bool hold){return {true,
      p.candidate==gearhintv12live::Candidate::Forward?gearshift::Target::Drive:gearshift::Target::Reverse,gearhintv12live::sourceName(p.source),hold};}
  static gearshift::SafetyInputs safety(const gearhintv12live::Inputs& i,uint32_t now,bool applyRequired){
    using namespace gearhintv12live;gearshift::SafetyInputs s;s.gear=i.gear;s.driverBrake=i.driverBrake;s.brakeApply=i.brakeApply;
    s.accelerator=i.accelRaw;s.speedCentiKph=i.speedCentiKph;s.speedValid=freshTrack(i.tracks[Speed],now)&&speedRaw(i.tracks[Speed].frame.data)!=4095;
    s.leftFront=i.leftFront;s.leftRear=i.leftRear;s.rightFront=i.rightFront;s.rightRear=i.rightRear;s.trunk=i.trunk;s.buckle=i.buckle;s.brakeApplyRequired=applyRequired;
    if(!freshTrack(i.tracks[Gear],now))s.gear=s.accelerator=-1;
    if(!freshTrack(i.tracks[Brake],now))s.driverBrake=s.brakeApply=-1;
    if(!freshTrack(i.tracks[LeftDoors],now))s.leftFront=s.leftRear=-1;
    if(!freshTrack(i.tracks[RightDoors],now))s.rightFront=s.rightRear=s.trunk=-1;
    if(!freshTrack(i.tracks[Buckle],now))s.buckle=-1;
    return s;
  }
  ShiftPreviewOptions options_{};gearhintv12live::Observer live_{};gearhint::DisplayHintObserver vision_{};
  gearshift::TemplateObserver templates_{};gearshift::BrakeEpochTracker brakeEpoch_{};gearshift::ExecutionEngine engine_{};
  gearhintv12live::PrearmTracker prearm_{};gearhintv12live::BrakeSteeringTracker manual_{};gearhintv12live::RadarSteeringTracker radar_{};
  gearhintv12live::PrearmResult lastPrearm_{};gearshift::SafetyInputs safety_{};ShiftProposal pending_{};
  gearshift::Deny lastDeny_=gearshift::Deny::Disabled;uint32_t epochs_[3]{},generation_=1,token_=0;
};
}
