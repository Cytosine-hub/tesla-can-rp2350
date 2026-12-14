// SPDX-License-Identifier: GPL-3.0-or-later
#include "tesla_port/tlssc_preview.hpp"
#include <cassert>
#include <iostream>
using namespace tesla_port;
static CanFrame frame(uint32_t id=0x3fd){CanFrame f;f.id=id;f.bus=1;f.dlc=8;f.epoch=1;f.timestampMs=100;f.data[7]=0x80;return f;}
int main(){
  TlsscPreview p;FramePolicyContext c{100,100,0,5,true,false};auto f=frame();assert(!p.evaluate(f,c).valid);
  TlsscPreviewOptions o;o.config=featureDefaultsForVehicle(4);o.config.turnSignal=2;o.config.preview=featureBit(Feature::Tlssc)|featureBit(Feature::FsdSettings);o.fsdValue=true;
  assert(p.configure(o));auto on=p.evaluate(f,c);assert(on.valid&&on.inject&&!on.clear);
  assert(on.features==(featureBit(Feature::Tlssc)|featureBit(Feature::FsdSettings)));
  assert(on.frame.data[4]==0xc0&&on.frame.data[5]==0x40);assert(!p.evaluate(f,c).valid);
  assert(p.reportVirtualResult(on,false,100));assert(!p.cleanupOwed());
  on=p.evaluate(f,c);assert(p.reportVirtualResult(on,true,100));assert(p.cleanupOwed());
  o.config.preview=0;assert(p.configure(o));auto clear=p.evaluate(f,c);assert(clear.valid&&clear.clear&&clear.frame.data[4]==0);
  assert(p.reportVirtualResult(clear,false,100));assert(p.cleanupOwed());clear=p.evaluate(f,c);
  assert(p.reportVirtualResult(clear,true,100));assert(!p.cleanupOwed()&&!p.evaluate(f,c).valid);
  o.config.preview=featureBit(Feature::Tlssc);o.highwayGate=true;assert(p.configure(o));
  auto road=frame(0x238);road.data[3]=0x10;road.data[4]=0x20;p.evaluate(road,c);p.evaluate(road,c);
  assert(!p.evaluate(f,c).valid);road.data[4]=0;p.evaluate(road,c);assert(!p.evaluate(f,c).valid);p.evaluate(road,c);
  on=p.evaluate(f,c);assert(on.valid);assert(p.reportVirtualResult(on,true,100));
  auto stale=c;stale.now=1700;f.timestampMs=1700;clear=p.evaluate(f,stale);assert(clear.valid&&clear.clear);p.reportVirtualResult(clear,true,1700);
  o.blockNoa=true;assert(p.configure(o));f.timestampMs=100;assert(!p.evaluate(f,c).valid);
  c.apState=3;on=p.evaluate(f,c);assert(on.valid);p.reportVirtualResult(on,true,100);
  p.invalidate();assert(!p.cleanupOwed());assert(!p.reportVirtualResult(on,true,100));
  auto bad=o;bad.config.preview=featureBit(Feature::S3xyBle);assert(!p.configure(bad));
  std::cout<<"TLSSC/FSD: default-off, same-frame composition, virtual clear obligation, failure, highway hysteresis and AP expiry passed\n";
}
