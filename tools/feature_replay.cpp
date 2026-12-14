// SPDX-License-Identifier: GPL-3.0-or-later
#include "tesla_port/feature_preview.hpp"
#include <charconv>
#include <iostream>
#include <sstream>
#include <string>
#include <stdexcept>

static uint32_t number(const std::string& s, int base = 10) {
  uint32_t value = 0;
  const auto parsed = std::from_chars(s.data(), s.data()+s.size(), value, base);
  if (s.empty() || parsed.ec != std::errc{} || parsed.ptr != s.data()+s.size())
    throw std::runtime_error("invalid integer");
  return value;
}
int main(int argc, char** argv) {
  using namespace tesla_port;
  try {
    if (argc != 9) throw std::runtime_error("expected model turn busA busB extra preview delayMs stabilizationSeconds");
    uint32_t a[8]; for (unsigned n = 0; n < 8; ++n) a[n] = number(argv[n+1]);
    if (a[0]>255 || a[1]>255 || a[2]>2 || a[3]>2 || a[4]>2 || a[5]>1 || a[7]>255)
      throw std::runtime_error("configuration out of range");
    auto config = featureDefaultsForVehicle(uint8_t(a[0])); config.turnSignal = uint8_t(a[1]);
    for (unsigned n = 0; n < 3; ++n) config.buses[n] = uint8_t(a[n+2]);
    config.preview = a[5] ? featureBit(Feature::AutoBlinker) : 0;
    AutoBlinkerPreview runtime;
    if (!runtime.configure(config, a[6], uint8_t(a[7]))) throw std::runtime_error("invalid vehicle configuration");
    std::string line; uint32_t previous = 0; bool seen = false;
    while (std::getline(std::cin, line)) {
      if (line.size()>256) throw std::runtime_error("input line too long");
      std::istringstream input(line); std::string s[7], extra;
      for (auto& token : s) if (!(input>>token)) throw std::runtime_error("incomplete frame");
      if (input>>extra) throw std::runtime_error("unexpected frame field");
      CanFrame f; f.timestampMs = number(s[0]);
      const uint32_t bus=number(s[1]), flags=number(s[3]), dlc=number(s[4]);
      if (bus>2 || flags>3 || dlc>8) throw std::runtime_error("frame out of range");
      f.bus=uint8_t(bus); f.id=number(s[2]); f.flags=uint8_t(flags); f.dlc=uint8_t(dlc); f.epoch=number(s[5]);
      if (s[6]=="-") s[6].clear();
      if (s[6].size()!=2*f.dlc) throw std::runtime_error("DLC/data mismatch");
      for (unsigned n=0;n<f.dlc;++n) f.data[n]=uint8_t(number(s[6].substr(n*2,2),16));
      if (!validFrame(f)) throw std::runtime_error("invalid CAN frame");
      const bool reset=seen && uint32_t(f.timestampMs-previous)>0x7fffffffu;
      if (reset) runtime.invalidate();
      previous=f.timestampMs;seen=true;
      runtime.observe(f); const auto decision=runtime.service(f.timestampMs);
      std::cout<<"{\"timestamp_ms\":"<<f.timestampMs<<",\"preview\":"<<(runtime.enabled()?"true":"false")
          <<",\"session_reset\":"<<(reset?"true":"false")<<",\"ap_fresh\":"<<(runtime.apFresh(f.timestampMs)?"true":"false")
          <<",\"noa_phase\":"<<unsigned(runtime.noaPhase(f.timestampMs))<<",\"armed\":"<<(runtime.plannerStatus().armed?"true":"false")
          <<",\"would_signal\":"<<unsigned(decision.direction)<<",\"token\":"<<decision.token<<"}"<<std::endl;
    }
  } catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
}
