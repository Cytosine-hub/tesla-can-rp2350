// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "advanced_fields.hpp"
#include <initializer_list>
#include "protocol.hpp"
#include "mode_h_pure.h"
namespace tesla_port {
struct AdvancedSettings {
  uint32_t values[size_t(AdvancedField::Count)]{};
  AdvancedSettings(){for(size_t n=0;n<size_t(AdvancedField::Count);++n)values[n]=kAdvancedFields[n].initial;}
  uint32_t& operator[](AdvancedField f){return values[size_t(f)];}
  uint32_t operator[](AdvancedField f)const{return values[size_t(f)];}
  bool armed()const{using F=AdvancedField;return (*this)[F::ManualBlinker]||(*this)[F::DoorCancel]||(*this)[F::Window]||(*this)[F::SummonHeartbeat]||(*this)[F::InputEnabled]||(*this)[F::TorqueRightScroll]||(*this)[F::RightPeriodic];}
  void disarm(){using F=AdvancedField;for(auto f:{F::ManualBlinker,F::DoorCancel,F::Window,F::SummonHeartbeat,F::InputEnabled,F::TorqueRightScroll,F::RightPeriodic,F::ServiceRestoreBurst,F::ServiceRestoreWake})(*this)[f]=0;}
  ModeHConfigPure modeH()const{
    using F=AdvancedField;auto c=modeHDefaultConfigPure();
    c.base.waitMinMs=(*this)[F::HWaitMin];c.base.waitMaxMs=(*this)[F::HWaitMax];
    c.base.rampInMinMs=(*this)[F::HRampInMin];c.base.rampInMaxMs=(*this)[F::HRampInMax];
    c.base.interactMinMs=(*this)[F::HInteractMin];c.base.interactMaxMs=(*this)[F::HInteractMax];
    c.base.rampOutMinMs=(*this)[F::HRampOutMin];c.base.rampOutMaxMs=(*this)[F::HRampOutMax];
    c.base.refractoryMinMs=(*this)[F::HRefractoryMin];c.base.refractoryMaxMs=(*this)[F::HRefractoryMax];
    c.base.peakMinRaw=(*this)[F::HPeakMin];c.base.peakMaxRaw=(*this)[F::HPeakMax];
    c.base.correctionMinRaw=(*this)[F::HCorrectionMin];c.base.correctionMaxRaw=(*this)[F::HCorrectionMax];
    c.base.directionPersistencePct=(*this)[F::HDirection];c.base.correctionProbabilityPct=(*this)[F::HCorrectionProbability];c.base.hoOverridePct=(*this)[F::HOverride];
    c.base.stopThresholdKphX100=(*this)[F::HStopSpeed];c.base.moveThresholdKphX100=(*this)[F::HMoveSpeed];c.base.moveConfirmMs=(*this)[F::HMoveConfirm];
    c.carrierMinRaw=(*this)[F::HCarrierMin];c.carrierMaxRaw=(*this)[F::HCarrierMax];c.hoPolicy=(*this)[F::HHoPolicy];c.ho1ThresholdRaw=(*this)[F::HHo1];c.ho2ThresholdRaw=(*this)[F::HHo2];
    c.visualRescueEnabled=(*this)[F::HRescue];c.visualRescueDelayMs=(*this)[F::HRescueDelay];return c;
  }
};
inline bool advancedSettingsValid(const AdvancedSettings& s){
  using F=AdvancedField;
  for(size_t n=0;n<size_t(F::Count);++n)if(s.values[n]<kAdvancedFields[n].minimum||s.values[n]>kAdvancedFields[n].maximum)return false;
  if(s[F::BlinkerTxMode]>1&&s[F::BlinkerTxMode]!=255)return false;
  const auto c=s.modeH();return modeHConfigValidPure(c)&&c.base.rampInMinMs<=c.base.rampInMaxMs&&c.base.interactMinMs<=c.base.interactMaxMs&&c.base.rampOutMinMs<=c.base.rampOutMaxMs&&c.base.correctionMinRaw<=c.base.correctionMaxRaw&&c.base.stopThresholdKphX100<c.base.moveThresholdKphX100&&s[F::TorqueCMin]<=s[F::TorqueCMax];
}
inline bool writeAdvancedSettings(const AdvancedSettings& s,uint8_t* out,size_t size){if(!out||size!=kAdvancedSettingsSize||!advancedSettingsValid(s))return false;std::memset(out,0,size);out[0]=1;
  for(size_t n=0;n<size_t(AdvancedField::Count);++n){const auto& f=kAdvancedFields[n];for(unsigned b=0;b<f.width;++b)out[f.offset+b]=uint8_t(s.values[n]>>(8*b));}return true;}
inline bool readAdvancedSettings(const uint8_t* data,size_t size,AdvancedSettings& out){if(!data||size!=kAdvancedSettingsSize||data[0]!=1)return false;
  for(size_t n=kAdvancedUsedBytes;n<size;++n)if(data[n])return false;
  AdvancedSettings s;
  for(size_t n=0;n<size_t(AdvancedField::Count);++n){const auto& f=kAdvancedFields[n];s.values[n]=0;for(unsigned b=0;b<f.width;++b)s.values[n]|=uint32_t(data[f.offset+b])<<(8*b);}
  if(!advancedSettingsValid(s))return false;
  out=s;return true;}
}
