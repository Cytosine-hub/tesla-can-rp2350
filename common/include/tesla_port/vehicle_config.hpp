// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "feature_config.hpp"
// Reuse only the upstream profile policy on C3, never its Arduino/NVS globals.
#pragma push_macro("ARDUINO")
#undef ARDUINO
#include "vehicle_profile.h"
#pragma pop_macro("ARDUINO")

namespace tesla_port {
inline bool featureVehicleSelectionValid(const FeatureConfiguration& c) {
  return featureConfigurationShapeValid(c) &&
      vehicleProfileTopologyValid(c.vehicle, c.topology) &&
      vehicleProfileTurnValid(c.vehicle, c.topology, c.turnSignal);
}
inline bool featureConfigurationValid(const FeatureConfiguration& c) {
  if (!featureConfigurationShapeValid(c)) return false;
  if (!c.vehicle) return !c.topology && !c.turnSignal && !c.requested && !c.preview;
  return featureVehicleSelectionValid(c);
}
// Carries upstream model defaults only. Highland's turn variant must still be
// selected explicitly, and all feature masks remain zero for every model.
inline FeatureConfiguration featureDefaultsForVehicle(uint8_t vehicle) {
  FeatureConfiguration c;
  if (!vehicleProfileValid(vehicle)) return c;
  c.vehicle = vehicle;
  c.topology = vehicleProfileDefaultTopology(vehicle);
  c.turnSignal = vehicleProfileDefaultTurn(vehicle);
  if (vehicle == VEHICLE_MODEL_YL) {
    c.buses[0] = 2; c.buses[1] = 0; c.buses[2] = 1;
  }
  return c;
}
inline uint8_t featureLogicalBus(const FeatureConfiguration& c, uint8_t physical) {
  if (!featureConfigurationShapeValid(c)) return 0xff;
  for (uint8_t logical = 0; logical < 3; ++logical)
    if (c.buses[logical] == physical) return logical;
  return 0xff;
}
}
