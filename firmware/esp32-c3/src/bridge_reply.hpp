// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "tesla_port/research_model.hpp"
#include "tesla_port/system_model.hpp"
#include "tesla_port/telemetry.hpp"
#include "tesla_port/update_model.hpp"

namespace tesla_port {
// The synchronous HTTP server and the BLE action pump run on the same loop.
// They can have only one command in flight. Background snapshots have their
// own sequence gates and must never satisfy or overwrite this reply.
class BridgeReply {
 public:
  void begin(uint16_t sequence,uint32_t boot,PacketType expected){
    sequence_=sequence;
    boot_=boot;
    expected_=expected;
    waiting_=true;
    acknowledged=received=false;
    code=ResultCode::Invalid;
  }
  void cancel(){
    waiting_=acknowledged=received=false;
    code=ResultCode::Invalid;
  }
  void accept(const Packet& p){
    if(!waiting_||p.sequence!=sequence_)return;
    if(p.type==PacketType::Result){
      if(!acknowledged && p.size==1 && p.payload[0]<=uint8_t(ResultCode::StorageError)){
        code=ResultCode(p.payload[0]);
        acknowledged=true;
      }
      return;
    }
    if(received||p.type!=expected_)return;
    switch(expected_){
      case PacketType::SystemState:
        if(!systemResponseValid(p)||get32(p.payload+4)!=boot_)return;
        break;
      case PacketType::UpdateState:
        if(!updateStateValid(p)||get32(p.payload+4)!=boot_)return;
        break;
      case PacketType::Telemetry:if(!telemetryValid(p))return;break;
      case PacketType::ResearchData:if(!researchResponseValid(p))return;break;
      default:return;
    }
    data=p;
    received=true;
  }
  bool pending()const{
    return waiting_ && (!acknowledged || (code==ResultCode::Ok &&
        expected_!=PacketType::Result && !received));
  }
  // A rejection is a completed exchange. Callers report the explicit error
  // code and may only use response data when received is true.
  bool finish(){
    const bool complete=waiting_&&!pending();
    waiting_=false;
    return complete;
  }
  bool held()const{
    return acknowledged && code==ResultCode::Ok && received &&
        data.type==PacketType::SystemState && data.payload[1]==1 && (data.payload[2]&1);
  }
  Packet data;
  ResultCode code=ResultCode::Invalid;
  bool acknowledged=false,received=false;
 private:
  uint32_t boot_=0;
  uint16_t sequence_=0;
  PacketType expected_=PacketType::Result;
  bool waiting_=false;
};
}  // namespace tesla_port
