// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "vehicle_config.hpp"

namespace tesla_port {
struct FeaturePreviewSettings {
  FeatureConfiguration config{};
  uint32_t delayMs = 2000;
  uint8_t stabilizationSeconds = 10;
};
inline bool featurePreviewSettingsValid(const FeaturePreviewSettings& s) {
  return featureConfigurationValid(s.config) && !s.config.requested &&
      !(s.config.preview & ~featureBit(Feature::AutoBlinker)) && s.delayMs <= 30000 &&
      s.stabilizationSeconds >= 1 && s.stabilizationSeconds <= 20;
}
// One bounded argument; there are no frame IDs or arbitrary payload bytes.
inline bool unpackFeaturePreviewSettings(uint32_t raw, FeaturePreviewSettings& out) {
  FeaturePreviewSettings s;
  s.config.vehicle = raw & 7u; s.config.turnSignal = (raw >> 3) & 3u;
  s.config.topology = vehicleProfileDefaultTopology(s.config.vehicle);
  s.config.preview = (raw & 32u) ? featureBit(Feature::AutoBlinker) : 0;
  for (unsigned n = 0; n < 3; ++n) s.config.buses[n] = (raw >> (6+2*n)) & 3u;
  s.delayMs = (raw >> 12) & 0x7fffu;
  s.stabilizationSeconds = (raw >> 27) & 31u;
  if (!featurePreviewSettingsValid(s)) return false;
  out = s; return true;
}
inline bool packFeaturePreviewSettings(const FeaturePreviewSettings& s, uint32_t& raw) {
  if (!featurePreviewSettingsValid(s)) return false;
  raw = s.config.vehicle | (uint32_t(s.config.turnSignal) << 3) |
      (s.config.preview ? 32u : 0u) | (s.delayMs << 12) |
      (uint32_t(s.stabilizationSeconds) << 27);
  for (unsigned n = 0; n < 3; ++n) raw |= uint32_t(s.config.buses[n]) << (6+2*n);
  return true;
}
}
