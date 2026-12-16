// SPDX-License-Identifier: GPL-3.0-or-later
// Compile the complete imported platform-free policy layer for the real target.
// No actuator is connected by this translation unit.
#include "tesla_port/upstream_logic.hpp"
#include "tesla_port/feature_config.hpp"
#include "tesla_port/vehicle_config.hpp"
#include "tesla_port/auto_blinker_planner.hpp"
#include "tesla_port/feature_preview.hpp"
#include "tesla_port/frame_policy.hpp"
#include "tesla_port/continuous_ap_preview.hpp"
#include "tesla_port/settings_policy.hpp"
#include "tesla_port/lighting_preview.hpp"
#include "tesla_port/r79_preview.hpp"
#include "tesla_port/preheat_preview.hpp"
#include "tesla_port/shift_preview.hpp"
#include "tesla_port/torque_preview.hpp"
#include "tesla_port/tlssc_preview.hpp"
static_assert(tesla_port::kIntegratedActuators == 0, "No unvalidated actuator may become live");
static_assert(tesla_port::FeatureConfiguration{}.requested == 0, "Features default off");
