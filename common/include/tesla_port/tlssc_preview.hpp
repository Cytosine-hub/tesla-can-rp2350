// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "frame_policy.hpp"

namespace tesla_port {
struct TlsscPreviewOptions {
  FeatureConfiguration config{};
  bool blockNoa=false,highwayGate=false,fsdValue=false,fsdSuspendAp=false;
};
struct TlsscProposal {CanFrame frame{};uint32_t token=0,generation=0,features=0;bool valid=false,clear=false,inject=false;};
// Adapted from injectTLSSC/fsdSettingsPatch and p4can_core_state.h's two-sample
// highway hysteresis. Only one composed MUX0 proposal can be outstanding.
class TlsscPreview {
 public:
  bool configure(const TlsscPreviewOptions& options){
    if(!featureConfigurationValid(options.config)||options.config.requested||
       (options.config.preview&~(featureBit(Feature::Tlssc)|featureBit(Feature::FsdSettings))))return false;
    const auto& a=options_.config;const auto& b=options.config;
    bool same=a.vehicle==b.vehicle&&a.topology==b.topology;
    for(unsigned n=0;n<3;++n)same&=a.buses[n]==b.buses[n];
    options_=options;
    if(!same)invalidate();else{pending_={};++generation_;if(!generation_)++generation_;}
    // Same-bus OFF retains the virtual cleanup obligation; it is not a reset.
    return true;
  }
  void invalidate(){injected_=false;pending_={};positive_=negative_=0;highway_=roadValid_=false;roadAt_=0;
    for(auto& e:epochs_)e=0;
    ++generation_;if(!generation_)++generation_;}
  TlsscProposal evaluate(const CanFrame& f,const FramePolicyContext& c){
    if(!featureVehicleSelectionValid(options_.config)||!validFrame(f)||f.flags||!f.epoch||uint32_t(c.now-f.timestampMs)>100)return {};
    if(epochs_[f.bus]&&epochs_[f.bus]!=f.epoch)invalidate();
    epochs_[f.bus]=f.epoch;
    const auto& cfg=options_.config;const uint8_t logical=featureLogicalBus(cfg,f.bus);
    if(logical==1&&f.id==0x238){
      if(f.dlc>=5){roadValid_=bool(f.data[3]&0x10);roadAt_=f.timestampMs;
        if(!roadValid_){positive_=negative_=0;highway_=false;}
        else if(f.data[4]&0x20){negative_=0;if(positive_<2)++positive_;if(positive_>=2)highway_=true;}
        else {positive_=0;if(negative_<2)++negative_;if(negative_>=2)highway_=false;}
      }return {};
    }
    if(f.id!=0x3fd||f.dlc!=8||(f.data[0]&7)!=0)return {};
    const bool fresh=c.apValid&&uint32_t(c.now-c.apAt)<=kStaleMs;
    const bool active=fresh&&teslaApStateActivePure(c.apState);
    const bool highwayBlocked=options_.highwayGate&&roadValid_&&uint32_t(c.now-roadAt_)<=2000&&highway_;
    const bool desired=(cfg.preview&featureBit(Feature::Tlssc))&&active&&!highwayBlocked&&!(options_.blockNoa&&c.apState==5);
    if(pending_.valid){
      if(pending_.inject&&!desired){pending_={};++generation_;if(!generation_)++generation_;}
      else if(uint32_t(c.now-pending_.frame.timestampMs)<=100)return {};
      else pending_={};
    }
    TlsscProposal p;p.frame=f;p.frame.timestampMs=c.now;
    if(logical==1){
      if(!desired&&injected_){p.clear=true;p.frame.data[4]&=0x3f;p.features|=featureBit(Feature::Tlssc);}
      else if(desired&&(p.frame.data[4]&0xc0)!=0xc0){p.inject=true;p.frame.data[4]|=0xc0;p.features|=featureBit(Feature::Tlssc);}
    }
    const uint8_t chassis=cfg.vehicle==VEHICLE_MODEL_YL?2:1;
    if(logical==chassis&&(cfg.preview&featureBit(Feature::FsdSettings))&&(f.data[7]&0x80)&&
       (!options_.fsdSuspendAp||(fresh&&dasStateManualPure(true,c.apState)))){
      const uint8_t target=uint8_t((p.frame.data[5]&0xbf)|(options_.fsdValue?0x40:0));
      if(p.frame.data[5]!=target){p.frame.data[5]=target;p.features|=featureBit(Feature::FsdSettings);}
    }
    if(!p.features)return {};
    p.valid=true;p.generation=generation_;p.token=++token_;if(!p.token)p.token=++token_;pending_=p;return p;
  }
  bool reportVirtualResult(const TlsscProposal& p,bool accepted,uint32_t now){
    if(!pending_.valid||p.generation!=generation_||p.token!=pending_.token)return false;
    if(accepted&&uint32_t(now-pending_.frame.timestampMs)<=100){if(pending_.clear)injected_=false;else if(pending_.inject)injected_=true;}
    pending_={};return true;
  }
  bool cleanupOwed()const{return injected_;}
 private:
  TlsscPreviewOptions options_{};uint32_t epochs_[3]{},generation_=1,token_=0,roadAt_=0;
  uint8_t positive_=0,negative_=0;bool injected_=false,highway_=false,roadValid_=false;TlsscProposal pending_{};
};
}
