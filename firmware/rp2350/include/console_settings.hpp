// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "tesla_port/advanced_settings.hpp"
#include "tesla_port/business_settings.hpp"
#include "tesla_port/model.hpp"
#include "tesla_port/service_wake.hpp"

namespace console {
using namespace tesla_port;

struct CanSettings {
  Mode modes[kBusCount]{Mode::Vehicle, Mode::Vehicle, Mode::Vehicle};
  uint32_t bitrates[kBusCount]{500000, 500000, 500000};
  bool silent = false;

  void setSilent(bool enabled) {
    silent = enabled;
    for (auto& mode : modes)
      if (mode != Mode::Disabled) mode = enabled ? Mode::Silent : Mode::Vehicle;
  }
};

struct Settings {
  CanSettings can;
  BusinessSettings business;
  AdvancedSettings advanced;
  ServiceRestoreCache serviceCache;
  Profile profile = Profile::Automatic;
  bool capture = false, journal = false, logger = false, research = false;
  bool businessConfigured = false;  // Also prevents replay of legacy C3 settings.
  uint8_t loggerMask = 7, researchMode = 0, researchBus = 0;
  uint16_t researchPre = 2000, researchPost = 5000;
};

// Core0 only. The two sectors are shared by the USB and A/B boot profiles.
Settings load();
bool save(const Settings& settings);
}
