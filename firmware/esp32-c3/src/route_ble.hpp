// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Arduino.h>
class NimBLEAdvertisedDevice;
namespace route_ble {
bool load();
bool configured();
bool pending();
bool schedule(const String& vin,bool forget);
String stateJson(bool editable,bool buttons);
void appendStatus(String& status,bool requested);
void suspend(bool value);
// The serialized BLE worker owns scanning, crypto, key storage and GATT.
void command(const char* vin,bool forget);
bool needsRadio();
void idle();
void releaseRadio();
void step(bool radio);
void shutdown();
void advertisement(const NimBLEAdvertisedDevice* device);
}
