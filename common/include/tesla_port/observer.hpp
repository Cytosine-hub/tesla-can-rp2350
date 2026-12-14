// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "model.hpp"
#include "vehicle_config.hpp"
#include "das_status_pure.h"
#include "runtime_gate_pure.h"
#include "auto_blinker_pure.h"

namespace tesla_port {
// Read-only adapter to pinned upstream decoding/session logic. There is no
// CAN transmit path in this class, including when NOA becomes READY.
class Observer {
 public:
  void setProfile(Profile profile) { profile_ = profile; reset(); }
  // The same physical mapping as the business features; no CAN transmission.
  void setVehicle(const FeatureConfiguration& config) {
    const bool valid=featureVehicleSelectionValid(config);
    const uint8_t ap=valid?config.buses[config.vehicle==VEHICLE_MODEL_YL?0:1]:0xff;
    const uint8_t speed=valid?config.buses[config.vehicle==VEHICLE_MODEL_YL?0:2]:0xff;
    if(config.vehicle!=vehicle_ || valid!=vehicleValid_ || ap!=vehicleApBus_ || speed!=vehicleSpeedBus_){
      vehicle_=config.vehicle;vehicleValid_=valid;vehicleApBus_=ap;vehicleSpeedBus_=speed;
      if(profile_==Profile::Automatic)reset();
    }
  }
  void reset() {
    apSeen_ = speedSeen_ = false; ap_ = {}; speedRaw_ = 0;
    autoBlinkerNoaSessionResetPure(noa_);
  }
  void observe(const CanFrame& f) {
    if (!validFrame(f) || f.flags || (profile_ == Profile::Unknown || (profile_==Profile::Automatic && !vehicleValid_))) return;
    const uint8_t apBus = profile_==Profile::Automatic ? vehicleApBus_ : profile_ == Profile::YL399 ? 2 : profile_ == Profile::Legacy39B ? 0 : 1;
    const uint32_t apId = profile_ == Profile::Legacy39B ? 0x39b : 0x399;
    if (f.bus == apBus && f.id == apId) {
      const auto decoded = dasStatus399DecodePure(f.data, f.dlc);
      if (!decoded.valid) return;
      ap_ = decoded; apSeen_ = true; apAt_ = f.timestampMs;
      autoBlinkerObserveNoaPure(noa_, f.timestampMs, true,
                               dasStateNoaPure(true, ap_.apState), 10);
    }
    if (f.bus == (profile_==Profile::Automatic?vehicleSpeedBus_:2) && f.id == 0x257) {
      uint16_t raw = 0;
      if (nagDecodePartySpeedRawPure(f.data, f.dlc, raw)) {
        speedSeen_ = true; speedAt_ = f.timestampMs; speedRaw_ = raw;
      } else speedSeen_ = false;
    }
  }
  void append(Status& s, uint32_t now) {
    s.profile = profile_;
    s.apValid = apSeen_ && uint32_t(now - apAt_) <= kStaleMs;
    s.speedValid = speedSeen_ && uint32_t(now - speedAt_) <= kStaleMs;
    s.apState = s.apValid ? ap_.apState : 0xff;
    s.handsOnState = s.apValid ? ap_.handsOnState : 0xff;
    s.speedKphX100 = s.speedValid ? nagPartySpeedKphX100Pure(speedRaw_) : 0;
    if (!s.apValid) autoBlinkerNoaSessionResetPure(noa_);
    s.noaPhase = uint8_t(autoBlinkerNoaPhasePure(noa_, now));
  }
 private:
  Profile profile_ = Profile::Unknown;
  uint8_t vehicle_=0;
  bool vehicleValid_=false;
  uint8_t vehicleApBus_=0xff,vehicleSpeedBus_=0xff;
  DasStatus399Pure ap_{};
  AutoBlinkerNoaSessionStatePure noa_{};
  uint32_t apAt_ = 0, speedAt_ = 0;
  uint16_t speedRaw_ = 0;
  bool apSeen_ = false, speedSeen_ = false;
};
}  // namespace tesla_port
