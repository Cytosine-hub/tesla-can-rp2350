// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "model.hpp"
#include "vehicle_config.hpp"
#include "auto_lane_change_enable_pure.h"
#include "country_override_pure.h"
#include "vision_speed_control_pure.h"
#include "r79_dms_composition_pure.h"
#include "runtime_gate_pure.h"

namespace tesla_port {
constexpr uint32_t kFramePolicyMask = featureBit(Feature::AutoLaneChange) |
    featureBit(Feature::UlcSnooze) | featureBit(Feature::NagTsl9) |
    featureBit(Feature::IsaChime) | featureBit(Feature::Country) |
    featureBit(Feature::MapRegion) | featureBit(Feature::VisionControl) |
    featureBit(Feature::DriverMonitoring);
struct FramePolicyOptions {
  FeatureConfiguration config{};
  uint8_t alcBus = UI_AUTO_LC_BUS_BOTH_PURE;
  bool alcOffHighway = false, confirmFree = false;
  uint8_t ulcOffHighway = ULC_COMPOSITE_STOCK_PURE;
  uint8_t blindSpot = ULC_COMPOSITE_STOCK_PURE;
  uint8_t confirmTiming = ULC_NO_CONFIRM_TIMING_AP_ACTIVE_ONLY_PURE;
  uint8_t tsl9Sequence = TSL9_SEQUENCE_DEFAULT_PURE;
  uint8_t tsl9Window = TSL9_DOWNGRADE_WINDOW_DEFAULT_PURE;
  uint8_t legacyTsl9Route = TSL9_LEGACY_ROUTE_DEFAULT_PURE;
  uint8_t country = COUNTRY_OVERRIDE_STOCK_PURE, mapRegion = MAP_REGION_STOCK_PURE;
  // 0 chassis(B), 1 body(A), matching the upstream vision policy values.
  uint8_t visionBus = VISION_CONTROL_CHASSIS_PURE;
};
inline bool framePolicyOptionsValid(const FramePolicyOptions& o) {
  return featureConfigurationValid(o.config) && !o.config.requested &&
      !(o.config.preview & ~kFramePolicyMask) && uiAutoLaneChangeBusTargetValidPure(o.alcBus) &&
      (o.ulcOffHighway == 0xff || o.ulcOffHighway <= 1) &&
      (o.blindSpot == 0xff || o.blindSpot <= 2) &&
      ulcNoConfirmTimingValidPure(o.confirmTiming) && o.tsl9Sequence <= 1 &&
      o.tsl9Window <= 1 && o.legacyTsl9Route <= 1 &&
      countryOverrideModeValidPure(o.country) && mapRegionModeValidPure(o.mapRegion) && o.visionBus <= 1;
}
// Callers supply witnessed permission, rather than deriving authorization from
// the payload being changed. A missing R79 session cannot authorize Country.
struct FramePolicyContext {
  uint32_t now = 0, apAt = 0, r79At = 0;
  uint8_t apState = 0;
  bool apValid = false, r79Authorized = false;
  bool summonPriority = false;
};
struct FramePolicyDecision {
  CanFrame frame{};
  uint32_t changed = 0;
  bool valid() const { return changed != 0; }
};
// Same-source-frame composition, with one counter/checksum update for shared
// DAS fields. This returns a preview value and has no driver/queue reference.
class FramePolicyComposer {
 public:
  bool configure(const FramePolicyOptions& options) {
    if(!framePolicyOptionsValid(options))return false;
    options_=options;invalidate();return true;
  }
  void invalidate() { for(auto& s:tsl9_)s={};for(auto& e:epochs_)e=0; }
  FramePolicyDecision evaluate(const CanFrame& source, const FramePolicyContext& context) {
    FramePolicyDecision out;
    const auto& c=options_.config;
    if(!featureVehicleSelectionValid(c)||!validFrame(source)||source.flags||source.dlc!=8||!source.epoch||
       uint32_t(context.now-source.timestampMs)>kStaleMs)return out;
    if(epochs_[source.bus]&&epochs_[source.bus]!=source.epoch)invalidate();
    epochs_[source.bus]=source.epoch;
    out.frame=source;
    auto* data=out.frame.data;
    const uint8_t logical=featureLogicalBus(c,source.bus);
    const bool apFresh=context.apValid&&uint32_t(context.now-context.apAt)<=kStaleMs;
    const bool apActive=apFresh&&teslaApStateActivePure(context.apState);
    const auto selected=[&](Feature f){return (c.preview&featureBit(f))!=0;};
    const auto mark=[&](Feature f,bool changed){if(changed)out.changed|=featureBit(f);};
    const uint8_t isaBus=c.vehicle==VEHICLE_MODEL_YL?0:1;
    const bool nagLegacy=vehicleProfileNagTsl9OnBody39B(c.vehicle,c.topology,options_.legacyTsl9Route);
    const uint8_t nagBus=nagLegacy?0:isaBus;
    const uint32_t nagId=nagLegacy?0x39b:0x399;
    const bool isa=selected(Feature::IsaChime)&&logical==isaBus&&source.id==0x399;
    const bool nag=selected(Feature::NagTsl9)&&logical==nagBus&&source.id==nagId&&
        vehicleProfileNagTsl9Supported(c.vehicle,c.topology);
    if(isa||nag){
      // Reject malformed templates before invoking the byte-preserving pure
      // composition; the upstream helper itself does not check incoming CRC.
      if(data[7]!=teslaAdditiveChecksumPure(uint16_t(source.id),data))return {};
      auto& session=tsl9_[source.bus];
      if(session.apActive&&uint32_t(context.now-lastDasAt_[source.bus])>kStaleMs)session={};
      lastDasAt_[source.bus]=source.timestampMs;
      const auto result=tsl9ApplyDasTransformForCanIdPure(session,nag,options_.tsl9Sequence,
          options_.tsl9Window,isa,uint16_t(source.id),data,8,context.now);
      mark(Feature::IsaChime,result.isaModified);mark(Feature::NagTsl9,result.handsOnModified);
    }
    if(source.id==0x293&&logical<2&&selected(Feature::AutoLaneChange)&&
       uiAutoLaneChangeBusAllowedPure(options_.alcBus,uint8_t(logical+1))&&
       uiAutoLaneChangeGateOpenPure(true,true,apFresh,context.apState)&&
       uiAutoLaneChangeReadRawPure(data,8)!=UI_AUTO_LANE_CHANGE_ON_PURE&&
       data[7]==ui293ChecksumPure(data))
      mark(Feature::AutoLaneChange,uiAutoLaneChangeFinalizePure(data,8));
    if(source.id==0x3f8&&logical==1&&selected(Feature::UlcSnooze)){
      const UlcCompositeSelectionPure selection{options_.alcOffHighway,options_.ulcOffHighway,
          options_.blindSpot,options_.confirmFree,false,0};
      const UlcCompositeGatesPure gates{apFresh&&dasStateAutosteerPure(true,context.apState),apActive,
          ulcNoConfirmGateOpenWithTimingPure(true,options_.confirmFree,options_.confirmTiming,apFresh,context.apState),false};
      mark(Feature::UlcSnooze,ulcCompose3f8Pure(data,8,selection,gates).changed);
    }
    const bool countryGate=context.r79Authorized&&uint32_t(context.now-context.r79At)<=kStaleMs;
    if(countryGate&&countryOverrideRouteAllowedPure(c.vehicle,c.topology,logical,source.id)){
      const uint8_t country=selected(Feature::Country)?options_.country:0;
      const uint8_t map=selected(Feature::MapRegion)?options_.mapRegion:0;
      if(source.id==0x238)mark(Feature::Country,countryOverrideApply238Pure(data,8,country));
      if(source.id==0x7ff){
        const uint8_t page=data[0];
        const bool changed=countryOverrideApply7ffPure(data,8,country,map);
        mark(page==1?Feature::Country:Feature::MapRegion,changed);
      }
    }
    if(source.id==0x3fd&&(data[0]&7)==1&&logical<2){
      const bool dms=selected(Feature::DriverMonitoring)&&logical==1&&
          driverMonitoringDisablePolicyActivePure(true,vehicleProfileDmsNagSupported(c.vehicle,c.topology),apFresh,apActive);
      mark(Feature::DriverMonitoring,r79DmsApplyFinalOverlayPure(data,dms));
      const uint8_t visionLogical=options_.visionBus==VISION_CONTROL_CHASSIS_PURE?1:0;
      const bool vision=selected(Feature::VisionControl)&&logical==visionLogical&&
          visionControlBusSupportedPure(c.vehicle,c.topology,options_.visionBus)&&apActive;
      mark(Feature::VisionControl,visionControlApplyPure(data,8,vision));
    }
    return out;
  }
 private:
  FramePolicyOptions options_{};
  Tsl9HandsOnStatePure tsl9_[3]{};
  uint32_t epochs_[3]{},lastDasAt_[3]{};
};
}
