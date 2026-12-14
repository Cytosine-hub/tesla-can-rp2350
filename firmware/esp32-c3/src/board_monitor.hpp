// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include "esp_system.h"
#include "tesla_port/board_health.hpp"
#include "tesla_port/model.hpp"

// All methods run on the C3 loop task. No NVS operations in the UART decoder.
class BoardMonitor {
  tesla_port::BootCounts boots{};
  tesla_port::BoardHealth health{};
  uint32_t healthAt=0, previous=0, longest=0, slowAt=0, stalls=0;
  uint32_t lastSave=0, lastTemp=0, rpChangedAt=0;
  float temperature=NAN;
  bool dirty=false, available=false;
  static constexpr auto space="port-health";
  void save(){
    lastSave=millis();
    Preferences p;
    if(!p.begin(space,false))return;
    if(p.putBytes("boots",&boots,sizeof boots)==sizeof boots)dirty=false;
    p.end();
  }
 public:
  void begin(){
    Preferences p;
    if(!p.begin(space,false))return;
    const bool first=!p.isKey("boots");
    available=first||(p.getBytesLength("boots")==sizeof boots&&
                      p.getBytes("boots",&boots,sizeof boots)==sizeof boots);
    p.end();
    if(!available)return;
    if(!first&&boots.c3!=UINT32_MAX)++boots.c3;
    dirty=true;save();
  }
  void observe(uint32_t boot){
    const auto previousBoot=boots.lastRp;
    if(boots.observe(boot)){
      if(previousBoot)rpChangedAt=millis();
      health={};
      dirty=true;
    }
  }
  void sample(const tesla_port::Packet& p,const tesla_port::Status& status,uint32_t now){
    if(tesla_port::readHealth(p,status.bootId,status.uptimeMs,health))healthAt=now;
  }
  void loop(uint32_t now,bool maintenance){
    if(previous){
      const uint32_t gap=now-previous;
      if(gap>longest)longest=gap;
      if(gap>=500){slowAt=previous;++stalls;}
    }
    previous=now;
    // Persist only on a boot change. Coalesce repeated brownouts, never
    // write in the OTA window, and bound retries after storage failures.
    if(available&&dirty&&!maintenance&&now-lastSave>=5000)save();
  }
  void append(String& json,const tesla_port::Status& status,uint32_t statusAt,bool seen){
    const uint32_t now=millis();
    if(!lastTemp||now-lastTemp>=4000){
      lastTemp=now;
      temperature=temperatureRead();
    }
    json+=",\"heap_size\":";json+=ESP.getHeapSize();
    json+=",\"mhz\":";json+=getCpuFrequencyMhz();
    json+=",\"reset_reason\":";json+=int(esp_reset_reason());
    json+=",\"max_loop_ms\":";json+=longest;
    json+=",\"loop_stalls\":";json+=stalls;
    json+=",\"last_stall_ms\":";json+=slowAt;
    if(isfinite(temperature)&&temperature>=-10&&temperature<=80){
      json+=",\"temp_c\":";json+=String(temperature,1);
    }
    if(available){
      json+=",\"restarts\":";json+=boots.c3;
      if(boots.lastRp){json+=",\"rp_restarts\":";json+=boots.rp;}
      json+=",\"counts_pending\":";json+=dirty?"true":"false";
    }
    if(rpChangedAt){json+=",\"rp_change_seen_ms\":";json+=rpChangedAt;}
    if(!seen)return;
    uint32_t dropped=0;
    for(const auto& bus:status.buses)dropped+=bus.dropped;
    json+=",\"rp_status_age_ms\":";json+=now-statusAt;
    json+=",\"rp_uptime_ms\":";json+=status.uptimeMs;
    json+=",\"rp_dropped\":";json+=dropped;
    json+=",\"rp_decode_errors\":";json+=status.linkErrors;
    const auto& h=health;
    if(!h.boot||h.boot!=status.bootId)return;
    json+=",\"rp_health\":{\"age_ms\":";json+=now-healthAt;
    json+=",\"heap_size\":";json+=h.heapSize;
    json+=",\"free_heap\":";json+=h.freeHeap;
    json+=",\"mhz\":";json+=h.mhz;
    json+=",\"reset_reason\":";json+=int(h.reset);
    if(h.temperature!=INT16_MIN){json+=",\"temp_c\":";json+=String(h.temperature/10.0f,1);}
    json+=",\"core0_ms\":";json+=h.core0Gap;
    json+=",\"core1_ms\":";json+=h.core1Gap;
    if(h.snapshotAge!=UINT32_MAX){json+=",\"snapshot_ms\":";json+=h.snapshotAge;}
    json+=",\"port_restarts\":";json+=h.portRestarts;
    json+=",\"service_enabled\":";json+=h.service?"true":"false";
    json+=",\"execution\":";json+=h.execution?"true":"false";
    json+=",\"service_changes\":";json+=h.changes;
    json+=",\"service_matched\":";json+=h.matched;
    json+=",\"service_proposed\":";json+=h.proposed;
    json+=",\"service_queued\":";json+=h.queued;
    json+=",\"service_completed\":";json+=h.completed;
    json+='}';
  }
};
