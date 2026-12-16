// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "model.hpp"
#include "continuous_ap_fsm_pure.h"

namespace tesla_port {
struct ContinuousApProposal {ContApCommand command{};CanFrame frame{};bool valid=false;};
// Portable RX ownership and template adapter around the unchanged upstream
// state machine. Virtual feedback must be supplied explicitly by replay tests;
// this adapter neither transmits nor treats a preview as successful CAN TX.
class ContinuousApPreview {
 public:
  bool configure(const FeatureConfiguration& config,ContApMethod method=ContApMethod::Unset) {
    const bool enabled=(config.preview&featureBit(Feature::ContinuousAp))!=0;
    if(!featureConfigurationValid(config)||config.requested||
       (config.preview&~featureBit(Feature::ContinuousAp))||uint8_t(method)>3||
       (enabled&&!vehicleProfileContinuousApMethodSupported(config.vehicle,config.topology,uint8_t(method))))return false;
    config_=config;method_=method;invalidate();return true;
  }
  void invalidate() {
    ++generation_;if(!generation_)++generation_;
    fsm_.reset(generation_);inputs_={};stock_={};brakeIbst_={};brakeA_={};brakeB_={};
    virtualTransport_=ownership_=false;
    for(auto& epoch:epochs_)epoch=0;
  }
  void observe(const CanFrame& f) {
    if(!featureVehicleSelectionValid(config_)||!validFrame(f)||f.flags||!f.epoch)return;
    const uint8_t logical=featureLogicalBus(config_,f.bus);if(logical>1)return;
    if(epochs_[f.bus]&&epochs_[f.bus]!=f.epoch)invalidate();
    epochs_[f.bus]=f.epoch;
    ContApStockFrame frame;frame.valid=true;frame.id=uint16_t(f.id);frame.dlc=f.dlc;
    frame.route=logical==1?ContApRoute::ChassisB:
        vehicleProfileCanAIsBody(config_.vehicle,config_.topology)?ContApRoute::BodyA:ContApRoute::PartyA;
    frame.epoch=generation_;frame.rxMs=f.timestampMs;std::memcpy(frame.data,f.data,8);
    ContApDecodedInputs decoded;if(!continuousApDecodeFramePure(frame,decoded))return;
    ContApObservation observation{true,decoded.valid,decoded.value,f.timestampMs,generation_,uint16_t(f.id),frame.route};
    switch(decoded.signal){
      case ContApSignal::Ap:inputs_.ap=observation;break;
      case ContApSignal::Turn:inputs_.turn=observation;break;
      case ContApSignal::Gear:inputs_.gear=observation;break;
      case ContApSignal::Torque:inputs_.torque=observation;break;
      case ContApSignal::Brake:
        if(f.id==0x39d)brakeIbst_=observation;
        else if(logical==0)brakeA_=observation;else brakeB_=observation;
        break;
      case ContApSignal::Stalk:case ContApSignal::Scroll:{
        const auto route=continuousApGestureRoutePure(config_.vehicle,config_.topology,method_);
        const bool selected=frame.route==route&&
            ((method_==ContApMethod::StalkDouble&&decoded.signal==ContApSignal::Stalk)||
             (method_!=ContApMethod::StalkDouble&&decoded.signal==ContApSignal::Scroll));
        if(selected){inputs_.control=observation;inputs_.control.value=decoded.idle?0:decoded.value==2?2:1;stock_=frame;}
        break;
      }
      default:break;
    }
    // Preserve a witnessed active→inactive transition within one RX batch.
    // Observe only; command preparation still occurs in the bounded service.
    prepare(f.timestampMs,virtualTransport_,ownership_);fsm_.observeActiveIntent(inputs_);
  }
  ContinuousApProposal service(uint32_t now,bool virtualTransport=false,bool ownership=false) {
    virtualTransport_=virtualTransport;ownership_=ownership;
    prepare(now,virtualTransport,ownership);
    fsm_.observeActiveIntent(inputs_);
    const auto command=fsm_.service(inputs_);
    ContinuousApProposal out;
    if(command.kind==ContApCommandKind::None)return out;
    if(!fsm_.allowsCommand(command,inputs_)){fsm_.onTxResult(command,false,now);return out;}
    ContApStockFrame built;
    const bool press=command.kind==ContApCommandKind::Press;
    const bool ok=command.method==ContApMethod::StalkDouble?
        continuousApBuildStalkPure(press?4:0,uint8_t((stock_.data[1]+1)&15),built):
        continuousApBuildClickPure(stock_,press?2:1,built);
    if(!ok){fsm_.onTxResult(command,false,now);return out;}
    out.command=command;out.valid=true;out.frame.bus=config_.buses[0];out.frame.id=built.id;
    out.frame.dlc=built.dlc;out.frame.epoch=epochs_[out.frame.bus];out.frame.timestampMs=now;
    std::memcpy(out.frame.data,built.data,8);return out;
  }
  void reportVirtualResult(const ContinuousApProposal& p,bool accepted,uint32_t now) {
    if(p.valid)fsm_.onTxResult(p.command,accepted,now);
  }
  ContApStatus status() const{return fsm_.status();}
  const ContApInputs& inputs() const{return inputs_;}
 private:
  void prepare(uint32_t now,bool transport,bool owner) {
    inputs_.nowMs=now;inputs_.epoch=inputs_.generation=generation_;
    inputs_.profile=config_.vehicle;inputs_.topology=config_.topology;
    inputs_.config={bool(config_.preview&featureBit(Feature::ContinuousAp)),method_};
    inputs_.brake=continuousApSelectBrakePure(brakeIbst_,brakeA_,brakeB_,now,generation_);
    inputs_.templateFresh=stock_.valid&&stock_.epoch==generation_&&
        uint32_t(now-stock_.rxMs)<=continuousApInputFreshLimitPure(method_);
    inputs_.transportAllowed=transport;inputs_.ownershipAllowed=owner;
  }
  FeatureConfiguration config_{};ContApMethod method_=ContApMethod::Unset;
  uint32_t generation_=1,epochs_[3]{};
  bool virtualTransport_=false,ownership_=false;
  ContApInputs inputs_{};ContApStockFrame stock_{};
  ContApObservation brakeIbst_{},brakeA_{},brakeB_{};
  ContinuousApFsmPure fsm_{};
};
}
