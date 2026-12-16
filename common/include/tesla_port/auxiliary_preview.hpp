// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "advanced_settings.hpp"
#include "frame_policy.hpp"
#include "driver_window_lab_pure.h"
namespace tesla_port {
struct AuxiliaryProposal {CanFrame frame{};uint32_t token=0,generation=0;bool valid=false,window=false;};
class AuxiliaryPreview {
 public:
  bool configure(const FeatureConfiguration& c,const AdvancedSettings& a){if(!featureConfigurationValid(c)||!advancedSettingsValid(a))return false;config_=c;advanced_=a;invalidate();return true;}
  void invalidate(){stockSeen_=gearValid_=false;state_={};pending_={};servicePending_=false;lastSeen_=false;for(auto& e:epochs_)e=0;++generation_;if(!generation_)++generation_;}
  AuxiliaryProposal observe(const CanFrame& f,uint32_t now){
    if(!validFrame(f)||f.flags||!f.epoch||!featureVehicleSelectionValid(config_))return {};
    if(epochs_[f.bus]&&epochs_[f.bus]!=f.epoch)invalidate();
    epochs_[f.bus]=f.epoch;
    const uint8_t logical=featureLogicalBus(config_,f.bus),gearBus=config_.vehicle==VEHICLE_MODEL_YL?0:1;
    if(logical==gearBus&&f.id==0x118){gear_=(f.data[2]>>5)&7;gearValid_=f.dlc==8&&gear_>=1&&gear_<=4;gearAt_=f.timestampMs;}
    if(logical!=1||f.id!=0x3c2||f.dlc!=8||!driverWindowMux0Pure(f.data)||uint32_t(now-f.timestampMs)>250)return {};
    if(lastSeen_&&uint32_t(now-last_.timestampMs)<=100&&!std::memcmp(f.data,last_.data,8))return {};
    if(!driverWindowPhysicalInputIdlePure(f.data)){driverWindowLabResetPure(state_);pending_={};return {};}
    if(pending_.valid){if(uint32_t(now-pending_.frame.timestampMs)<=100)return {};driverWindowLabResetPure(state_);pending_={};}
    const auto result=driverWindowLabConsumeStockPure(state_,now,f.epoch,context(now),f.data,8);stock_=f;stockSeen_=true;
    if(!result.transmit)return {};
    AuxiliaryProposal p;p.valid=p.window=true;p.frame=f;p.frame.timestampMs=now;std::memcpy(p.frame.data,result.data,8);return publish(p);
  }
  bool requestWindow(uint32_t now){return driverWindowLabArmPure(state_,now,stock_.epoch,context(now))==DRIVER_WINDOW_ARM_OK;}
  bool requestService(uint32_t now){
    if(!(config_.preview&featureBit(Feature::ServiceSettings))||!gearValid_||uint32_t(now-gearAt_)>kStaleMs||gear_!=1||servicePending_)return false;
    servicePending_=true;serviceAt_=now;return true;
  }
  AuxiliaryProposal service(uint32_t now){
    if(state_.pending)(void)driverWindowLabConsumeStockPure(state_,now,stock_.epoch,context(now),nullptr,0);
    if(pending_.valid||!servicePending_)return {};
    servicePending_=false;if(uint32_t(now-serviceAt_)>100)return {};
    AuxiliaryProposal p;p.valid=true;p.frame.id=0x339;p.frame.dlc=8;p.frame.bus=config_.buses[config_.vehicle==VEHICLE_MODEL_YL?1:0];p.frame.epoch=epochs_[p.frame.bus];p.frame.timestampMs=now;p.frame.data[5]=0x80;return publish(p);
  }
  bool reportResult(const AuxiliaryProposal& p,bool accepted,uint32_t now){if(!pending_.valid||p.token!=pending_.token||p.generation!=generation_)return false;
    if(!accepted&&p.window)driverWindowLabResetPure(state_);
    if(accepted){last_=p.frame;last_.timestampMs=now;lastSeen_=true;}pending_={};return true;}
  bool windowPending()const{return state_.pending;}
 private:
  DriverWindowArmContextPure context(uint32_t now)const{return {bool(advanced_[AdvancedField::Window]),driverWindowLabProfileSupportedPure(config_.vehicle,config_.topology),gearValid_&&uint32_t(now-gearAt_)<=kStaleMs,gear_==1,stockSeen_,stockSeen_?uint32_t(now-stock_.timestampMs):0xffffffffu,stockSeen_&&driverWindowPhysicalInputIdlePure(stock_.data),true,generation_};}
  AuxiliaryProposal publish(AuxiliaryProposal p){p.generation=generation_;p.token=++token_;if(!p.token)p.token=++token_;pending_=p;return p;}
  FeatureConfiguration config_{};AdvancedSettings advanced_{};DriverWindowLabStatePure state_{};CanFrame stock_{},last_{};AuxiliaryProposal pending_{};
  uint32_t epochs_[3]{},generation_=1,token_=0,gearAt_=0,serviceAt_=0;uint8_t gear_=0;bool stockSeen_=false,gearValid_=false,lastSeen_=false,servicePending_=false;
};
}
