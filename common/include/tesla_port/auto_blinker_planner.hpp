// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include "auto_blinker_pure.h"

namespace tesla_port {
// Adapted from pinned vehicle_logic.h evaluateAutoBlinker/blinkATxTick.
// This is a decision producer only: no CAN API, persistence or blocking calls.
struct AutoBlinkerConfiguration {
  bool enabled = false;
  uint32_t delayMs = 2000;
};
struct AutoBlinkerInputs {
  uint32_t now = 0, requestAt = 0;
  uint8_t requestDirection = 0;
  bool plannerGateOpen = false, alcAllowed = false, pulseActive = false;
};
struct AutoBlinkerDecision {
  uint8_t direction = 0;
  uint32_t token = 0;
};
struct AutoBlinkerPlannerStatus {
  bool armed = false;
  uint8_t pendingDirection = 0;
  uint32_t fireAt = 0, retryAt = 0, lastRequestAt = 0, retries = 0;
};
class AutoBlinkerPlanner {
 public:
  bool configure(const AutoBlinkerConfiguration& next) {
    if (next.delayMs > 30000) return false;
    config_ = next; resetSession(); return true;
  }
  void resetSession() { status_ = {}; lastDirection_ = 0; requestSeen_ = false; }
  const AutoBlinkerPlannerStatus& status() const { return status_; }
  const AutoBlinkerConfiguration& configuration() const { return config_; }
  AutoBlinkerDecision service(const AutoBlinkerInputs& i) {
    if (!config_.enabled || !i.plannerGateOpen) { resetSession(); return {}; }
    const uint8_t dir = i.requestDirection <= 2 &&
        uint32_t(i.now - i.requestAt) <= kRequestFreshMs ? i.requestDirection : 0;
    if (dir) {
      if ((status_.armed && status_.pendingDirection != dir) ||
          autoBlinkerShouldStartSessionPure(dir, lastDirection_, status_.armed, i.pulseActive)) {
        status_.armed = true; status_.pendingDirection = dir;
        ++token_; if (!token_) ++token_;
        status_.fireAt = i.now + config_.delayMs; status_.retryAt = status_.fireAt;
      } else if (status_.armed && i.alcAllowed && reached(i.now, status_.fireAt)) {
        status_.retryAt = i.now;
      }
      status_.lastRequestAt = i.requestAt; lastDirection_ = dir; requestSeen_ = true;
    } else if (!recent(i.now)) {
      resetSession(); return {};
    }
    if (!status_.armed) return {};
    const auto d = autoBlinkerSessionDecisionPure(
        i.plannerGateOpen, status_.pendingDirection, dir, recent(i.now),
        reached(i.now, status_.fireAt), i.alcAllowed, reached(i.now, status_.retryAt));
    if (d.cancel) { resetSession(); return {}; }
    if (d.retry) { status_.retryAt = i.now + kRetryMs; ++status_.retries; }
    if (!d.fire) return {};
    const AutoBlinkerDecision result{status_.pendingDirection, token_};
    // Keep history latched: one continuous request produces at most one intent.
    status_.armed = false; status_.pendingDirection = 0;
    status_.fireAt = status_.retryAt = 0;
    return result;
  }
 private:
  static constexpr uint32_t kRequestFreshMs = 2000, kRetryMs = 250;
  static bool reached(uint32_t now, uint32_t when) { return int32_t(now - when) >= 0; }
  bool recent(uint32_t now) const {
    return requestSeen_ && uint32_t(now - status_.lastRequestAt) <= kRequestFreshMs;
  }
  AutoBlinkerConfiguration config_{};
  AutoBlinkerPlannerStatus status_{};
  uint8_t lastDirection_ = 0;
  uint32_t token_ = 0;
  bool requestSeen_ = false;
};
}
