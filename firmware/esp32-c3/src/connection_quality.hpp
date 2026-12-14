// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <cstdint>

// Wi-Fi events are delivered serially on a different task. Count a loss
// only after an IP lease, not every failed attempt to rejoin the network.
struct StationQuality {
  std::atomic<uint32_t> losses{0},lastLoss{0};
  std::atomic<unsigned> reason{0};
  bool hadIp=false; // event task only
  void acquired(){hadIp=true;}
  void disconnected(uint32_t now,unsigned code){
    if(!hadIp)return;
    hadIp=false;
    lastLoss=now;reason=code;++losses;
  }
};

// Observed by the UART reader, independent of browser activity. A long
// pause in the C3 loop can also delay decoding a valid RP status.
struct StatusQuality {
  uint32_t gaps=0,lastGap=0,longest=0;
  bool overdue=false;
  void observe(uint32_t now,uint32_t previous,uint32_t limit){
    const uint32_t age=now-previous;
    if(age>longest)longest=age;
    if(!overdue && age>limit){
      overdue=true;lastGap=previous+limit;++gaps;
    }
  }
  void received(){overdue=false;}
};
