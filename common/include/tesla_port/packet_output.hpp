// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "protocol.hpp"

namespace tesla_port {
// Single owner (core0). Never publish a partially encoded packet. A transport
// may accept less than the contiguous span, including zero under backpressure.
template<size_t Capacity> class PacketOutput {
 public:
  static_assert(Capacity>=kWireCapacity && !(Capacity&(Capacity-1)));

  bool enqueue(const Packet& packet) {
    uint8_t wire[kWireCapacity];
    const size_t size=encodePacket(packet,wire,sizeof(wire));
    if(!size || size>available())return false;
    const size_t begin=head_%Capacity, room=Capacity-begin;
    const size_t first=size<room?size:room;
    std::memcpy(bytes_+begin,wire,first);
    if(first<size)std::memcpy(bytes_,wire+first,size-first);
    head_+=size;
    return true;
  }
  size_t available()const{return Capacity-uint32_t(head_-tail_);}
  bool empty()const{return head_==tail_;}
  const uint8_t* data()const{return bytes_+tail_%Capacity;}
  void clear(){tail_=head_;}
  template<class Writer> size_t drain(size_t budget,Writer write) {
    size_t sent=0;
    while(!empty() && sent<budget) {
      size_t span=Capacity-tail_%Capacity;
      if(span>uint32_t(head_-tail_))span=uint32_t(head_-tail_);
      if(span>budget-sent)span=budget-sent;
      const size_t written=write(data(),span);
      if(written>span)break;
      tail_+=written;sent+=written;
      if(written<span)break;
    }
    return sent;
  }
 private:
  uint8_t bytes_[Capacity]{};
  uint32_t head_=0,tail_=0;
};
}  // namespace tesla_port
