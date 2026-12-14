// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "model.hpp"
#include "vehicle_config.hpp"
#include "auto_blinker_planner.hpp"
#include "runtime_gate_pure.h"
#include "ulc_compositor_pure.h"
#include "can_research_capture_pure.h"

namespace tesla_port {
// Offline decision adapter. It intentionally has no connection to a TX queue.
class AutoBlinkerPreview {
 public:
  bool configure(const FeatureConfiguration& c, uint32_t delayMs = 2000,
                 uint8_t stabilizeSeconds = 10, uint8_t cancelSeconds = 20) {
    if (!featureConfigurationValid(c) || c.requested ||
        (c.preview & ~featureBit(Feature::AutoBlinker)) || delayMs > 30000 ||
        stabilizeSeconds < 1 || stabilizeSeconds > 20 || cancelSeconds < 10 || cancelSeconds > 100)
      return false;
    config_ = c; stabilize_ = stabilizeSeconds; cancelSeconds_ = cancelSeconds;
    invalidate();
    return planner_.configure({bool(c.preview & featureBit(Feature::AutoBlinker)), delayMs});
  }
  void invalidate() {
    planner_.resetSession(); noa_ = {}; pause_ = {};
    apValid_ = alcValid_ = requestSeen_ = roadSeen_ = false;
    apState_ = alc_ = behavior_ = 0; apAt_ = requestAt_ = roadAt_ = 0;
    roadRoute_ = roadLeft_ = roadRight_ = false;
    for (auto& epoch : epochs_) epoch = 0;
  }
  void observe(const CanFrame& f) {
    if (!featureVehicleSelectionValid(config_) || !validFrame(f) || f.flags || !f.epoch) return;
    if (epochs_[f.bus] && epochs_[f.bus] != f.epoch) invalidate();
    epochs_[f.bus] = f.epoch;
    const uint8_t logical = featureLogicalBus(config_, f.bus);
    const uint8_t apLogical = config_.vehicle == VEHICLE_MODEL_YL ? 0 : 1;
    if (logical == apLogical && f.id == 0x399) {
      const auto das = dasStatus399DecodePure(f.data, f.dlc);
      apValid_ = das.valid; apAt_ = f.timestampMs; apState_ = das.apState;
      alcValid_ = das.valid && f.dlc >= 7;
      alc_ = alcValid_ ? das399ReadAlcPure(f.data, f.dlc) : 0;
      autoBlinkerObserveNoaPure(noa_, f.timestampMs, das.valid,
          dasStateNoaPure(das.valid, das.apState), stabilize_);
    }
    if (logical == apLogical && f.id == 0x24a) {
      requestSeen_ = f.dlc == 8;
      requestAt_ = f.timestampMs; behavior_ = requestSeen_ ? f.data[7] & 3u : 0;
    }
    if (logical == 1 && f.id == 0x238) {
      roadSeen_ = f.dlc == 8; roadAt_ = f.timestampMs;
      roadRoute_ = roadSeen_ && (f.data[3] & 0x20u);
      roadLeft_ = roadSeen_ && (f.data[4] & 0x40u);
      roadRight_ = roadSeen_ && (f.data[4] & 0x80u);
    }
  }
  bool cancelToggle(uint32_t now) {
    const bool eligible = enabled() && apFresh(now) && dasStateNoaPure(true, apState_) && requestFresh(now);
    const auto result = autoBlinkerCancelTogglePure(pause_, now, eligible, cancelSeconds_);
    if (result == AUTO_BLINKER_CANCEL_REJECTED_PURE) return false;
    planner_.resetSession(); return true;
  }
  AutoBlinkerDecision service(uint32_t now) {
    // This port's observation layer adds an explicit AP-age bound. An absent
    // source must never keep a preview authorized indefinitely.
    if (!apFresh(now)) { noa_ = {}; planner_.resetSession(); }
    const bool paused = autoBlinkerPauseActivePure(pause_, now);
    const uint8_t dir = requestFresh(now) ? behavior_ == 2 ? 1 : behavior_ == 3 ? 2 : 0 : 0;
    const uint8_t target = dir ? dir : planner_.status().pendingDirection;
    const bool gate = enabled() && apFresh(now) && dasStateNoaPure(true, apState_) &&
        autoBlinkerNoaReadyPure(noa_, now) && !paused &&
        vehicleProfileAdvancedEapSupported(config_.vehicle, config_.topology);
    const bool roadFresh = roadSeen_ && uint32_t(now - roadAt_) <= 2000;
    const bool alcAllowed = alcValid_ && autoBlinkerAlcAllowsDirectionPure(
        target, alc_, roadFresh, roadRoute_, roadLeft_, roadRight_);
    return planner_.service({now, requestAt_, dir, gate, alcAllowed, false});
  }
  bool enabled() const { return (config_.preview & featureBit(Feature::AutoBlinker)) != 0; }
  bool apFresh(uint32_t now) const { return apValid_ && uint32_t(now - apAt_) <= kStaleMs; }
  bool requestFresh(uint32_t now) const {
    return requestSeen_ && uint32_t(now - requestAt_) <= 2000;
  }
  uint8_t noaPhase(uint32_t now) const { return uint8_t(autoBlinkerNoaPhasePure(noa_, now)); }
  const AutoBlinkerPlannerStatus& plannerStatus() const { return planner_.status(); }
 private:
  FeatureConfiguration config_{};
  AutoBlinkerPlanner planner_{};
  AutoBlinkerNoaSessionStatePure noa_{};
  AutoBlinkerCancelPauseStatePure pause_{};
  uint32_t epochs_[3]{}, apAt_ = 0, requestAt_ = 0, roadAt_ = 0;
  uint8_t apState_ = 0, alc_ = 0, behavior_ = 0, stabilize_ = 10, cancelSeconds_ = 20;
  bool apValid_ = false, alcValid_ = false, requestSeen_ = false, roadSeen_ = false;
  bool roadRoute_ = false, roadLeft_ = false, roadRight_ = false;
};
}
