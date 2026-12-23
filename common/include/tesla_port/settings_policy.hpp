// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "frame_policy.hpp"
#include "pedal_map_session_pure.h"
#include "service_restore.hpp"

namespace tesla_port {
// Adapted from upstream vehicle_logic.h, service_settings.h and fsd_settings.h.
// Typed decisions only; no CAN transmitter is reachable from this class.
struct SettingsPolicyOptions {
  FeatureConfiguration config{};
  bool fsdValue=false, fsdSuspendAp=false;
  uint8_t apRegen=AP_DRIVE_REGEN_REDUCED_RAW;
  uint8_t serviceMode=0;
  bool serviceBurst=false;
};
constexpr uint32_t kSettingsPolicyMask=featureBit(Feature::PedalMap)|
    featureBit(Feature::ApDriveProfile)|featureBit(Feature::ServiceSettings)|featureBit(Feature::FsdSettings);
class SettingsPolicyComposer {
 public:
  uint32_t serviceMatched()const{return serviceMatched_;}
  uint32_t serviceProposed()const{return serviceProposed_;}
  bool configure(const SettingsPolicyOptions& options) {
    if(!featureConfigurationValid(options.config)||options.config.requested||
       (options.config.preview&~kSettingsPolicyMask)||options.serviceMode>3||!apDriveRegenRawSelectablePure(options.apRegen))return false;
    options_=options;invalidate();return true;
  }
  void invalidate(){pedalMapSessionClearPure(pedal_);stockSeen_=false;stockRaw_=0xff;stockAt_=0;gear_=-1;clearService();for(auto& epoch:epochs_)epoch=0;}
  bool serviceInput(const CanFrame& f,uint32_t now)const{
    const auto& c=options_.config;
    return featureVehicleSelectionValid(c)&&validFrame(f)&&!f.flags&&f.epoch&&uint32_t(now-f.timestampMs)<=100&&
      f.id==0x331&&f.dlc==6&&featureLogicalBus(c,f.bus)==(c.vehicle==VEHICLE_MODEL_YL?2:1);
  }
  bool serviceFresh(uint32_t now)const{return serviceSeen_&&uint32_t(now-serviceRaw_.timestampMs)<=2500;}
  bool serviceDue(uint32_t now)const{return serviceSeen_&&uint32_t(now-serviceTxAt_)>=100;}
  FramePolicyDecision service(const FramePolicyContext& c){
    FramePolicyDecision out;
    if(!options_.serviceBurst||!selected(Feature::ServiceSettings)||!serviceSeen_)return out;
    if(serviceBlocked(c)||uint32_t(c.now-serviceRaw_.timestampMs)>2500){clearService();return out;}
    if(uint32_t(c.now-serviceTxAt_)<100)return out;
    serviceTxAt_=c.now;out.frame=serviceRaw_;out.frame.timestampMs=c.now;
    out.frame.data[0]=serviceRestoreByte(out.frame.data[0],options_.serviceMode);
    out.changed=featureBit(Feature::ServiceSettings);++serviceProposed_;return out;
  }
  uint32_t serviceDeadline(uint32_t now)const{
    const uint32_t remaining=2500u-uint32_t(now-serviceRaw_.timestampMs);
    return now+(remaining<80?remaining:80);
  }
  bool requestPedal(uint8_t target,const FramePolicyContext& context) {
    if(!pedalMapRawSelectablePure(target))return false;
    if(target==PEDAL_MAP_RAW_STOCK){pedalMapSessionClearPure(pedal_);return true;}
    if(!selected(Feature::PedalMap)||!vehicleProfilePedalMapSupported(options_.config.vehicle,options_.config.topology)||
       !stockSeen_||uint32_t(context.now-stockAt_)>kStaleMs||!manual(context))return false;
    return pedalMapSessionSetTargetPure(pedal_,stockRaw_,target);
  }
  bool togglePedal(const FramePolicyContext& context){return requestPedal(pedalMapToggleTargetPure(pedal_,stockRaw_),context);}
  FramePolicyDecision evaluate(const CanFrame& source,const FramePolicyContext& context) {
    FramePolicyDecision out;const auto& c=options_.config;
    if(!featureVehicleSelectionValid(c)||!validFrame(source)||source.flags||!source.epoch||
       uint32_t(context.now-source.timestampMs)>100)return out;
    if(epochs_[source.bus]&&epochs_[source.bus]!=source.epoch)invalidate();
    epochs_[source.bus]=source.epoch;
    const uint8_t logical=featureLogicalBus(c,source.bus);
    const uint8_t vehicleBus=c.vehicle==VEHICLE_MODEL_YL?1:0;
    const uint8_t chassisBus=c.vehicle==VEHICLE_MODEL_YL?2:1;
    if(source.id==0x118&&source.dlc==8&&logical==(c.vehicle==VEHICLE_MODEL_YL?0:1)){
      const uint8_t raw=(source.data[2]>>5)&7;
      if(raw>=1&&raw<=4){const int next=raw==1?1:0;pedalMapSessionOnGearTransitionPure(pedal_,gear_,next);gear_=next;}
    }
    out.frame=source;auto* data=out.frame.data;
    if(source.id==0x334&&source.dlc==8&&logical==vehicleBus&&
       vehicleProfilePedalMapSupported(c.vehicle,c.topology)){
      if(data[7]!=teslaAdditiveChecksumPure(0x334,data))return {};
      stockSeen_=true;stockAt_=source.timestampMs;stockRaw_=(data[0]>>5)&3;
      pedalMapSessionObserveStockPure(pedal_,stockRaw_);
      const bool ap=selected(Feature::ApDriveProfile)&&fresh(context)&&context.apState>=3&&context.apState<=5;
      const bool pedal=selected(Feature::PedalMap)&&pedal_.active&&manual(context);
      if(ap&&(stockRaw_!=0||data[2]!=options_.apRegen)){
        data[0]&=0x9fu;data[2]=options_.apRegen;out.changed=featureBit(Feature::ApDriveProfile);
      }else if(!ap&&pedal&&stockRaw_!=pedal_.targetRaw){
        data[0]=uint8_t((data[0]&0x9fu)|(pedal_.targetRaw<<5));out.changed=featureBit(Feature::PedalMap);
      }
      if(out.changed){data[6]=uint8_t((data[6]&15u)|(((data[6]>>4)+1u)&15u)<<4);data[7]=teslaAdditiveChecksumPure(0x334,data);}
    }
    if(selected(Feature::ServiceSettings)&&logical==chassisBus&&source.id==0x331&&source.dlc==6){
      if(serviceBlocked(context)){clearService();return out;}
      const auto target=serviceRestoreByte(data[0],options_.serviceMode);
      const bool matched=data[0]==target;
      if(matched)++serviceMatched_;
      bool due=!matched;
      if(options_.serviceBurst){
        // The optional timer adds echoes. It must never throttle the normal
        // response to each stock frame, or delay it behind a timer tick.
        if(!serviceSeen_)serviceTxAt_=context.now;
        serviceRaw_=source;serviceSeen_=true;
      }
      if(due){
        ++serviceProposed_;
        data[0]=target;
        out.changed|=featureBit(Feature::ServiceSettings);
      }
    }
    if(selected(Feature::FsdSettings)&&logical==chassisBus&&source.id==0x3fd&&source.dlc==8&&
       (data[0]&7)==0&&(data[7]&0x80)&&(!options_.fsdSuspendAp||manual(context))){
      const uint8_t target=uint8_t((data[5]&0xbfu)|(options_.fsdValue?0x40u:0u));
      if(data[5]!=target){data[5]=target;out.changed|=featureBit(Feature::FsdSettings);}
    }
    return out;
  }
  const PedalMapSessionPure& pedalSession()const{return pedal_;}
 private:
  bool serviceBlocked(const FramePolicyContext& c)const{return c.summonPriority&&options_.config.vehicle!=VEHICLE_MODEL_YL;}
  void clearService(){serviceSeen_=false;serviceTxAt_=0;}
  CanFrame serviceRaw_{};uint32_t serviceTxAt_=0;bool serviceSeen_=false;
  bool selected(Feature f)const{return (options_.config.preview&featureBit(f))!=0;}
  static bool fresh(const FramePolicyContext& c){return c.apValid&&uint32_t(c.now-c.apAt)<=kStaleMs;}
  static bool manual(const FramePolicyContext& c){return fresh(c)&&!c.summonPriority&&dasStateManualPure(true,c.apState);}
  uint32_t serviceMatched_=0,serviceProposed_=0;
  SettingsPolicyOptions options_{};
  PedalMapSessionPure pedal_=pedalMapSessionInitialPure();
  uint32_t epochs_[3]{},stockAt_=0;uint8_t stockRaw_=0xff;int gear_=-1;bool stockSeen_=false;
};
}
