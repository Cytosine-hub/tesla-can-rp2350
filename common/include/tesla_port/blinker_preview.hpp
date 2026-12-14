// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "frame_policy.hpp"
#include "auto_blinker_pure.h"
namespace tesla_port {
struct BlinkerProposal {CanFrame frame{};uint32_t token=0,generation=0;uint8_t source=0;bool valid=false,release=false;};
// Portable adaptation of vehicle_logic.h's stock-synchronized and legacy
// pulse paths. Only verified stock templates can become proposals.
class BlinkerPreview {
 public:
  bool configure(const FeatureConfiguration& c,bool manual,uint8_t mode=255,bool confirmFree=false){
    if(!featureConfigurationValid(c)||(mode>1&&mode!=255))return false;
    config_=c;manual_=manual;mode_=mode==255?blinkerTxDefaultModePure(c.vehicle==VEHICLE_MODEL_YL):mode;confirmFree_=confirmFree;invalidate();return true;
  }
  void invalidate(){pending_={};pulse_=releaseOwed_=stockSeen_=lastSeen_=lastAttemptSeen_=false;request_={};for(auto& e:epochs_)e=0;++generation_;if(!generation_)++generation_;}
  bool request(uint8_t dir,uint8_t source,uint32_t token,uint32_t now){
    if(!featureVehicleSelectionValid(config_)||(dir!=1&&dir!=2)||source<1||source>3||
       (source==1?!(config_.preview&featureBit(Feature::AutoBlinker))||confirmFree_:!manual_)||
       (source==3&&config_.turnSignal!=TURN_SIGNAL_STALK))return false;
    if(source!=1){request_.pendingDir=0;request_.pendingSource=0;request_.requestedMs=0;pulse_=false;} // explicit user supersedes planner
    if(!blinkerTxArmPure(request_,dir,source,token,now))return false;
    if(mode_==BLINKER_TX_MODE_LEGACY_PURE){dir_=dir;source_=source;pulse_=true;startedAt_=now;request_.pendingDir=0;lastAttemptSeen_=false;}
    return true;
  }
  BlinkerProposal observe(const CanFrame& f,uint32_t now,bool routeOwned=true){
    if(!featureVehicleSelectionValid(config_)||!validFrame(f)||f.flags||!f.epoch||uint32_t(now-f.timestampMs)>100)return {};
    if(epochs_[f.bus]&&epochs_[f.bus]!=f.epoch)invalidate();
    epochs_[f.bus]=f.epoch;
    const uint8_t logical=featureLogicalBus(config_,f.bus),route=config_.vehicle==VEHICLE_MODEL_YL?1:0;
    if(logical!=route)return {};
    const bool stalkless=config_.turnSignal==TURN_SIGNAL_STALKLESS;
    if(stalkless?(f.id!=0x3c2||f.dlc!=8||vcleftMuxPure(f.data)!=1):(f.id!=0x249||f.dlc<4))return {};
    if(!stalkless&&leftStalkChecksumPure(f.data,f.data[1]&15)!=f.data[0])return {};
    if(lastSeen_&&uint32_t(now-last_.timestampMs)<=100&&f.id==last_.id&&f.dlc==last_.dlc&&!std::memcmp(f.data,last_.data,f.dlc))return {};
    const bool physical=stalkless?(vcleftLeftButtonPure(f.data)==2||vcleftRightButtonPure(f.data)==2):(f.data[2]&15)!=0;
    stock_=f;stockSeen_=true;
    if(physical||!routeOwned){pulse_=false;releaseOwed_=false;request_.pendingDir=0;pending_={};return {};}
    if(!pulse_)counter_=f.data[1]&15;
    if(pending_.valid&&uint32_t(now-pending_.frame.timestampMs)<=100)return {};
    pending_={};
    if(request_.pendingDir){const auto take=blinkerTxConsumeStockPure(request_,now,true,250);
      if(take.transmit){dir_=take.dir;source_=take.source;return proposal(f,now,stalkless?2:turn(),false);}}
    if(stalkless){
      if(pulse_){const auto age=uint32_t(now-startedAt_);if(age>=500){pulse_=false;if(!releaseOwed_)return {};}
        else return proposal(f,now,age<300?2:1,age>=300);}
      if(releaseOwed_)return proposal(f,now,1,true);
    }
    return {};
  }
  BlinkerProposal service(uint32_t now,bool routeOwned=true){
    if(request_.pendingDir&&uint32_t(now-request_.requestedMs)>250)request_.pendingDir=0;
    if(config_.turnSignal==TURN_SIGNAL_STALKLESS||!pulse_)return {};
    if(!routeOwned||uint32_t(now-startedAt_)>=350||!stockSeen_||uint32_t(now-stock_.timestampMs)>250){pulse_=false;return {};}
    if(pending_.valid&&uint32_t(now-pending_.frame.timestampMs)<=100)return {};
    pending_={};if(lastAttemptSeen_&&uint32_t(now-lastAttemptAt_)<20)return {};
    lastAttemptSeen_=true;lastAttemptAt_=now;return proposal(stock_,now,turn(),false);
  }
  bool reportResult(const BlinkerProposal& p,bool accepted,uint32_t now){
    if(!pending_.valid||p.token!=pending_.token||p.generation!=generation_)return false;
    if(accepted&&uint32_t(now-p.frame.timestampMs)<=100){last_=p.frame;lastSeen_=true;if(config_.turnSignal==TURN_SIGNAL_STALKLESS)releaseOwed_=!p.release;}
    pending_={};return true;
  }
  bool busy()const{return pulse_||request_.pendingDir||releaseOwed_;}
 private:
  uint8_t turn()const{return source_==3?blinkerApTurnPure(dir_):dir_==1?6:2;}
  BlinkerProposal proposal(const CanFrame& stock,uint32_t now,uint8_t value,bool release){
    BlinkerProposal p;p.valid=true;p.frame=stock;p.frame.timestampMs=now;p.source=source_;p.release=release;p.generation=generation_;p.token=++token_;if(!p.token)p.token=++token_;
    if(config_.turnSignal==TURN_SIGNAL_STALKLESS){if(dir_==1)vcleftSetLeftButtonPure(p.frame.data,value);else vcleftSetRightButtonPure(p.frame.data,value);}
    else{p.frame.dlc=4;counter_=uint8_t((counter_+1)&15);stalkFramePreparePure(stock.data,stock.dlc,counter_,value,p.frame.data);}
    pending_=p;return p;
  }
  FeatureConfiguration config_{};CanFrame stock_{},last_{};BlinkerProposal pending_{};BlinkerTxRequestStatePure request_{};
  uint32_t epochs_[3]{},generation_=1,token_=0,startedAt_=0,lastAttemptAt_=0;uint8_t mode_=0,dir_=0,source_=0,counter_=0;
  bool manual_=false,confirmFree_=false,pulse_=false,releaseOwed_=false,stockSeen_=false,lastSeen_=false,lastAttemptSeen_=false;
};
}
