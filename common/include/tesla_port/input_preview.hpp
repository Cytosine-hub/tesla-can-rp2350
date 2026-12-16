// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "advanced_settings.hpp"
#include "frame_policy.hpp"
#include "tsl9_input_scheduler_pure.h"
namespace tesla_port {
struct InputProposal {CanFrame frame{};Tsl9InputCommandPure command{};uint32_t generation=0,token=0;bool valid=false;};
class InputPreview {
 public:
  bool configure(const FeatureConfiguration& config,const AdvancedSettings& advanced){if(!featureConfigurationValid(config)||!advancedSettingsValid(advanced))return false;config_=config;advanced_=advanced;invalidate();return true;}
  void invalidate(){scheduler_={};pending_={};stockSeen_=apValid_=lastSeen_=false;cleanup_={};hands_=0xff;for(auto& e:epochs_)e=0;++generation_;if(!generation_)++generation_;}
  void observe(const CanFrame& f){
    if(!featureVehicleSelectionValid(config_)||!validFrame(f)||f.flags||!f.epoch)return;
    if(epochs_[f.bus]&&epochs_[f.bus]!=f.epoch)invalidate();
    epochs_[f.bus]=f.epoch;
    const auto logical=featureLogicalBus(config_,f.bus);const uint8_t ap=config_.vehicle==VEHICLE_MODEL_YL?0:1;
    if(logical==ap&&f.id==0x399){const auto d=dasStatus399DecodePure(f.data,f.dlc);apValid_=d.valid;apAt_=f.timestampMs;ap_=d.apState;hands_=d.handsOnState;}
    const uint8_t route=vehicleProfileTsl9InputOnBodyCanA(config_.vehicle,config_.topology)?0:1;
    if(logical==route&&f.id==0x3c2&&f.dlc==8&&tsl9InputMuxPure(f.data)==1){
      if(lastSeen_&&uint32_t(f.timestampMs-last_.timestampMs)<=100&&!std::memcmp(f.data,last_.data,8))return;
      stock_=f;stockSeen_=true;scheduler_.observeManualTicks(tsl9InputDecodeSignedSixBitPure(f.data[2]),tsl9InputDecodeSignedSixBitPure(f.data[3]),f.timestampMs);
    }
  }
  InputProposal service(uint32_t now,bool routeOwned=true){
    using F=AdvancedField;
    if(pending_.valid)return {};
    const bool torque=(config_.preview&featureBit(Feature::NagTorque))&&advanced_[F::TorqueRightScroll];
    const bool tsl9=(config_.preview&featureBit(Feature::NagTsl9))&&advanced_[F::InputEnabled];
    Tsl9InputInputsPure in{};in.nowMs=now;in.enabled=(torque||tsl9)&&apValid_&&uint32_t(now-apAt_)<=kStaleMs&&teslaApStateActivePure(ap_)&&vehicleProfileTsl9InputSupported(config_.vehicle,config_.topology);
    in.warningActive=in.enabled&&(torque?modeHVisualWarningActivePure(hands_):tsl9InputWarningStatePure(hands_));
    in.txAllowed=routeOwned;in.mode=torque?1:advanced_[F::InputMode];in.templateFresh=stockSeen_&&uint32_t(now-stock_.timestampMs)<=tsl9InputTemplateMaxAgeMsPure(in.mode);
    in.periodicIntervalSeconds=torque?advanced_[F::TorqueInterval]:advanced_[F::RightPeriodic]&&in.mode==1?advanced_[F::Tsl9Interval]:0;
    in.sequencePattern=torque?advanced_[F::ScrollPattern]:0;in.warningEdgeOnly=torque;
    const auto command=scheduler_.service(in);if(command.kind==TSL9_INPUT_COMMAND_NONE_PURE)return {};
    if(!in.templateFresh){scheduler_.onCommandResult(command,false,now,0);return {};}
    return proposal(command,now);
  }
  bool reportResult(const InputProposal& p,bool accepted,uint32_t now,uint32_t random=0){
    if(!pending_.valid||p.generation!=generation_||p.token!=pending_.token)return false;
    if(accepted){last_=p.frame;lastSeen_=true;}
    cleanup_=scheduler_.onCommandResult(p.command,accepted,now,random);pending_={};return true;
  }
  InputProposal cleanup(uint32_t now){if(cleanup_.kind==TSL9_INPUT_COMMAND_NONE_PURE||pending_.valid)return {};auto c=cleanup_;cleanup_={};if(!stockSeen_||uint32_t(now-stock_.timestampMs)>250){scheduler_.onCommandResult(c,false,now,0);return {};}return proposal(c,now);}
  Tsl9InputSnapshotPure snapshot(uint32_t now)const{return scheduler_.snapshot(now);}
 private:
  InputProposal proposal(const Tsl9InputCommandPure& c,uint32_t now){InputProposal p;p.valid=true;p.frame=stock_;p.frame.timestampMs=now;p.command=c;p.generation=generation_;p.token=++token_;if(!p.token)p.token=++token_;tsl9InputApplyCommandPure(c,p.frame.data);pending_=p;return p;}
  FeatureConfiguration config_{};AdvancedSettings advanced_{};Tsl9InputSchedulerPure scheduler_{};CanFrame stock_{},last_{};InputProposal pending_{};Tsl9InputCommandPure cleanup_{};
  uint32_t epochs_[3]{},apAt_=0,generation_=1,token_=0;uint8_t ap_=0xff,hands_=0xff;bool stockSeen_=false,apValid_=false,lastSeen_=false;
};
}
