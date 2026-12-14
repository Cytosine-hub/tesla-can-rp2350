// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "vehicle_config.hpp"
#include "business_fields.hpp"

namespace tesla_port {
constexpr uint32_t kBusinessPreviewMask=kAllFeatures&~featureBit(Feature::S3xyBle);
struct BusinessSettings {
  uint32_t values[size_t(BusinessField::Count)]{};
  BusinessSettings(){for(size_t n=0;n<size_t(BusinessField::Count);++n)values[n]=kBusinessFields[n].initial;}
  uint32_t& operator[](BusinessField field){return values[size_t(field)];}
  uint32_t operator[](BusinessField field)const{return values[size_t(field)];}
  FeatureConfiguration configuration(uint32_t mask=kBusinessPreviewMask)const{
    using F=BusinessField;FeatureConfiguration c;c.vehicle=uint8_t((*this)[F::Vehicle]);
    c.turnSignal=uint8_t((*this)[F::Turn]);c.topology=vehicleProfileDefaultTopology(c.vehicle);
    c.buses[0]=uint8_t((*this)[F::BusA]);c.buses[1]=uint8_t((*this)[F::BusB]);c.buses[2]=uint8_t((*this)[F::BusExtra]);
    c.preview=(*this)[F::PreviewMask]&mask;return c;
  }
  void disarm(){(*this)[BusinessField::PreviewMask]=0;}
};
inline bool businessSettingsValid(const BusinessSettings& s){
  using F=BusinessField;
  for(size_t n=0;n<size_t(F::Count);++n)if(s.values[n]<kBusinessFields[n].minimum||s.values[n]>kBusinessFields[n].maximum)return false;
  const auto c=s.configuration();
  if((s[F::PreviewMask]&~kBusinessPreviewMask)||!featureConfigurationValid(c))return false;
  if((s[F::UlcOffHighway]>1&&s[F::UlcOffHighway]!=255)||(s[F::BlindSpot]>2&&s[F::BlindSpot]!=255))return false;
  if(s[F::ApRegen]!=1&&s[F::ApRegen]!=10&&s[F::ApRegen]!=20)return false;
  if(s[F::TorqueMode]!=0&&s[F::TorqueMode]!=1&&s[F::TorqueMode]!=3&&s[F::TorqueMode]!=7)return false;
  if(s[F::ShiftHardSpeed]<s[F::ShiftSpeed])return false;
  if(c.preview&featureBit(Feature::ContinuousAp)){
    const bool legacy=c.vehicle==VEHICLE_MODEL_Y_LEGACY||c.vehicle==VEHICLE_MODEL_3_LEGACY;
    if(!vehicleProfileCanAIsBody(c.vehicle,c.topology)||
       (legacy?s[F::ContinuousMethod]!=1:s[F::ContinuousMethod]!=2&&s[F::ContinuousMethod]!=3))return false;
  }
  return true;
}
inline bool writeBusinessSettings(const BusinessSettings& s,uint8_t* out,size_t size){
  if(!out||size!=kBusinessSettingsSize||!businessSettingsValid(s))return false;
  for(size_t n=0;n<size;++n)out[n]=0;
  out[0]=1;
  for(size_t n=0;n<size_t(BusinessField::Count);++n){const auto& f=kBusinessFields[n];
    for(unsigned b=0;b<f.width;++b)out[f.offset+b]=uint8_t(s.values[n]>>(8*b));
  }return true;
}
inline bool readBusinessSettings(const uint8_t* data,size_t size,BusinessSettings& out){
  if(!data||size!=kBusinessSettingsSize||data[0]!=1)return false;
  for(size_t n=kBusinessUsedBytes;n<size;++n)if(data[n])return false;
  BusinessSettings s;
  for(size_t n=0;n<size_t(BusinessField::Count);++n){const auto& f=kBusinessFields[n];uint32_t value=0;
    for(unsigned b=0;b<f.width;++b)value|=uint32_t(data[f.offset+b])<<(8*b);
    s.values[n]=value;
  }
  if(!businessSettingsValid(s))return false;
  out=s;return true;
}
}
