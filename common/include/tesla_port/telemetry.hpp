// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "model.hpp"
#include "preheat_pure.h"
namespace tesla_port {
inline constexpr const char* kTelemetryFields[]={"pack_min_cx10","pack_max_cx10","pack_average_cx10","stationary_heat_kwx100","battery_flow_lpmx10","flow_reason","bms_heat_allowed","battery_heating_active","max_pack_cx10","requested_flow_lpmx4","heating_worthwhile","cell_target_cx4","hp_heat_target_w","heat_pump","battery_pump_rpm","powertrain_pump_rpm","fan_rpm","coolant_valve_mode","hp_coolant_mode","ambient_cx10","battery_inlet_cx10","powertrain_inlet_cx10","powertrain_flow_lpmx10","dcdc_cx10","charger_cx10","front_stator_c","rear_stator_c","ap_temperature_c","ui_temperature_c","front_heat_kwx100","rear_heat_kwx100","preheat_skip","preheat_auto_off","preheat_trip","preheat_body_rx","preheat_heat_witness","r79_priority","r79_reason","r79_authorized","r79_deadline_skips","continuous_ap_state","shift_state","mode_h_phase","execution_driver_accepted","execution_driver_rejected"};
constexpr size_t kTelemetryCount=sizeof(kTelemetryFields)/sizeof(*kTelemetryFields);
class Telemetry {
 public:
  void reset(){seen_=0;}
  void set(unsigned field,int32_t value,uint32_t at){if(field>=kTelemetryCount)return;values_[field]=value;at_[field]=at;seen_|=uint64_t(1)<<field;}
  void observe(const CanFrame& f,const FeatureConfiguration& c){if(!featureVehicleSelectionValid(c))return;uint8_t logical=featureLogicalBus(c,f.bus);if(c.vehicle==VEHICLE_MODEL_YL){if(logical==1)logical=0;else if(logical==0)logical=1;}
    if(!preheatObserveBusPure(logical,uint16_t(f.id)))return;
    int16_t a=0,b=0;uint32_t x=0,y=0,z=0;uint16_t u=0,v=0;uint8_t e=0,g=0;bool flag=false;const auto* d=f.data;auto n=f.dlc;auto at=f.timestampMs;
    switch(f.id){
      case 0x332:if(preheatDecodeBrickTempsPure(d,n,a,b)){set(0,a,at);set(1,b,at);}if(preheatDecodeBrickTempAvgPure(d,n,a))set(2,a,at);break;
      case 0x252:if(preheatDecodeHeatPowerPure(d,n,x))set(3,x,at);break;
      case 0x241:if(preheatDecodeCoolantPure(d,n,u,e)){set(4,u,at);set(5,e,at);}if(preheatDecodeLoopFlowsPure(d,n,u,v))set(22,v,at);break;
      case 0x212:if(preheatDecodeBmsStatusPure(d,n,flag))set(6,flag,at);break;
      case 0x2e1:if(preheatDecodeHeatingActivePure(d,n,flag))set(7,flag,at);break;
      case 0x312:if(preheatDecodeThermalMux0Pure(d,n,a,e,flag)){set(8,a,at);set(9,e,at);set(10,flag,at);}if(preheatDecodeThermalMux1Pure(d,n,a))set(11,a,at);break;
      case 0x3a1:if(preheatDecodeHpBattHeatPowerPure(d,n,x))set(12,x,at);if(preheatDecodeThermalSystemPure(d,n,flag))set(13,flag,at);break;
      case 0x201:if(preheatDecodeVitals201Pure(d,n,x,y,z)){set(14,x,at);set(15,y,at);set(16,z,at);}if(preheatDecodeCoolantMode201Pure(d,n,e,g)){set(17,e,at);set(18,g,at);}break;
      case 0x321:if(preheatDecodeAmbientPure(d,n,a))set(19,a,at);if(preheatDecodeCoolantInletsPure(d,n,a,b)){set(20,a,at);set(21,b,at);}break;
      case 0x2a4:if(preheatDecodePcsTempsPure(d,n,a,b)){set(23,a,at);set(24,b,at);}break;
      case 0x376:case 0x315:if(preheatDecodeStatorTempPure(d,n,a))set(f.id==0x376?25:26,a,at);break;
      case 0x3fc:if(preheatDecodeApTempPure(d,n,a))set(27,a,at);break;
      case 0x353:if(preheatDecodeInfotainmentTempPure(d,n,a))set(28,a,at);break;
      case 0x2e5:case 0x266:if(preheatDecodeStatorHeatPure(d,n,x))set(f.id==0x2e5?29:30,x,at);break;
    }
  }
  Packet packet(unsigned page,uint32_t now,uint32_t generation,uint16_t sequence)const{Packet p;p.type=PacketType::Telemetry;p.sequence=sequence;if(page>1)return p;const unsigned start=page*24,count=kTelemetryCount-start>24?24:kTelemetryCount-start;p.size=8+count*8;p.payload[0]=1;p.payload[1]=page;p.payload[2]=count;p.payload[3]=kTelemetryCount;put32(p.payload+4,generation);
    for(unsigned n=0;n<count;++n){const unsigned field=start+n;put32(p.payload+8+n*8,uint32_t(values_[field]));put32(p.payload+12+n*8,(seen_&(uint64_t(1)<<field))?uint32_t(now-at_[field]):0xffffffffu);}return p;
  }
 private:int32_t values_[kTelemetryCount]{};uint32_t at_[kTelemetryCount]{};uint64_t seen_=0;
};
inline bool telemetryValid(const Packet& p){return p.type==PacketType::Telemetry&&p.size>=8&&p.payload[0]==1&&p.payload[1]<=1&&p.payload[3]==kTelemetryCount&&p.payload[2]==(p.payload[1]?kTelemetryCount-24:24)&&p.size==8+8*p.payload[2];}
}
