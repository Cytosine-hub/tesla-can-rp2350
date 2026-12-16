// SPDX-License-Identifier: GPL-3.0-or-later
#include <WiFi.h>
#include <esp_arduino_version.h>

// WiFiGeneric.cpp calls WiFi.begin() once after the first failure even with
// auto-reconnect disabled. Only the scheduler's explicit begin(ssid, key)
// should start a connection. The pinned SDK is left unmodified.
static_assert(ESP_ARDUINO_VERSION == ESP_ARDUINO_VERSION_VAL(2,0,17),
              "Recheck the WiFiSTAClass::begin() retry on SDK update");
extern "C" wl_status_t __wrap__ZN12WiFiSTAClass5beginEv(WiFiSTAClass*) {
  return WL_DISCONNECTED;
}
