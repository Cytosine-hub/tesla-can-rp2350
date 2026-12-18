// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Adapted from P4-CAN PR #27, commit 73edca193fd98e42201863d666bd5482dd33e42e.
// Core0 owns this state. No allocation or bus calls occur on the CAN core.
#include "model.hpp"
#include <memory>
#include <new>
#include <cstdlib>
namespace tesla_port {
inline uint8_t serviceRestoreByte(uint8_t original,uint8_t mode){
  switch(mode){
    case 1:return uint8_t((original&0xc0u)|0x12u);
    case 2:return uint8_t((original&0xf8u)|3u);
    case 3:return uint8_t((original&0xf8u)|2u);
    default:return uint8_t((original&0xc0u)|0x1bu);
  }
}
// Records are allocated only by an explicit diagnostic request. Thirty seconds
// of capture, then a frozen export, with automatic reclamation after two minutes.
class ServiceRestoreLog {
 public:
  struct Entry{uint32_t at=0,epoch=0;uint8_t data[6]{},bus=0,reserved=0;};
  static_assert(sizeof(Entry)==16,"bounded service record");
  bool start(uint32_t now){
    expire(now);if(entries_)return false;
    void* memory=std::malloc(sizeof(Storage));
    if(!memory)return false;
    entries_.reset(new(memory) Storage);
    started_=now;count_=head_=0;recording_=true;return true;
  }
  void release(){entries_.reset();count_=head_=0;recording_=false;}
  void freeze(){recording_=false;}
  void expire(uint32_t now){if(!entries_)return;const auto age=uint32_t(now-started_);if(age>=120000)release();else if(age>=30000)freeze();}
  bool allocated()const{return bool(entries_);}
  bool recording()const{return recording_;}
  uint8_t count()const{return count_;}
  void observe(const CanFrame& f,uint32_t now){
    if(!recording_)return;
    expire(now);if(!recording_)return;
    auto& e=entries_->rows[(head_+count_)%64];e.at=f.timestampMs;e.epoch=f.epoch;e.bus=f.bus;std::memcpy(e.data,f.data,6);
    if(count_<64)++count_;else head_=(head_+1)%64;
  }
  Packet page(uint32_t boot,uint32_t index,uint16_t sequence)const{
    Packet p;p.type=PacketType::SystemState;p.sequence=sequence;
    if(index>count_)return p;
    const uint8_t count=uint8_t(count_-index>8?8:count_-index);
    p.size=20+16*count;auto* d=p.payload;d[0]=1;d[1]=4;d[2]=count;d[3]=16;
    put32(d+4,boot);put32(d+8,index);put32(d+12,count_);d[16]=recording_|(bool(entries_)<<1);
    for(unsigned n=0;n<count;++n){const auto& e=entries_->rows[(head_+index+n)%64];auto* r=d+20+16*n;
      put32(r,e.at);put32(r+4,e.epoch);std::memcpy(r+8,e.data,6);r[14]=e.bus;}
    return p;
  }
 private:
  struct Storage{Entry rows[64];};
  struct Free{void operator()(Storage* p)const{p->~Storage();std::free(p);}};
  // Checked malloc with placement construction avoids linking the exception
  // runtime pulled in by the RP2350 toolchain's nothrow new[] implementation.
  std::unique_ptr<Storage,Free> entries_{};uint32_t started_=0;uint8_t count_=0,head_=0;bool recording_=false;
};
}
