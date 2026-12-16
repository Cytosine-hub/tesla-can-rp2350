// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "business_runtime.hpp"

namespace tesla_port {
// Core0 owner. Legacy auto-preview commands remain compatible; the unified
// business protocol is the sole configuration surface for all other modules.
class FeatureController {
 public:
  bool apply(uint32_t argument,uint32_t now=0){
    FeaturePreviewSettings old;if(!unpackFeaturePreviewSettings(argument,old))return false;
    using F=BusinessField;auto next=runtime_.configuration();
    next[F::Vehicle]=old.config.vehicle;next[F::Turn]=old.config.turnSignal;
    next[F::BusA]=old.config.buses[0];next[F::BusB]=old.config.buses[1];next[F::BusExtra]=old.config.buses[2];
    next[F::PreviewMask]=old.config.preview;next[F::BlinkerDelay]=old.delayMs;next[F::BlinkerStabilize]=old.stabilizationSeconds;
    return runtime_.configure(next,now);
  }
  bool configure(const BusinessSettings& next,uint32_t now){return runtime_.configure(next,now);}
  void setSeed(uint32_t seed){runtime_.setSeed(seed);}
  void invalidate(uint32_t now=0){runtime_.invalidate(now);}
  void observe(const CanFrame& f){runtime_.observe(f,f.timestampMs);}
  void observe(const CanFrame& f,uint32_t now){runtime_.observe(f,now);}
  void service(uint32_t now){runtime_.service(now);}
  FeatureSnapshot snapshot(uint32_t now)const{return runtime_.legacySnapshot(now);}
  BusinessState businessSnapshot(uint32_t now){return runtime_.snapshot(now);}
  BusinessRuntime& business(){return runtime_;}
 private:BusinessRuntime runtime_{};
};
}
