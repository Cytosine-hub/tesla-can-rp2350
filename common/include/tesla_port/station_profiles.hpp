// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstring>
#include "tesla_port/text_validation.hpp"
namespace tesla_port {
struct StationProfile { char ssid[33]{}; char password[64]{}; };
struct StationProfiles {
  uint8_t version=1, count=0, enabled=0, preferred=0;
  StationProfile entries[3]{};
  int find(const char* name) const {
    for (unsigned i=0;i<count && i<3;++i) if (!std::strcmp(entries[i].ssid,name)) return int(i);
    return -1;
  }
  static bool validEntry(const StationProfile& e) {
    if (e.ssid[32] || e.password[63]) return false;
    const auto n=std::strlen(e.ssid), p=std::strlen(e.password);
    if (!n || !validUtf8Label(e.ssid,n) || (p && p<8)) return false;
    for(unsigned i=0;i<p;++i) if(uint8_t(e.password[i])<32 || uint8_t(e.password[i])>126) return false;
    return true;
  }
  bool valid() const {
    if(version!=1 || count>3 || enabled>1 || (count ? preferred>=count : (preferred || enabled))) return false;
    for(unsigned i=0;i<count;++i) {
      if(!validEntry(entries[i])) return false;
      for(unsigned k=0;k<i;++k) if(!std::strcmp(entries[i].ssid,entries[k].ssid)) return false;
    }
    return true;
  }
  bool put(const StationProfile& entry) {
    if(!validEntry(entry)) return false;
    int index=find(entry.ssid);
    if(index<0) { if(count==3) return false; index=count++; }
    entries[index]=entry; preferred=uint8_t(index); enabled=1; return true;
  }
  bool erase(const char* name) {
    const int index=find(name); if(index<0) return false;
    for(unsigned i=unsigned(index);i+1<count;++i) entries[i]=entries[i+1];
    entries[--count]={};
    if(preferred>index) --preferred;
    else if(preferred==index) preferred=0;
    if(!count) enabled=0;
    return true;
  }
};
static_assert(sizeof(StationProfiles)==295,"Stable NVS profile layout");
}
