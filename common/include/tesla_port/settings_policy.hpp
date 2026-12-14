// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "frame_policy.hpp"
#include "pedal_map_session_pure.h"

namespace tesla_port {
// Adapted from upstream vehicle_logic.h, service_settings.h and fsd_settings.h.
// Typed decisions only; no CAN transmitter is reachable from this class.
struct SettingsPolicyOptions {
  FeatureConfiguration config{};
  bool fsdValue=false, fsdSuspendAp=false;
  uint8_t apRegen=AP_DRIVE_REGEN_REDUCED_RAW;
};
constexpr uint32_t kSettingsPolicyMask=featureBit(Feature::PedalMap)|
    featureBit(Feature::ApDriveProfile)|featureBit(Feature::ServiceSettings)|featureBit(Feature::FsdSettings);
class SettingsPolicyComposer {
 public:
  uint32_t serviceMatched()const{return serviceMatched_;}
  uint32_t serviceProposed()const{return serviceProposed_;}
  bool configure(const SettingsPolicyOptions& options) {
    if(!featureConfigurationValid(options.config)||options.config.requested||
       (options.config.preview&~kSettingsPolicyMask)||!apDriveRegenRawSelectablePure(options.apRegen))return false;
    options_=options;invalidate();return true;
  }
  void invalidate(){pedalMapSessionClearPure(pedal_);stockSeen_=false;stockRaw_=0xff;stockAt_=0;gear_=-1;for(auto& epoch:epochs_)epoch=0;}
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
      if((data[0]&0x3fu)==0x1bu)++serviceMatched_;
      else{
        ++serviceProposed_;
        data[0]=uint8_t((data[0]&0xc0u)|0x1bu);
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
  bool selected(Feature f)const{return (options_.config.preview&featureBit(f))!=0;}
  static bool fresh(const FramePolicyContext& c){return c.apValid&&uint32_t(c.now-c.apAt)<=kStaleMs;}
  static bool manual(const FramePolicyContext& c){return fresh(c)&&!c.summonPriority&&dasStateManualPure(true,c.apState);}
  uint32_t serviceMatched_=0,serviceProposed_=0;
  SettingsPolicyOptions options_{};
  PedalMapSessionPure pedal_=pedalMapSessionInitialPure();
  uint32_t epochs_[3]{},stockAt_=0;uint8_t stockRaw_=0xff;int gear_=-1;bool stockSeen_=false;
};
}
