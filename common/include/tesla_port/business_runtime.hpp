// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "business_model.hpp"
#include "business_action.hpp"
#include "feature_snapshot.hpp"
#include "feature_preview.hpp"
#include "settings_policy.hpp"
#include "service_wake.hpp"
#include "continuous_ap_preview.hpp"
#include "lighting_preview.hpp"
#include "lighting_strobe.hpp"
#include "r79_preview.hpp"
#include "preheat_preview.hpp"
#include "shift_preview.hpp"
#include "torque_preview.hpp"
#include "tlssc_preview.hpp"
#include "blinker_preview.hpp"
#include "input_preview.hpp"
#include "auxiliary_preview.hpp"
#include "advanced_model.hpp"
#include "deferred_sink.hpp"
#include "telemetry.hpp"

namespace tesla_port {
// Core0 business owner. Preview receives virtual acknowledgements; optional
// execution receives only asynchronous core1 driver admission results.
class BusinessRuntime {
 public:
  static constexpr bool kPhysicalSink=true;
  void bindExecution(DeferredSink::Submit submit,DeferredSink::Barrier barrier,void* owner,DeferredSink::Revoke revoke=nullptr){sink_.bind(submit,barrier,owner,revoke);}
  void execution(bool enabled,uint32_t now){sink_.enable(enabled);wake_.pause();invalidate(now);}
  bool execution()const{return sink_.enabled();}
  bool serviceEnabled()const{return selected(Feature::ServiceSettings);}
  bool wakeCacheReady(uint32_t now)const{return sink_.enabled()&&wake_.persistReady(now)&&!sink_.busy(11)&&!sink_.busy(13)&&!sink_.busy(14);}
  const ServiceRestoreCache& wakeCache()const{return wake_.cache();}
  void loadWakeCache(const ServiceRestoreCache& cache){wake_.load(cache);}
  void clearWakeCache(){wake_.clear();}
  void wakeCachePersistenceAttempted(uint32_t now){wake_.persistenceAttempted(now);}
  void wakeCachePersistenceResult(bool ok){wake_.persistenceResult(ok);}
  uint32_t serviceChanges()const{return serviceChanges_;}
  uint32_t serviceMatched()const{return settings_.serviceMatched();}
  uint32_t serviceProposed()const{return settings_.serviceProposed();}
  void startServiceMonitoring(){monitorService_=true;}
  // The global test switch controls every existing module through one sink.
  // Enabling/disabling it invalidates proposals and waits for fresh inputs.
  void synchronizeExecution(bool silent,bool held,uint32_t now){
    const bool enabled=!silent&&!held;
    if(execution()!=enabled)execution(enabled,now);
  }
  void executionResult(uint32_t token,uint32_t generation,bool ok,uint32_t now){sink_.complete(token,generation,ok,now);}
  bool configure(const BusinessSettings& next,uint32_t now,bool restoring=false){
    using F=BusinessField;
    if(!businessSettingsValid(next))return false;
    using A=AdvancedField;
    const auto config=[&](uint32_t mask){return next.configuration(mask);};
    FramePolicyOptions fp;fp.config=config(kFramePolicyMask);fp.alcBus=next[F::AlcBus];fp.alcOffHighway=next[F::AlcOffHighway];
    fp.ulcOffHighway=next[F::UlcOffHighway];fp.blindSpot=next[F::BlindSpot];fp.confirmFree=next[F::ConfirmFree];fp.confirmTiming=next[F::ConfirmTiming];
    fp.tsl9Sequence=next[F::Tsl9Sequence];fp.tsl9Window=next[F::Tsl9Window];fp.legacyTsl9Route=next[F::LegacyTsl9Route];
    fp.country=next[F::Country];fp.mapRegion=next[F::MapRegion];fp.visionBus=next[F::VisionBus];
    SettingsPolicyOptions sp;sp.config=config(kSettingsPolicyMask&~featureBit(Feature::FsdSettings));sp.apRegen=next[F::ApRegen];
    sp.serviceMode=advanced_.settings[A::ServiceRestoreMode];sp.serviceBurst=advanced_.settings[A::ServiceRestoreBurst];
    R79PreviewOptions rp;rp.config=config(featureBit(Feature::R79)|featureBit(Feature::Summon));rp.bit18=next[F::R79Bit18];
    rp.preserveBit47=next[F::R79Preserve47];rp.quietReinject=next[F::R79Quiet];rp.quietDelayMs=next[F::R79Delay];
    rp.apGate={bool(next[F::R79ApGate]),uint8_t(next[F::R79ApMode]),uint8_t(next[F::R79ApDelay]),bool(next[F::R79AllowManual])};
    LightingPreviewOptions lp;lp.config=config(featureBit(Feature::Lighting));lp.beamRecovery=next[F::LightingBeam];lp.brakeMode=next[F::LightingBrake];
    PreheatPreviewOptions pp;pp.config=config(featureBit(Feature::Preheat));pp.targetCx10=int16_t(next[F::PreheatTarget]);
    TorquePreviewOptions tp;tp.config=config(featureBit(Feature::NagTorque));tp.mode=TorqueMode(next[F::TorqueMode]);
    tp.burstMs=next[F::TorqueBurst];tp.pauseMs=next[F::TorquePause];tp.handsOnPercent=next[F::TorqueHo];
    tp.pauseAtZero=next[F::TorquePauseZero];tp.ignoreAp=next[F::TorqueIgnoreAp];tp.hStopBehavior=next[F::TorqueHStop];tp.seed=seed_;tp.h=advanced_.settings.modeH();tp.rawA=advanced_.settings[A::TorqueA];
    tp.rawB[0]=advanced_.settings[A::TorqueB0];tp.rawB[1]=advanced_.settings[A::TorqueB1];tp.rawB[2]=advanced_.settings[A::TorqueB2];tp.rawB[3]=advanced_.settings[A::TorqueB3];
    tp.stepMs=advanced_.settings[A::TorqueStepMs];tp.cMin=advanced_.settings[A::TorqueCMin];tp.cMax=advanced_.settings[A::TorqueCMax];tp.cStep=advanced_.settings[A::TorqueCStep];
    ShiftPreviewOptions gp;gp.config=config(featureBit(Feature::SmartShift));gp.shift.requireSeatbelt=next[F::ShiftBelt];
    gp.shift.requireSteering=next[F::ShiftSteering];gp.shift.steeringFallback=next[F::ShiftFallback];gp.shift.parkSteeringFallback=next[F::ShiftParkFallback];
    gp.shift.maxSpeedKph=next[F::ShiftSpeed];gp.shift.hardCutSpeedKph=next[F::ShiftHardSpeed];gp.shift.speedBus=next[F::ShiftSpeedBus];
    gp.shift.cooldownMs=next[F::ShiftCooldown];gp.shift.parkConfirmDeg=next[F::ShiftParkAngle];gp.shift.driveReverseConfirmDeg=next[F::ShiftDrAngle];
    gp.shift.obstacleConfirmDeg=next[F::ShiftObstacleAngle];gp.shift.obstacleThresholdCm=next[F::ShiftObstacleCm];gp.shift.protocol=gearshift::Protocol(next[F::ShiftProtocol]);
    TlsscPreviewOptions tl;tl.config=config(featureBit(Feature::Tlssc)|featureBit(Feature::FsdSettings));tl.blockNoa=next[F::TlsscBlockNoa];
    tl.highwayGate=next[F::TlsscHighway];tl.fsdValue=next[F::FsdValue];tl.fsdSuspendAp=next[F::FsdSuspendAp];
    // All input validation precedes publication; subordinate validation covers
    // the same closed ranges and model rules. An internal disagreement fails
    // closed instead of publishing a partly armed configuration.
    const bool ok=auto_.configure(config(featureBit(Feature::AutoBlinker)),next[F::BlinkerDelay],next[F::BlinkerStabilize],advanced_.settings[A::CancelSeconds])&&
      frame_.configure(fp)&&settings_.configure(sp)&&r79_.configure(rp)&&lighting_.configure(lp)&&preheat_.configure(pp,now)&&
      torque_.configure(tp,now)&&shift_.configure(gp)&&tlssc_.configure(tl)&&
      continuous_.configure(config(featureBit(Feature::ContinuousAp)),ContApMethod(next[F::ContinuousMethod]))&&
      blinker_.configure(config(featureBit(Feature::AutoBlinker)),advanced_.settings[A::ManualBlinker],advanced_.settings[A::BlinkerTxMode],next[F::ConfirmFree])&&
      input_.configure(next.configuration(),advanced_.settings)&&auxiliary_.configure(next.configuration(),advanced_.settings);
    if(!ok){state_.settings.disarm();clearContext();return false;}
    if(monitorService_&&serviceEnabled()!=bool(next[F::PreviewMask]&featureBit(Feature::ServiceSettings)))++serviceChanges_;
    strobe_.configure(lp.config,next[F::LightingStrobe],next[F::LightingStrobeGesture],next[F::LightingStrobeDuration]);
    wake_.configure(sp.config,advanced_.settings[A::ServiceRestoreWake],sp.serviceMode);
    state_.settings=next;if(!restoring)restoreEligible_=false;serviceLog_.release();clearContext();advance();return true;
  }
  bool configureAdvanced(const AdvancedSettings& next,uint32_t now){if(!advancedSettingsValid(next))return false;const auto old=advanced_.settings;advanced_.settings=next;if(configure(state_.settings,now))return true;advanced_.settings=old;return false;}
  bool restore(const BusinessSettings& business,const AdvancedSettings& advanced,uint32_t expected,uint32_t now){
    if(!restoreEligible_||business[BusinessField::PreviewMask]||advanced.armed()||state_.generation!=expected||state_.settings[BusinessField::Vehicle]||state_.settings[BusinessField::PreviewMask]||!businessSettingsValid(business)||!advancedSettingsValid(advanced))return false;
    auto b=business;auto a=advanced;b.disarm();a.disarm();advanced_.settings=a;const bool ok=configure(b,now,true);if(ok)restoreEligible_=false;return ok;
  }
  AdvancedState advancedSnapshot(uint32_t now)const{auto s=advanced_;s.generation=state_.generation;s.at=now;s.blinkerBusy=blinker_.busy();s.inputActive=input_.snapshot(now).active;s.windowPending=auxiliary_.windowPending();s.hPhase=torque_.hState().base.phase;s.hRaw=torque_.hState().base.outputRaw;s.wakeCache=wake_.cacheState();s.wakeWindow=wake_.windowOpen(now);s.wakeAttempts=wake_.attempts();s.wakeWriteFailed=wake_.writeFailed();s.strobeState=strobe_.state(now);s.strobeReason=strobe_.reason();s.strobeAccepted=strobe_.accepted();return s;}
  void setProposalObserver(void(*observer)(void*,const CanFrame&,uint32_t,uint8_t),void* owner){proposalObserver_=observer;proposalOwner_=owner;}
  void setCaptureAction(bool(*action)(void*,uint8_t,uint32_t),void* owner){captureAction_=action;captureOwner_=owner;}
  void clearStatistics(){sink_.clearStatistics();state_.observed=state_.decisions=0;for(auto& count:state_.counts)count=0;for(auto& count:advanced_.counts)count=0;}
  void setSeed(uint32_t seed){seed_=seed?seed:0x52345634u;}
  void invalidate(uint32_t now){
    serviceLog_.release();
    auto_.invalidate();frame_.invalidate();settings_.invalidate();r79_.invalidate();lighting_.invalidate();strobe_.invalidate();
    preheat_.invalidate(now);torque_.invalidate(now);shift_.invalidate();tlssc_.invalidate();continuous_.invalidate();blinker_.invalidate();input_.invalidate();auxiliary_.invalidate();clearContext();advance();
  }
  void observe(const CanFrame& f,uint32_t now){
    if(!validFrame(f)||!f.epoch||f.flags)return;
    if(epochs_[f.bus]&&epochs_[f.bus]!=f.epoch)invalidate(now);
    epochs_[f.bus]=f.epoch;++state_.observed;
    if(serviceLog_.recording()&&settings_.serviceInput(f,now))serviceLog_.observe(f,now);
    const auto c=state_.settings.configuration();
    const uint8_t logical=featureLogicalBus(c,f.bus);
    const uint8_t bodyInput=c.vehicle==VEHICLE_MODEL_YL?1:0;
    const bool turnInput=logical==bodyInput&&((f.id==0x249&&f.dlc==4&&leftStalkChecksumPure(f.data,f.data[1]&15)==f.data[0]&&(f.data[2]&15))||(c.turnSignal==TURN_SIGNAL_STALKLESS&&f.id==0x3c2&&f.dlc==8&&vcleftMuxPure(f.data)==1&&(vcleftLeftButtonPure(f.data)==2||vcleftRightButtonPure(f.data)==2)));
    const bool windowInput=advanced_.settings[AdvancedField::Window]&&logical==1&&f.id==0x3c2&&f.dlc==8&&driverWindowMux0Pure(f.data)&&!driverWindowPhysicalInputIdlePure(f.data);
    if(sink_.enabled()&&(turnInput||windowInput)){invalidate(now);epochs_[f.bus]=f.epoch;}
    telemetry_.observe(f,c);
    const uint8_t gearBus=c.vehicle==VEHICLE_MODEL_YL?0:1;
    if(f.id==0x118&&logical==gearBus&&featureVehicleSelectionValid(c)){gearValid_=f.dlc==8&&((f.data[2]>>5)&7)>=1&&((f.data[2]>>5)&7)<=4;gear_=(f.data[2]>>5)&7;gearAt_=f.timestampMs;}
    if(!c.preview&&!tlssc_.cleanupOwed()&&!advancedActive())return;
    const uint8_t apBus=gearBus;
    if(logical==apBus&&f.id==0x399){const auto d=dasStatus399DecodePure(f.data,f.dlc);apValid_=d.valid;apAt_=f.timestampMs;ap_=d.apState;}
    if(logical==apBus&&f.id==0x24a){requestSeen_=f.dlc==8;requestAt_=f.timestampMs;}
    const uint8_t party=c.vehicle==VEHICLE_MODEL_YL?0:2;
    if(logical==party&&f.id==0x257){speedValid_=nagDecodePartySpeedRawPure(f.data,f.dlc,speed_);speedAt_=f.timestampMs;}
    if(selected(Feature::AutoBlinker)||advanced_.settings[AdvancedField::DoorCancel])auto_.observe(f);
    const uint8_t body=c.vehicle==VEHICLE_MODEL_YL?1:0;
    if(logical==body&&f.id==0x102){const bool pressed=doorOpenButtonPressedPure(f.data,f.dlc);if(pressed&&!doorPressed_&&advanced_.settings[AdvancedField::DoorCancel]&&cancelNoa(now))++advanced_.counts[2];doorPressed_=pressed;}
    const bool owns=continuous_.status().state==ContApState::Idle&&shift_.engineState().state!=gearshift::ExecutionState::WaitConfirm;
    auto bp=blinker_.observe(f,now,owns);if(bp.valid){++advanced_.counts[0];emit(1,featureBit(Feature::AutoBlinker),bp.frame,now,[this,bp](bool ok,uint32_t at){blinker_.reportResult(bp,ok,at);});}
    input_.observe(f);
    const auto ax=auxiliary_.observe(f,now);if(ax.valid){++advanced_.counts[3];emit(2,featureBit(Feature::Lighting),ax.frame,now,[this,ax](bool ok,uint32_t at){auxiliary_.reportResult(ax,ok,at);});}
    // R79 state is also the permission producer for region previews. An OFF
    // R79 module can collect evidence but its authorization remains closed.
    r79_.observe(f);
    syncR79Revocation(now);
    auto ctx=context(now);const auto r=r79_.service(now,true);syncR79Revocation(now);
    if(r.valid){auto composed=compose(r.frame,ctx);emit(0,rMask()|composed.changed,composed.valid()?composed.frame:r.frame,now,[this,r](bool ok,uint32_t at){r79_.reportVirtualResult(r,ok,at);},r.deadline);}
    // An unrelated receive can coincide with a quiet-slot proposal. It must
    // still reach its own policy; only the same immediate MUX1 was composed.
    const bool sameMux1=r.valid&&!r.quiet&&f.id==0x3fd&&f.bus==r.frame.bus&&f.dlc==8&&(f.data[0]&7)==1;
    if(!sameMux1){const auto d=compose(f,ctx);if(d.valid())emit(10,d.changed,d.frame,now,[](bool,uint32_t){});}
    const bool wakeStock=sink_.enabled()&&wake_.observe(f,now,advanced_.settings[AdvancedField::ServiceRestoreMode]);
    const auto s=settings_.evaluate(f,ctx);
    if(s.valid()){
      const auto stockSequence=wakeStock?wake_.stockSequence():0;
      if(!sink_.busy(11))emit(11,s.changed,s.frame,now,[this,stockSequence](bool ok,uint32_t){wake_.echoResult(stockSequence,ok);});
    }
    const auto t=tlssc_.evaluate(f,ctx);if(t.valid){emit(3,t.features,t.frame,now,[this,t](bool ok,uint32_t at){tlssc_.reportVirtualResult(t,ok,at);});}
    if(selected(Feature::ContinuousAp))continuous_.observe(f);
    if(selected(Feature::Lighting)){
      if(strobe_.enabled()){strobe_.observe(f,strobeContext(now));syncStrobeRevocation(now);}
      lighting_.observe(f,lightingContext(now));
    }
    if(selected(Feature::Preheat))preheat_.observe(f);
    if(selected(Feature::SmartShift))shift_.observe(f);
    if(selected(Feature::NagTorque)){const auto q=torque_.evaluate(f,now);syncTorqueRevocation(now);if(q.valid){emit(4,featureBit(Feature::NagTorque),q.frame,now,[this,q](bool ok,uint32_t at){torque_.reportVirtualResult(q,ok,at);});}}
  }
  void service(uint32_t now){
    if(serviceLog_.allocated())serviceLog_.expire(now);
    if(strobe_.active()){strobe_.check(strobeContext(now));syncStrobeRevocation(now);}
    if(!state_.settings[BusinessField::PreviewMask]&&!advancedActive())return;
    if(wake_.enabled()&&currentGear(now)!=1&&currentGear(now)!=0xff)wake_.closeWindow();
    if(sink_.enabled()&&selected(Feature::ServiceSettings)&&!sink_.busy(11)){
      if(advanced_.settings[AdvancedField::ServiceRestoreBurst]&&!sink_.busy(13)&&!sink_.busy(14)&&settings_.serviceDue(now)){
        const auto s=settings_.service(context(now));
        if(s.valid()){const auto limit=settings_.serviceDeadline(now);const auto deadline=uint32_t(limit-now)>20?now+20:limit;
          emit(13,s.changed,s.frame,now,[](bool,uint32_t){},deadline);}
      }
      if(wake_.enabled()&&!sink_.busy(13)&&!sink_.busy(14)&&
         !(advanced_.settings[AdvancedField::ServiceRestoreBurst]&&settings_.serviceFresh(now))){
        const auto s=wake_.service(context(now),advanced_.settings[AdvancedField::ServiceRestoreMode]);
        if(s.valid())emit(14,s.changed,s.frame,now,[](bool,uint32_t){},wake_.deadline(now));
      }
    }
    if(selected(Feature::AutoBlinker)){const auto a=auto_.service(now);if(a.direction){lastDirection_=a.direction;lastAutoAt_=now;lastAutoToken_=a.token;
        CanFrame f;f.timestampMs=now;f.data[0]=a.direction;record(featureBit(Feature::AutoBlinker),f,now);(void)blinker_.request(a.direction,1,a.token,now);}}
    const auto rp=r79_.service(now,true);syncR79Revocation(now);if(rp.valid){auto d=compose(rp.frame,context(now));emit(0,rMask()|d.changed,d.valid()?d.frame:rp.frame,now,[this,rp](bool ok,uint32_t at){r79_.reportVirtualResult(rp,ok,at);},rp.deadline);}
    const bool shiftOwns=shift_.engineState().state==gearshift::ExecutionState::WaitConfirm;
    if(selected(Feature::ContinuousAp)){const auto p=continuous_.service(now,true,!shiftOwns);if(p.valid){emit(5,featureBit(Feature::ContinuousAp),p.frame,now,[this,p](bool ok,uint32_t at){continuous_.reportVirtualResult(p,ok,at);});}}
    const bool controlBusy=continuous_.status().releaseOwed||continuous_.status().state!=ContApState::Idle;
    if(selected(Feature::SmartShift)){const auto p=shift_.service(now,!controlBusy);if(p.valid){emit(6,featureBit(Feature::SmartShift),p.frame,now,[this,p](bool ok,uint32_t at){shift_.reportVirtualResult(p,ok,at);});}}
    const bool inputOwned=!controlBusy&&!shiftOwns;
    const auto blink=blinker_.service(now,inputOwned);if(blink.valid){++advanced_.counts[0];emit(1,featureBit(Feature::AutoBlinker),blink.frame,now,[this,blink](bool ok,uint32_t at){blinker_.reportResult(blink,ok,at);});}
    auto scroll=input_.service(now,inputOwned&&!blinker_.busy());if(scroll.valid){++advanced_.counts[1];emit(7,featureBit(Feature::NagTsl9),scroll.frame,now,[this,scroll](bool ok,uint32_t at){input_.reportResult(scroll,ok,at,random());});}
    scroll=input_.cleanup(now);if(scroll.valid){++advanced_.counts[9];emit(7,featureBit(Feature::NagTsl9),scroll.frame,now,[this,scroll](bool ok,uint32_t at){input_.reportResult(scroll,ok,at,0);});}
    const auto auxiliary=auxiliary_.service(now);if(auxiliary.valid){++advanced_.counts[4];emit(2,featureBit(Feature::ServiceSettings),auxiliary.frame,now,[this,auxiliary](bool ok,uint32_t at){auxiliary_.reportResult(auxiliary,ok,at);});}
    if(selected(Feature::Lighting)){
      if(strobe_.enabled()){
        const auto flash=strobe_.service(strobeContext(now));syncStrobeRevocation(now);
        if(flash.valid)emit(12,featureBit(Feature::Lighting),flash.frame,now,[this,flash](bool ok,uint32_t at){strobe_.reportResult(flash,ok,at);},flash.deadline);
      }
      const auto p=lighting_.service(lightingContext(now),true);if(p.valid){emit(8,featureBit(Feature::Lighting),p.frame,now,[this,p](bool ok,uint32_t at){lighting_.reportVirtualResult(p,ok,at);});}}
    if(selected(Feature::Preheat)){const auto p=preheat_.service(now,true);if(p.valid){emit(9,featureBit(Feature::Preheat),p.frame,now,[this,p](bool ok,uint32_t at){preheat_.reportVirtualResult(p,ok,at);});}}
  }
  bool pedal(uint8_t target,uint32_t now){return settings_.requestPedal(target,context(now));}
  bool cancelNoa(uint32_t now){
    if(!(selected(Feature::UlcSnooze)||selected(Feature::AutoBlinker)||advanced_.settings[AdvancedField::DoorCancel])||!apFresh(now)||ap_!=5||
       !requestSeen_||uint32_t(now-requestAt_)>2000||!vehicleProfileAdvancedEapSupported(state_.settings.configuration().vehicle,state_.settings.configuration().topology))return false;
    (void)auto_.cancelToggle(now);snoozeAt_=now;snoozePending_=true;return true;
  }
  bool action(uint8_t action,uint32_t now){
    using F=BusinessField;
    if(action==24){strobe_.cancel();syncStrobeRevocation(now);return true;}
    if(action==23)return strobe_.start(strobeContext(now));
    if(action==22){sink_.enable(false);auto b=state_.settings;b.disarm();auto a=advanced_.settings;a.disarm();advanced_.settings=a;return configure(b,now);}
    if(!featureVehicleSelectionValid(state_.settings.configuration()))return false;
    if(action>=3&&action<=7)return captureAction_&&captureAction_(captureOwner_,action,now);
    if(action==11||action==12||action==15||action==16){const bool ap=action>=15;const uint8_t dir=(action==11||action==16)?1:2;const bool ok=blinker_.request(dir,ap?3:2,++manualToken_,now);if(ok)++advanced_.counts[ap?8:7];return ok;}
    if(action==17)return auxiliary_.requestService(now);
    if(action==18)return auxiliary_.requestWindow(now);
    if(action>=19&&action<=21)return settings_.requestPedal(action==21?255:action-19,context(now));
    if(action==1)return cancelNoa(now);
    if(action==2)return settings_.togglePedal(context(now));
    if(action==10)return settings_.requestPedal(PEDAL_MAP_RAW_PERFORMANCE,context(now));
    auto next=state_.settings;
    const Feature feature=action==8?Feature::Tlssc:action==9?Feature::AutoBlinker:action==13?Feature::Preheat:Feature::FsdSettings;
    if(action!=8&&action!=9&&action!=13&&action!=14)return false;
    next[F::PreviewMask]^=featureBit(feature);
    return configure(next,now);
  }
  BusinessState snapshot(uint32_t now){
    auto s=state_;s.at=now;s.apFresh=apFresh(now);s.apState=s.apFresh?ap_:0xff;
    for(uint8_t n=0;n<uint8_t(Feature::Count);++n){const uint32_t bit=uint32_t(1)<<n;
      s.reasons[n]=uint8_t(!(s.settings[BusinessField::PreviewMask]&bit)?BusinessReason::Disabled:
          !supported(Feature(n))?BusinessReason::Unsupported:
          !s.apFresh&&apDependent(Feature(n))?BusinessReason::Stale:
          generationDecisions_[n]?BusinessReason::PreviewDecision:BusinessReason::Waiting);
    }
    if(selected(Feature::Preheat)&&!preheat_.status(now,true).enabled)s.reasons[uint8_t(Feature::Preheat)]=uint8_t(BusinessReason::Stopped);
    return s;
  }
  FeatureSnapshot legacySnapshot(uint32_t now)const{
    using F=BusinessField;FeatureSnapshot s;s.settings.config=state_.settings.configuration(featureBit(Feature::AutoBlinker));
    s.settings.delayMs=state_.settings[F::BlinkerDelay];s.settings.stabilizationSeconds=state_.settings[F::BlinkerStabilize];
    s.generation=state_.generation;s.observed=state_.observed;s.decisions=state_.counts[uint8_t(Feature::AutoBlinker)];
    s.lastDirection=lastDirection_;s.lastDecisionAt=lastAutoAt_;s.lastToken=lastAutoToken_;s.at=now;
    s.apFresh=auto_.apFresh(now);s.noaPhase=auto_.noaPhase(now);s.armed=auto_.plannerStatus().armed;return s;
  }
  Packet telemetry(unsigned page,uint32_t now,uint16_t sequence){const auto p=preheat_.status(now,true);const auto r=r79_.status(now);const uint32_t values[]={p.skip,p.autoOff,p.trip,p.bodyRx,uint32_t(p.heatWitness),r.priority,r.reason,uint32_t(r.authorized),r.deadlineSkips,uint32_t(continuous_.status().state),uint32_t(shift_.engineState().state),uint32_t(torque_.hState().base.phase),sink_.accepted(),sink_.rejected()};for(unsigned n=0;n<14;++n)telemetry_.set(31+n,values[n],now);return telemetry_.packet(page,now,state_.generation,sequence);}
  const BusinessSettings& configuration()const{return state_.settings;}
  const AdvancedSettings& advancedConfiguration()const{return advanced_.settings;}
  bool serviceLogCommand(uint32_t operation,uint32_t now){
    if(operation==0)serviceLog_.release();
    else if(operation==1){if(!featureVehicleSelectionValid(state_.settings.configuration()))return false;return serviceLog_.start(now);}
    else if(operation==2)serviceLog_.freeze();else return false;
    return true;
  }
  Packet serviceLogPage(uint32_t boot,uint32_t index,uint16_t sequence,uint32_t now){serviceLog_.expire(now);return serviceLog_.page(boot,index,sequence);}
  uint32_t generation()const{return state_.generation;}
  bool parseConfiguration(const Packet& p,BusinessSettings& out)const{
    return readBusinessConfiguration(p,state_,out);
  }
  uint8_t currentGear(uint32_t now)const{return gearValid_&&uint32_t(now-gearAt_)<=kStaleMs?gear_:0xff;}
 private:
  bool advancedActive()const{return advanced_.settings.armed();}
  uint32_t random(){seed_^=seed_<<13;seed_^=seed_>>17;seed_^=seed_<<5;return seed_;}
  bool selected(Feature f)const{return (state_.settings[BusinessField::PreviewMask]&featureBit(f))!=0;}
  bool apFresh(uint32_t now)const{return apValid_&&uint32_t(now-apAt_)<=kStaleMs;}
  bool supported(Feature f)const{
    const auto c=state_.settings.configuration();const auto v=c.vehicle,t=c.topology;
    switch(f){
      case Feature::AutoBlinker:return vehicleProfileAdvancedEapSupported(v,t);
      case Feature::NagTorque:return vehicleProfileNagTorqueSupported(v,t);
      case Feature::NagTsl9:return vehicleProfileNagTsl9Supported(v,t);
      case Feature::DriverMonitoring:return vehicleProfileDmsNagSupported(v,t);
      case Feature::IsaChime:return vehicleProfileIsaSuppressionSupported(v,t);
      case Feature::PedalMap:return vehicleProfilePedalMapSupported(v,t);
      case Feature::ApDriveProfile:return vehicleProfileApDriveProfileSupported(v,t);
      case Feature::Lighting:return vehicleProfileBodyControlsSupported(v,t);
      case Feature::Preheat:return vehicleProfilePreheatSupported(v,t);
      case Feature::S3xyBle:return false;
      default:return featureVehicleSelectionValid(c);
    }
  }
  static bool apDependent(Feature f){return f!=Feature::Preheat&&f!=Feature::SmartShift&&f!=Feature::ServiceSettings;}
  uint32_t rMask()const{return state_.settings[BusinessField::PreviewMask]&(featureBit(Feature::R79)|featureBit(Feature::Summon));}
  FramePolicyContext context(uint32_t now){const auto r=r79_.status(now);return {now,apAt_,now,ap_,apValid_,r.authorized,r.priority>=SUMMON_PRIORITY_READY};}
  LightingPreviewContext lightingContext(uint32_t now){LightingPreviewContext c;c.vehicle=context(now);c.gearValid=gearValid_;c.gear=gear_;c.gearAt=gearAt_;
    c.speedValid=speedValid_;c.speedKphX100=nagPartySpeedKphX100Pure(speed_);c.speedAt=speedAt_;
    c.blinkerBusy=auto_.plannerStatus().armed||continuous_.status().state!=ContApState::Idle;return c;}
  LightingPreviewContext strobeContext(uint32_t now){
    auto c=lightingContext(now);const auto input=input_.snapshot(now);
    c.blinkerBusy=c.blinkerBusy||blinker_.busy()||
      continuous_.status().releaseOwed||shift_.engineState().state==gearshift::ExecutionState::WaitConfirm||
      input.active||input.retryPending||input.cleanupPending||auxiliary_.windowPending();return c;}
  FramePolicyDecision compose(const CanFrame& f,const FramePolicyContext& c){
    auto out=frame_.evaluate(f,c);
    if(snoozePending_&&uint32_t(c.now-snoozeAt_)>500)snoozePending_=false;
    if(snoozePending_&&apFresh(c.now)&&ap_==5&&!c.summonPriority&&f.id==0x3fd&&f.dlc==8&&
       (f.data[0]&7)==1&&featureLogicalBus(state_.settings.configuration(),f.bus)==1&&uint32_t(c.now-f.timestampMs)<=100){
      if(!out.valid())out.frame=f;
      out.frame.data[4]|=0x10;out.changed|=featureBit(Feature::UlcSnooze);snoozePending_=false;
    }
    if(f.id==0x3f8&&f.dlc==8&&featureLogicalBus(state_.settings.configuration(),f.bus)==1&&advanced_.settings[AdvancedField::SummonHeartbeat]&&r79_.status(c.now).summonConfirmed){
      if(!out.valid())out.frame=f;
      out.frame.data[0]=uint8_t((out.frame.data[0]&0xf3)|(advanced_.settings[AdvancedField::HeartbeatValue]<<2));out.changed|=featureBit(Feature::Summon);++advanced_.counts[5];
    }
    return out;
  }
  template<class F> void emit(uint8_t kind,uint32_t mask,const CanFrame& f,uint32_t now,const F& callback){
    emit(kind,mask,f,now,callback,now+80u);
  }
  // Isolate the copied completion from observe/service stack frames. The
  // deferred slot must still own its frame and callback after this returns.
  template<class F> [[gnu::noinline]] void emit(uint8_t kind,uint32_t mask,const CanFrame& f,uint32_t now,const F& callback,uint32_t deadline){
    sink_.send(kind,f,now,[this,mask,f,callback](bool ok,uint32_t at){if(ok)record(mask,f,at);else if(proposalObserver_)proposalObserver_(proposalOwner_,f,at,3);callback(ok,at);},deadline);
  }
  void record(uint32_t mask,const CanFrame& f,uint32_t now){
    if(!mask||!validFrame(f))return;
    if(proposalObserver_)proposalObserver_(proposalOwner_,f,now,sink_.enabled()&&f.id?4:2);
    ++state_.decisions;state_.lastFeatures=mask;state_.lastAt=now;state_.last=f;
    for(uint8_t n=0;n<uint8_t(Feature::Count);++n)if(mask&(uint32_t(1)<<n)){++state_.counts[n];generationDecisions_[n]=true;}
  }
  void syncTorqueRevocation(uint32_t now){const auto value=torque_.revocation();if(value!=torqueRevocation_){torqueRevocation_=value;sink_.revoke(1u<<4,now);}}
  void syncR79Revocation(uint32_t now){const auto value=r79_.revocation();if(value!=r79Revocation_){r79Revocation_=value;sink_.revoke((1u<<0)|(1u<<10),now);}}
  void syncStrobeRevocation(uint32_t now){const auto value=strobe_.revocation();if(value!=strobeRevocation_){strobeRevocation_=value;sink_.revoke(1u<<12,now);}}
  uint32_t r79Revocation_=0,torqueRevocation_=0,strobeRevocation_=0;
  void advance(){++state_.generation;if(!state_.generation)++state_.generation;sink_.generation(state_.generation);}
  void clearContext(){telemetry_.reset();doorPressed_=false;snoozePending_=false;apValid_=gearValid_=speedValid_=requestSeen_=false;ap_=0xff;gear_=0;speed_=0;apAt_=gearAt_=speedAt_=requestAt_=0;
    for(auto& e:epochs_)e=0;
    for(auto& d:generationDecisions_)d=false;
    lastDirection_=0;lastAutoAt_=lastAutoToken_=0;state_.lastFeatures=state_.lastAt=0;state_.last={};}
  void(*proposalObserver_)(void*,const CanFrame&,uint32_t,uint8_t)=nullptr;void* proposalOwner_=nullptr;
  bool(*captureAction_)(void*,uint8_t,uint32_t)=nullptr;void* captureOwner_=nullptr;uint32_t manualToken_=0;bool doorPressed_=false;
  DeferredSink sink_;Telemetry telemetry_;
  ServiceRestoreLog serviceLog_;
  uint32_t serviceChanges_=0;bool monitorService_=false;
  bool restoreEligible_=true;
  AdvancedState advanced_{};BlinkerPreview blinker_{};InputPreview input_{};AuxiliaryPreview auxiliary_{};
  BusinessState state_{};AutoBlinkerPreview auto_{};FramePolicyComposer frame_{};SettingsPolicyComposer settings_{};ServiceWakeReplay wake_{};
  R79Preview r79_{};LightingPreview lighting_{};LightingStrobe strobe_{};PreheatPreview preheat_{};TorquePreview torque_{};ShiftPreview shift_{};TlsscPreview tlssc_{};ContinuousApPreview continuous_{};
  uint32_t seed_=0x52345634u,epochs_[3]{},apAt_=0,gearAt_=0,speedAt_=0,requestAt_=0,lastAutoAt_=0,lastAutoToken_=0;
  uint32_t snoozeAt_=0;bool snoozePending_=false,generationDecisions_[uint8_t(Feature::Count)]{};
  bool apValid_=false,gearValid_=false,speedValid_=false,requestSeen_=false;uint8_t ap_=0xff,gear_=0,lastDirection_=0;uint16_t speed_=0;
};
}
