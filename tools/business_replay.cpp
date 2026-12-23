// SPDX-License-Identifier: GPL-3.0-or-later
#include "tesla_port/business_runtime.hpp"
#include <charconv>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
using namespace tesla_port;
static uint32_t number(const std::string& s,int base=10){uint32_t v=0;auto p=std::from_chars(s.data(),s.data()+s.size(),v,base);if(s.empty()||p.ec!=std::errc{}||p.ptr!=s.data()+s.size())throw std::runtime_error("invalid integer");return v;}
int main(int argc,char** argv){try{
  if(argc!=2||std::string(argv[1]).size()!=2*kBusinessSettingsSize)throw std::runtime_error("expected fixed settings hex");
  const std::string hex=argv[1];uint8_t data[kBusinessSettingsSize];for(size_t n=0;n<sizeof(data);++n)data[n]=number(hex.substr(2*n,2),16);
  BusinessSettings settings;BusinessRuntime runtime;if(!readBusinessSettings(data,sizeof(data),settings)||!runtime.configure(settings,0))throw std::runtime_error("invalid settings");
  bool seen=false;uint32_t previous=0;std::string line;
  while(std::getline(std::cin,line)){
    if(line.size()>256)throw std::runtime_error("input too long");
    std::istringstream input(line);std::string s[7],extra;
    for(auto& token:s)if(!(input>>token))throw std::runtime_error("incomplete frame");
    uint32_t observedAt=number(s[0]);
    if(input>>extra){observedAt=number(extra);if(input>>extra)throw std::runtime_error("extra frame field");}
    CanFrame f;f.timestampMs=number(s[0]);const auto bus=number(s[1]),flags=number(s[3]),dlc=number(s[4]);if(bus>2||flags>3||dlc>8)throw std::runtime_error("frame bounds");
    f.bus=bus;f.id=number(s[2]);f.flags=flags;f.dlc=dlc;f.epoch=number(s[5]);if(s[6]=="-")s[6].clear();if(s[6].size()!=2*f.dlc)throw std::runtime_error("DLC/data mismatch");
    for(unsigned n=0;n<f.dlc;++n)f.data[n]=number(s[6].substr(2*n,2),16);
    if(!validFrame(f)||!f.epoch)throw std::runtime_error("invalid frame");
    if(seen&&uint32_t(observedAt-previous)>0x7fffffffu)runtime.invalidate(observedAt);
    previous=observedAt;seen=true;
    runtime.observe(f,observedAt);runtime.service(observedAt);const auto p=businessSnapshotPacket(runtime.snapshot(observedAt),0);static const char digits[]="0123456789abcdef";
    std::string output;output.reserve(2*p.size);for(size_t n=0;n<p.size;++n){output+=digits[p.payload[n]>>4];output+=digits[p.payload[n]&15];}std::cout<<output<<'\n';
  }
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
