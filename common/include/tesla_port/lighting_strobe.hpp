// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "lighting_preview.hpp"

namespace tesla_port {
struct LightingStrobeProposal {
  CanFrame frame{};
  uint32_t token=0, deadline=0;
  bool valid=false;
};

// Adapt the fixed upstream HS2 gesture and flash cadence. The wheel route is
// based on its VCLEFT_SWITCH MUX1 reference, whose physical semantics still
// need validation on the target vehicle.
class LightingStrobe {
 public:
  enum class Stop : uint8_t {None,Complete,Manual,Timeout,Conflict,TxFailed,Input,Invalidated};
  uint8_t state(uint32_t now)const{return !enabled_?0:running_?4:waiting_?3:fresh(now)&&(!wheel()||wheelObserved_)&&!pressed_?2:1;}
  uint8_t reason()const{return uint8_t(reason_);}
  uint16_t accepted()const{return accepted_;}
  void configure(const FeatureConfiguration& config,bool enabled,bool gesture,uint8_t duration=0) {
    config_=config;enabled_=enabled;gestureEnabled_=gesture;
    durationMs_=duration==1?5000:duration==2?10000:2800;
    invalidate();
  }
  void invalidate() {
    cancel(Stop::Invalidated);stock_={};gesture_={};assertSeen_=false;
    idleSeen_=pressed_=wheelObserved_=false;
  }
  bool authorized(const LightingPreviewContext& c) const {
    return enabled_&&(config_.preview&featureBit(Feature::Lighting))&&
      featureVehicleSelectionValid(config_)&&vehicleProfileBodyControlsSupported(config_.vehicle,config_.topology)&&
      !c.blinkerBusy&&!c.vehicle.summonPriority&&
      !(c.vehicle.apValid&&uint32_t(c.vehicle.now-c.vehicle.apAt)<=kStaleMs&&teslaApStateActivePure(c.vehicle.apState));
  }
  bool enabled() const {return enabled_;}
  bool active() const {return waiting_||running_;}
  uint32_t revocation() const {return revocation_;}
  void cancel(Stop reason=Stop::Manual) {
    if(active()||pending_.valid){++revocation_;reason_=reason;}
    waiting_=running_=false;pending_={};gesture_={};
  }
  bool start(const LightingPreviewContext& c) {
    check(c);
    if(active()||!authorized(c)||!fresh(c.vehicle.now)||pressed_||
       (wheel()&&!wheelObserved_))return false;
    arm(c.vehicle.now);
    return true;
  }
  void check(const LightingPreviewContext& c) {
    const uint32_t now=c.vehicle.now;
    if(!active())return;
    if(!authorized(c))cancel(Stop::Conflict);
    else if(uint32_t(now-started_)>=durationMs_)cancel(Stop::Complete);
    else if(!fresh(now))cancel(Stop::Timeout);
    else if(running_&&lastAttemptSeen_&&uint32_t(now-lastAccepted_)>300)cancel(Stop::TxFailed);
  }
  void observe(const CanFrame& f,const LightingPreviewContext& c) {
    check(c);
    if(!enabled_||!validFrame(f)||f.flags||!f.epoch||f.bus!=config_.buses[0]||
       uint32_t(c.vehicle.now-f.timestampMs)>100)return;
    if(wheel()) {
      if(f.id!=0x3c2||f.dlc!=8||vcleftMuxPure(f.data)!=1)return;
    } else if(f.id!=0x249||f.dlc!=4||leftStalkChecksumPure(f.data,f.data[1]&15)!=f.data[0])return;
    if(stock_.epoch&&f.epoch!=stock_.epoch)invalidate();

    const uint8_t direction=wheel()?((f.data[5]>>6)&3):lightingStalkDirPure(f.data);
    const bool pull=direction==(wheel()?2u:LIGHTING_249_HIGH_BEAM_PULL);
    const bool idle=wheel()?direction<=1:direction==LIGHTING_249_HIGH_BEAM_IDLE;
    const bool otherInput=wheel()?(vcleftLeftButtonPure(f.data)==2||vcleftRightButtonPure(f.data)==2):
      (f.data[2]&15)!=0;
    if(otherInput||(!idle&&!pull)){stock_={};pressed_=false;idleSeen_=false;cancel(Stop::Input);return;}
    if(idle) {
      stock_=f;idleSeen_=true;pressed_=false;
      if(waiting_&&authorized(c)){waiting_=false;arm(c.vehicle.now);}
      return;
    }
    // Idle RX frames refresh the original template even if their bytes are
    // identical to our release. A delayed reflected pull must not count as
    // another gesture or prematurely terminate the current train.
    if(assertSeen_&&uint32_t(f.timestampMs-lastAssert_)<=120)return;
    if(!idleSeen_||pressed_)return;
    pressed_=true;
    if(wheel())wheelObserved_=true;
    if(!authorized(c))return;
    if(active()){
      // A re-counted stalk echo may differ from the last release. Favor
      // stopping over prolonging a train when a new physical input is seen.
      cancel(Stop::Input);
      return;
    }
    if(gestureEnabled_&&lightingHsGestureFeedPure(gesture_,f.timestampMs,true,false,0)==LIGHTING_HS_ACTION_ARM&&fresh(c.vehicle.now)){
      waiting_=true;started_=c.vehicle.now;
    }
  }
  LightingStrobeProposal service(const LightingPreviewContext& c) {
    check(c);
    if(!running_||pending_.valid)return {};
    const uint32_t now=c.vehicle.now, age=uint32_t(now-started_);
    const uint32_t halfRemaining=LIGHTING_HS2_HOLD_MS-age%LIGHTING_HS2_HOLD_MS;
    const uint32_t durationRemaining=durationMs_-age;
    // Finish on an idle level when the selected duration ends within the
    // final lit half-cycle (e.g. the 10-second preset).
    const bool pull=(age/LIGHTING_HS2_HOLD_MS)%2==0&&durationRemaining>=halfRemaining;
    // A delayed core0 tick skips missed edges instead of sending a catch-up burst.
    if(lastAttemptSeen_&&lastLevel_==pull&&uint32_t(now-lastAttempt_)<20)return {};
    LightingStrobeProposal p;
    p.frame=stock_;p.frame.timestampMs=now;
    if(wheel()) {
      if(pull)p.frame.data[5]=uint8_t((p.frame.data[5]&LIGHTING_3C2_HIGH_BEAM_CLEAR_MASK)|LIGHTING_3C2_HIGH_BEAM_SET);
    } else {
      counter_=uint8_t((counter_+1)&15);
      p.frame.data[1]=uint8_t((p.frame.data[1]&0xc0)|(pull?LIGHTING_249_PULL_BIT:0)|counter_);
      p.frame.data[0]=leftStalkChecksumPure(p.frame.data,counter_);
    }
    const uint32_t remaining=halfRemaining<durationRemaining?halfRemaining:durationRemaining;
    if(remaining<=5)return {};
    p.deadline=now+(remaining<20?remaining:20);
    p.token=++token_;if(!p.token)p.token=++token_;p.valid=true;pending_=p;
    lastAttemptSeen_=true;lastAttempt_=now;lastLevel_=pull;
    return p;
  }
  bool reportResult(const LightingStrobeProposal& p,bool accepted,uint32_t now) {
    if(!pending_.valid||p.token!=pending_.token)return false;
    pending_={};
    if(!accepted){if(++failed_>=5)cancel(Stop::TxFailed);return true;}
    failed_=0;lastAccepted_=now;if(accepted_<UINT16_MAX)++accepted_;
    if(wheel()?((p.frame.data[5]>>6)&3)==2:lightingStalkDirPure(p.frame.data)==LIGHTING_249_HIGH_BEAM_PULL){
      assertSeen_=true;lastAssert_=now;
    }
    return true;
  }
 private:
  bool wheel() const {return config_.turnSignal==TURN_SIGNAL_STALKLESS;}
  bool fresh(uint32_t now) const {return stock_.epoch&&uint32_t(now-stock_.timestampMs)<=(wheel()?500u:300u);}
  void arm(uint32_t now) {
    running_=true;started_=lastAccepted_=now;failed_=0;accepted_=0;reason_=Stop::None;lastAttemptSeen_=false;counter_=stock_.data[1]&15;
  }
  FeatureConfiguration config_{};
  CanFrame stock_{};
  LightingHsTriplePullPure gesture_{};
  LightingStrobeProposal pending_{};
  uint32_t revocation_=0,token_=0,started_=0,lastAttempt_=0,lastAccepted_=0,lastAssert_=0,durationMs_=2800;
  uint8_t counter_=0,failed_=0;
  Stop reason_=Stop::None;
  uint16_t accepted_=0;
  bool enabled_=false,gestureEnabled_=false,waiting_=false,running_=false,idleSeen_=false,pressed_=false,
       wheelObserved_=false,assertSeen_=false,lastAttemptSeen_=false,lastLevel_=false;
};
}
