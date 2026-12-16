// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace tesla_port {
// Stable internal identifiers; these are not a raw CAN command interface.
enum class Feature : uint8_t {
  AutoBlinker, AutoLaneChange, UlcSnooze, R79, Summon, NagTorque, NagTsl9,
  DriverMonitoring, ContinuousAp, IsaChime, Country, MapRegion, VisionControl,
  PedalMap, ApDriveProfile, Lighting, SmartShift, Preheat, S3xyBle,
  ServiceSettings, FsdSettings, Tlssc, Count
};
static_assert(uint8_t(Feature::Count) > 0 && uint8_t(Feature::Count) < 32, "Feature mask width");
constexpr uint32_t featureBit(Feature feature) {
  return uint8_t(feature) < uint8_t(Feature::Count)
      ? uint32_t(1) << uint8_t(feature) : 0;
}
constexpr uint32_t kAllFeatures = (uint32_t(1) << uint8_t(Feature::Count)) - 1;
// Legacy preview-protocol field, retained at zero for v1 compatibility.
// Runtime physical output is reported by SystemState.silent/execution; this
// constant must never be used to infer that a device cannot transmit.
constexpr uint32_t kIntegratedActuators = 0;

struct FeatureConfiguration {
  uint32_t requested = 0;
  uint32_t preview = 0;
  uint8_t vehicle = 0, topology = 0, turnSignal = 0;
  // Logical A/B/extra -> RP2350 physical CAN0/1/2, always a permutation.
  uint8_t buses[3] = {0, 1, 2};
};
inline bool featureConfigurationShapeValid(const FeatureConfiguration& c) {
  if ((c.requested | c.preview) & ~kAllFeatures) return false;
  for (unsigned i = 0; i < 3; ++i) {
    if (c.buses[i] >= 3) return false;
    for (unsigned j = 0; j < i; ++j) if (c.buses[i] == c.buses[j]) return false;
  }
  return true;
}
enum class FeatureAdmission : uint8_t {
  Allowed, Disabled, NotIntegrated, InvalidConfiguration, StaleInput,
  Cancelled, TransportUnavailable
};
struct FeatureAuthority {
  uint32_t enabled = 0, integrated = kIntegratedActuators, generation = 1;
  bool vehicleConfigured = false, transportAvailable = false;
  FeatureAdmission admit(Feature f, uint32_t expectedGeneration,
                         uint32_t now, uint32_t observedAt, uint32_t maxAge) const {
    const uint32_t bit = featureBit(f);
    if (!bit) return FeatureAdmission::InvalidConfiguration;
    if (!(enabled & bit)) return FeatureAdmission::Disabled;
    if (!(integrated & bit)) return FeatureAdmission::NotIntegrated;
    if (!vehicleConfigured) return FeatureAdmission::InvalidConfiguration;
    if (expectedGeneration != generation) return FeatureAdmission::Cancelled;
    if (maxAge > 0x7fffffffu || uint32_t(now - observedAt) > maxAge)
      return FeatureAdmission::StaleInput;
    return transportAvailable ? FeatureAdmission::Allowed : FeatureAdmission::TransportUnavailable;
  }
};
}
