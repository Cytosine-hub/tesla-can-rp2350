// SPDX-License-Identifier: GPL-3.0-or-later
#include "tesla_port/torque_preview.hpp"
#include <cassert>
#include <iostream>
using namespace tesla_port;
static CanFrame frame(uint32_t id,uint8_t bus,uint32_t now){CanFrame f;f.id=id;f.bus=bus;f.timestampMs=now;f.epoch=1;f.dlc=8;return f;}
static void checksum(CanFrame& f){unsigned sum=0x73;for(unsigned n=0;n<7;++n)sum+=f.data[n];f.data[7]=sum;}
static CanFrame stock(uint32_t now){auto f=frame(0x370,2,now);f.data[2]=8;f.data[3]=2;f.data[6]=0xa0;checksum(f);return f;}
static TorquePreviewOptions options(bool enable=true,TorqueMode mode=TorqueMode::A){TorquePreviewOptions o;o.config=featureDefaultsForVehicle(4);o.config.turnSignal=2;o.config.preview=enable?featureBit(Feature::NagTorque):0;o.mode=mode;return o;}
static void warm(TorquePreview& p,uint32_t now=15000){auto f=frame(0x123,2,now);for(unsigned n=0;n<1001;++n)p.evaluate(f,now);f=frame(0x399,1,now);f.data[0]=5;p.evaluate(f,now);f=frame(0x257,2,now);f.data[1]=(600&15)<<4;f.data[2]=600>>4;p.evaluate(f,now);}
int main(){
  TorquePreview p;assert(p.configure(options(false)));warm(p);assert(!p.evaluate(stock(15000),15000).valid);assert(p.skip()==NAG_SKIP_DISABLED);
  assert(p.configure(options()));warm(p,100);assert(!p.evaluate(stock(100),100).valid);assert(p.skip()==NAG_SKIP_BOOT_DELAY);
  warm(p);auto first=p.evaluate(stock(15000),15000);assert(first.valid);
  assert(first.frame.data[2]==8&&first.frame.data[3]==0xb6&&(first.frame.data[4]&0x40)&&first.frame.data[6]==0xa1);
  auto expected=first.frame;checksum(expected);assert(expected.data[7]==first.frame.data[7]);
  assert(p.reportVirtualResult(first,true,15000));auto echo=first.frame;echo.timestampMs=15001;
  assert(!p.evaluate(echo,15001).valid);assert(p.skip()==NAG_SKIP_SELF_FRAME);
  auto f=stock(15010);f.data[4]=0x80;checksum(f);assert(!p.evaluate(f,15010).valid);assert(p.skip()==NAG_SKIP_HANDS_ON);
  assert(!p.evaluate(stock(17000),17000).valid);assert(p.skip()==NAG_SKIP_AP_INVALID);
  assert(p.configure(options(true,TorqueMode::B)));warm(p);first=p.evaluate(stock(15000),15000);assert(first.valid);p.reportVirtualResult(first,true,15000);
  f=frame(0x399,1,16100);f.data[0]=5;p.evaluate(f,16100);assert(!p.evaluate(stock(16100),16100).valid);assert(p.skip()==NAG_SKIP_DECISION);
  // AP engagement starts a new B burst even if the preceding cycle was paused.
  f=frame(0x399,1,16101);f.data[0]=1;p.evaluate(f,16101);
  f.timestampMs=16102;f.data[0]=5;p.evaluate(f,16102);
  auto restarted=p.evaluate(stock(16102),16102);assert(restarted.valid);p.reportVirtualResult(restarted,true,16102);
  assert(p.configure(options(true,TorqueMode::C)));warm(p);uint16_t previous=0x8a7;
  for(uint32_t now=15000;now<17000;now+=200){f=frame(0x399,1,now);f.data[0]=5;p.evaluate(f,now);auto d=p.evaluate(stock(now),now);assert(d.valid);
    const uint16_t raw=((d.frame.data[2]&15)<<8)|d.frame.data[3];assert(raw>=0x898&&raw<=0x8b6&&unsigned(raw>previous?raw-previous:previous-raw)<=15);previous=raw;p.reportVirtualResult(d,true,now);}
  assert(p.configure(options(true,TorqueMode::H)));warm(p);
  bool produced=false;for(uint32_t now=15000;now<16000;now+=40){f=frame(0x399,1,now);f.data[0]=5;p.evaluate(f,now);f=frame(0x257,2,now);f.data[1]=(600&15)<<4;f.data[2]=600>>4;p.evaluate(f,now);
    auto d=p.evaluate(stock(now),now);if(d.valid){produced=true;assert((d.frame.data[4]>>6)<=2);p.reportVirtualResult(d,true,now);}}
  assert(produced&&p.hState().base.eventValid);
  // Back-to-back OFF/ON without a 0x370 between them must discard the H event.
  auto pendingH=p.evaluate(stock(15961),15961);assert(pendingH.valid);
  const auto before=p.revocation();
  f=frame(0x399,1,15962);f.data[0]=1;p.evaluate(f,15962);
  assert(!p.hState().base.eventValid&&p.hState().base.phase==MH_IDLE&&p.revocation()!=before);
  assert(!p.reportVirtualResult(pendingH,true,15962));
  f.timestampMs=15963;f.data[0]=5;p.evaluate(f,15963);assert(!p.hState().base.eventValid);
  assert(!p.evaluate(stock(15964),15964).valid); // movement must be confirmed again
  const uint32_t resumed=15964+options(true,TorqueMode::H).h.base.moveConfirmMs;
  warm(p,resumed);auto newH=p.evaluate(stock(resumed),resumed);
  assert(newH.valid&&p.hState().base.sessionStartMs==resumed);p.reportVirtualResult(newH,true,resumed);
  f=frame(0x123,2,16000);f.epoch=2;p.evaluate(f,16000);assert(!p.reportVirtualResult(first,true,16000));
  assert(!p.evaluate(stock(16000),16000).valid);assert(p.skip()==NAG_SKIP_BOOT_DELAY);
  auto bad=options();bad.handsOnPercent=101;assert(!p.configure(bad));
  std::cout<<"Torque A/B/C/H: default-off, warmup, route, CRC, self echo, phase, bounded walk, HO limit and recovery passed\n";
}
