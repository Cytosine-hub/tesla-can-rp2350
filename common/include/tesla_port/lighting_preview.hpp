// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "frame_policy.hpp"
#include "auto_blinker_pure.h"
#include "lighting/lighting_reference_pure.h"

namespace tesla_port {
struct LightingPreviewOptions {FeatureConfiguration config{};bool beamRecovery=false;uint8_t brakeMode=0;};
struct LightingPreviewContext {
  FramePolicyContext vehicle{};
  bool gearValid=false,speedValid=false,blinkerBusy=false;
  uint8_t gear=0;int32_t speedKphX100=0;uint32_t gearAt=0,speedAt=0;
};
struct LightingProposal {CanFrame frame{};uint32_t token=0,generation=0;bool valid=false,stalk=false,brake=false;};
// Adapted from the two currently instantiated upstream lighting_runtime.h
// features: AP beam recovery and dynamic brake lamp. Retired UI bits are not
// turned into extra features. All feedback here is explicitly virtual.
class LightingPreview {
  struct Template {bool valid=false,sent=false;uint32_t at=0,sentAt=0;uint8_t data[8]{},last[8]{},counter=0;};
 public:
  bool configure(const LightingPreviewOptions& options){
    if(!featureConfigurationValid(options.config)||options.config.requested||
       (options.config.preview&~featureBit(Feature::Lighting))||options.brakeMode>2)return false;
    options_=options;invalidate();return true;
  }
  void invalidate(){stalk_={};body_={};run_={};train_={};dynamic_={};
    for(unsigned n=0;n<3;++n)epochs_[n]=0;
    for(unsigned n=0;n<2;++n){brake_[n]={};brakeSeen_[n]=false;brakeAt_[n]=0;}
    prevPush_=beam5_=beamD4_=0;beam6_=3;carPushAt_=beam5At_=beam6At_=0;
    lastStalk_=lastBody_=0;dynSent_=false;pending_={};++generation_;if(!generation_)++generation_;
  }
  void observe(const CanFrame& f,const LightingPreviewContext& c){
    if(!supported()||!validFrame(f)||f.flags||!f.epoch)return;
    const auto logical=featureLogicalBus(options_.config,f.bus);
    if(epochs_[f.bus]&&epochs_[f.bus]!=f.epoch)invalidate();
    epochs_[f.bus]=f.epoch;
    if(logical==1&&((f.id==0x145&&f.dlc==8)||(f.id==0x39d&&f.dlc==5))){
      const unsigned i=f.id==0x145?0:1;brake_[i]=i==0?lightingDecodeBrake145Pure(f.data,f.dlc):lightingDecodeBrake39DPure(f.data,f.dlc);
      brakeSeen_[i]=true;brakeAt_[i]=f.timestampMs;
    }
    if(logical!=0)return;
    if(f.id==0x3f5&&f.dlc>=5){beam5_=lightingHighBeamControlStatePure(f.data);beamD4_=f.data[4];beam5At_=f.timestampMs;}
    if(f.id==0x3f6&&f.dlc>=1){beam6_=lightingHighBeamLeftStatusPure(f.data);beam6At_=f.timestampMs;}
    const bool stalk=f.id==0x249&&f.dlc==4;if(!stalk&&!(f.id==0x3e9&&f.dlc==8))return;
    auto& t=stalk?stalk_:body_;
    const bool echo=t.sent&&uint32_t(f.timestampMs-t.sentAt)<(stalk?700u:200u)&&
        (stalk?((f.data[1]&0xf0)==(t.last[1]&0xf0)&&std::memcmp(f.data+2,t.last+2,2)==0):std::memcmp(f.data,t.last,6)==0);
    const bool crc=stalk?f.data[0]==leftStalkChecksumPure(f.data,f.data[1]&15):f.data[7]==teslaAdditiveChecksumPure(0x3e9,f.data);
    if(echo||!crc)return;
    t.valid=true;t.at=f.timestampMs;std::memcpy(t.data,f.data,f.dlc);
    if(!stalk||train_.left==0)t.counter=stalk?f.data[1]&15:f.data[6]>>4;
    if(stalk){const uint8_t push=(f.data[1]>>4)&3;
      lightingAp1RunStepPure(run_,beamAuthorized(c),push==2&&prevPush_!=2,!t.sent||uint32_t(f.timestampMs-t.sentAt)>=LIGHTING_AP1_TX_QUIET_MS,f.timestampMs);
      prevPush_=push;if(push==2)carPushAt_=f.timestampMs;
    }
  }
  LightingProposal service(const LightingPreviewContext& c,bool virtualTransport=false){
    const uint32_t now=c.vehicle.now;
    if(!enabled()||!supported()||!virtualTransport){run_={};train_={};dynamic_={};dynSent_=false;pending_={};return {};}
    if(pending_.valid){
      if(uint32_t(now-pending_.frame.timestampMs)<=100)return {};
      pending_={};
    }
    lightingAp1RunStepPure(run_,beamAuthorized(c),false,true,now);
    const bool beam=beamAuthorized(c)&&run_.running;
    LightingBrakeSignalPure a{},b{};if(brakeSeen_[0]&&uint32_t(now-brakeAt_[0])<=300)a=brake_[0];
    if(brakeSeen_[1]&&uint32_t(now-brakeAt_[1])<=300)b=brake_[1];
    const auto brake=lightingMergeBrakePure(a,b);
    const bool fresh=c.gearValid&&c.speedValid&&uint32_t(now-c.gearAt)<=500&&uint32_t(now-c.speedAt)<=500;
    lightingDynHighStepPure(dynamic_,fresh?options_.brakeMode:0,brake.brake,brake.hard,c.gear,fresh?c.speedKphX100:0);
    bool lampFresh=false,lit=false,cancel=false;
    lightingBeamReportPure(now,beam6At_,beam6_,beam5At_,beam5_,lampFresh,lit,cancel,beamD4_,beam5At_!=0);
    bool train=false;LightingAp1TopupEventPure event{};
    if(!beam)lightingAp1PushResetPure(train_);
    else if(lampFresh||train_.left)train=lightingAp1TopupDuePure(train_,beam,lampFresh,lit,carPushAt_&&uint32_t(now-carPushAt_)<120,carPushAt_,now,LIGHTING_TOPUP_PROFILE_RETRY,&event);
    LightingProposal p;p.frame.bus=options_.config.buses[0];p.frame.timestampMs=now;p.frame.epoch=epochs_[p.frame.bus];p.brake=dynamic_.requested;
    if(train&&!c.blinkerBusy&&stalk_.valid&&uint32_t(now-stalk_.at)<=200&&uint32_t(now-lastStalk_)>=10&&
       ((stalk_.data[1]>>4)&3)==0&&(stalk_.data[2]&15)==0){
      p.valid=p.stalk=true;p.frame.id=0x249;p.frame.dlc=4;std::memcpy(p.frame.data,stalk_.data,4);
      const uint8_t counter=(stalk_.counter+1)&15;p.frame.data[1]=uint8_t((p.frame.data[1]&0xc0)|0x20|counter);
      p.frame.data[0]=leftStalkChecksumPure(p.frame.data,counter);lastStalk_=now;
    }else if(body_.valid&&uint32_t(now-body_.at)<=1500&&uint32_t(now-lastBody_)>=20&&(beam||p.brake||dynSent_)){
      p.valid=true;p.frame.id=0x3e9;p.frame.dlc=8;std::memcpy(p.frame.data,body_.data,8);
      if(p.brake)lightingApplyDynamicBrakePure(p.frame.data,true);
      if(beam)lightingApplyApForcedHighBeamPure(p.frame.data,true,true);
      p.frame.data[6]=uint8_t((p.frame.data[6]&15)|(((body_.counter+1)&15)<<4));
      p.frame.data[7]=teslaAdditiveChecksumPure(0x3e9,p.frame.data);lastBody_=now;
    }
    if(p.valid){p.generation=generation_;p.token=++token_;if(!p.token)p.token=++token_;pending_=p;}return p;
  }
  bool reportVirtualResult(const LightingProposal& p,bool accepted,uint32_t now){
    if(!pending_.valid||p.generation!=generation_||p.token!=pending_.token)return false;
    const auto proposal=pending_;pending_={};
    if(accepted){auto& t=proposal.stalk?stalk_:body_;t.counter=proposal.stalk?proposal.frame.data[1]&15:proposal.frame.data[6]>>4;
      t.sent=true;t.sentAt=now;std::memcpy(t.last,proposal.frame.data,8);
      if(proposal.stalk)lightingAp1PushSentPure(train_);else dynSent_=proposal.brake;
    }return true;
  }
 private:
  bool enabled()const{return (options_.config.preview&featureBit(Feature::Lighting))!=0;}
  bool supported()const{return featureVehicleSelectionValid(options_.config)&&vehicleProfileBodyControlsSupported(options_.config.vehicle,options_.config.topology);}
  bool beamAuthorized(const LightingPreviewContext& c)const{return enabled()&&options_.beamRecovery&&options_.config.turnSignal==TURN_SIGNAL_STALK&&
      c.vehicle.apValid&&uint32_t(c.vehicle.now-c.vehicle.apAt)<=kStaleMs&&teslaApStateActivePure(c.vehicle.apState);}
  LightingPreviewOptions options_{};Template stalk_{},body_{};
  LightingAp1RunPure run_{};LightingAp1PushPure train_{};LightingDynHighPure dynamic_{};
  LightingBrakeSignalPure brake_[2]{};bool brakeSeen_[2]{},dynSent_=false;
  uint32_t epochs_[3]{},brakeAt_[2]{},carPushAt_=0,beam5At_=0,beam6At_=0,lastStalk_=0,lastBody_=0,generation_=1,token_=0;
  uint8_t prevPush_=0,beam5_=0,beamD4_=0,beam6_=3;LightingProposal pending_{};
};
}
