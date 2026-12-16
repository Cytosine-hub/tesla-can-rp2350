// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <esp_wifi.h>

// Owned by the Arduino loop. Only override station modem sleep while an
// instrument is reading data. ESP32-C3 needs modem sleep for BLE coexistence.
class DashboardPower {
 public:
  void request(uint32_t now){last_=now;requested_=true;}
  bool active()const{return active_;}

  bool restore(){
    if(!active_)return true;
    if(esp_wifi_set_ps(previous_)!=ESP_OK)return false;
    active_=false;
    return true;
  }

  void service(uint32_t now,bool stationOnly,bool radioBusy){
    if(requested_ && uint32_t(now-last_)>=3000)requested_=false;
    if(!requested_ || !stationOnly || radioBusy){
      restore();
      return;
    }
    if(active_)return;
    // Use a temporary driver override. Never change the saved network or
    // the Arduino default that is reapplied when Wi-Fi starts again.
    if(esp_wifi_get_ps(&previous_)==ESP_OK && previous_!=WIFI_PS_NONE)
      active_=esp_wifi_set_ps(WIFI_PS_NONE)==ESP_OK;
    if(!active_)requested_=false;
  }

 private:
  uint32_t last_=0;
  wifi_ps_type_t previous_=WIFI_PS_MIN_MODEM;
  bool requested_=false,active_=false;
};
inline DashboardPower dashboardPower;
