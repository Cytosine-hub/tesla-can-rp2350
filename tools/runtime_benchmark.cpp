// SPDX-License-Identifier: GPL-3.0-or-later
// Native-only, deterministic, no transport or hardware. Build with -O2.
// Compare medians on the same host; elapsed times are not MCU percentages.
#include "tesla_port/business_runtime.hpp"
#include "tesla_port/research_capture.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>

using namespace tesla_port;
using Clock=std::chrono::steady_clock;

template<typename Work> static void measure(const char* name,size_t count,Work work){
  double samples[7];
  uint32_t expected=0;
  for(unsigned run=0;run<8;++run){
    const auto begin=Clock::now();
    const auto digest=work(count);
    const auto elapsed=std::chrono::duration<double,std::nano>(Clock::now()-begin).count();
    if(!run){expected=digest;continue;}
    if(expected!=digest)std::abort();
    samples[run-1]=elapsed/count;
  }
  std::sort(samples,samples+7);
  std::printf("%-20s %10.2f ns/op  %08x\n",name,samples[3],expected);
}
static uint32_t crcWork(size_t count){
  uint8_t data[254]{};
  uint32_t digest=1;
  for(size_t n=0;n<count;++n){
    put32(data,digest);
    digest=crc32(data,sizeof(data));
  }
  return digest;
}
static uint32_t snapshots(size_t count){
  ResearchCapture<512,2048> capture;
  if(!capture.start(ResearchMode::Snapshot,0))std::abort();
  CanFrame frame;
  frame.dlc=8;frame.epoch=1;
  for(unsigned n=0;n<96;++n){
    frame.bus=n%3;frame.id=(n*37)%2048;
    capture.observe(frame,0);
  }
  for(size_t n=1;n<=count;++n)capture.service(n*500);
  if(!capture.mark(2,count*500))std::abort();
  capture.stop();
  Packet page;
  uint32_t digest=0;
  const auto status=capture.status();
  for(unsigned index=0;index<status.stored;index+=8){
    if(!capture.page(status.session,index,1,page))std::abort();
    digest=digest*31+crc32(page.payload,page.size);
  }
  return digest;
}
static uint32_t replay(size_t count,uint32_t mask){
  BusinessRuntime runtime;
  BusinessSettings settings;
  settings[BusinessField::Vehicle]=4;
  settings[BusinessField::Turn]=2;
  settings[BusinessField::ContinuousMethod]=2;
  settings[BusinessField::PreviewMask]=mask;
  if(!runtime.configure(settings,0)||runtime.execution())std::abort();
  CanFrame frame;frame.epoch=1;frame.dlc=8;
  constexpr uint32_t ids[]={0x118,0x257,0x399,0x301,0x332,0x3fd,0x293,0x331,0x247,0x321,0x100};
  uint32_t digest=1;
  for(size_t n=0;n<count;++n){
    const uint32_t now=n/4;
    frame.timestampMs=now;frame.bus=n%3;
    frame.id=ids[n%(sizeof(ids)/sizeof(*ids))];
    put32(frame.data,n*2654435761u);
    runtime.observe(frame,now);
    runtime.service(now);
    if(!(n%1000)){
      const Packet p=businessSnapshotPacket(runtime.snapshot(now),0);
      digest=digest*31+crc32(p.payload,p.size);
    }
  }
  return digest;
}
int main(){
  measure("crc-254",20000,crcWork);
  measure("snapshot-96",5000,snapshots);
  measure("highland-idle",200000,[](size_t count){return replay(count,0);});
  measure("highland-home",200000,[](size_t count){
    return replay(count,featureBit(Feature::AutoLaneChange)|featureBit(Feature::Tlssc)|
                        featureBit(Feature::ServiceSettings)|featureBit(Feature::AutoBlinker));
  });
  measure("highland-all",100000,[](size_t count){return replay(count,kBusinessPreviewMask);});
}
