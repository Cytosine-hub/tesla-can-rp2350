// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

// A single RP query cadence per resource, shared across HTTP clients. The
// editors request configuration every 2 s. Allow a little scheduling jitter
// before expiring interest. Never resurrect a lease after millis() wraps.
class SnapshotPoll {
 public:
  void request(uint32_t now){active_=true;requestedAt_=now;}
  void invalidate(){queried_=false;}
  bool due(uint32_t now,bool background){
    if(active_ && uint32_t(now-requestedAt_)>=2600)active_=false;
    if(!active_ && !background)return false;
    if(queried_ && uint32_t(now-queriedAt_)<1000)return false;
    queried_=true;
    queriedAt_=now;
    return true;
  }
 private:
  uint32_t requestedAt_=0,queriedAt_=0;
  bool active_=false,queried_=false;
};
