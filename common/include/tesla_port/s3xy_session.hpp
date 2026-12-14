// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "text_validation.hpp"
#include "protocol.hpp"
#include "s3xy_notify_pure.h"

namespace tesla_port {
enum class S3xyGesture:uint8_t {None,Single,Double,Long};
// Portable session gate. The BLE worker owns this state; callbacks carry an
// immutable generation through a bounded queue, never an action or CAN frame.
struct S3xyGestureEvent {uint32_t session=0,token=0,at=0;S3xyGesture gesture=S3xyGesture::None;};
class S3xySession {
 public:
  uint32_t begin(){ready_=false;seen_=false;++generation_;if(!generation_)++generation_;return generation_;}
  bool ready(uint32_t gen,bool encrypted,bool identity,bool subscribed,bool handshake){
    if(gen!=generation_)return false;
    ready_=encrypted&&identity&&subscribed&&handshake;return ready_;
  }
  void disconnect(){begin();}
  S3xyGestureEvent notify(uint32_t generation,const uint8_t* data,size_t size,uint32_t at,uint32_t now){
    if(generation!=generation_||!ready_||!data||size<2||size>64||uint32_t(now-at)>500)return {};
    const auto t=s3xyParseNotifyTokensPure(data,size);if(t.ack)++acks_;
    const unsigned kinds=unsigned(t.single)+unsigned(t.dbl)+unsigned(t.lng);
    if(kinds!=1){if(kinds>1)++ambiguous_;return {};}
    const auto g=t.single?S3xyGesture::Single:t.dbl?S3xyGesture::Double:S3xyGesture::Long;
    // No wire event counter exists. Suppress only immediate identical payload
    // retransmissions; this cannot promise exactly-once radio semantics.
    const uint32_t hash=crc32(data,size);
    if(seen_&&hash==hash_&&size==lastSize_&&uint32_t(at-lastAt_)<120){++duplicates_;return {};}
    seen_=true;hash_=hash;lastSize_=size;lastAt_=at;++token_;if(!token_)++token_;
    return {generation_,token_,at,g};
  }
  uint32_t generation()const{return generation_;}
  void clearStatistics(){acks_=duplicates_=ambiguous_=0;}
  uint32_t acks()const{return acks_;}
  uint32_t duplicates()const{return duplicates_;}
  uint32_t ambiguous()const{return ambiguous_;}
 private:
  uint32_t generation_=0,token_=0,hash_=0,lastAt_=0,acks_=0,duplicates_=0,ambiguous_=0;
  size_t lastSize_=0;bool ready_=false,seen_=false;
};
// Stable identity and mapping record. Radio enable/READY/session never persist.
struct S3xySavedPeer {uint8_t address[6]{},addressType=0,id[20]{},idSize=0,actions[3]{};bool used=false,autoConnect=true;char name[28]{};};
constexpr size_t kS3xyPeerStride=61,kS3xyRegistrySize=188,kS3xyLegacyRegistrySize=104;
inline bool s3xyNameValid(const char (&name)[28]){
  size_t size=0;while(size<28&&name[size])++size;if(size==28)return false;
  return validUtf8Label(name,size);
}
inline bool s3xyPeerValid(const S3xySavedPeer& p){
  if(!p.used)return true;
  if(p.addressType>1||!p.idSize||p.idSize>sizeof(p.id)||!s3xyNameValid(p.name))return false;
  for(auto action:p.actions)if(action>16)return false;
  return true;
}
inline bool writeS3xyRegistry(const S3xySavedPeer (&peers)[3],uint8_t* out,size_t size){
  if(!out||size!=kS3xyRegistrySize)return false;
  for(auto& p:peers)if(!s3xyPeerValid(p))return false;
  std::memset(out,0,size);out[0]=2;
  for(unsigned n=0;n<3;++n){const auto& p=peers[n];if(!p.used)continue;auto* d=out+1+kS3xyPeerStride*n;d[0]=1;d[1]=p.addressType;d[2]=p.idSize;
    std::memcpy(d+3,p.address,6);std::memcpy(d+9,p.id,p.idSize);std::memcpy(d+29,p.actions,3);d[32]=p.autoConnect;std::memcpy(d+33,p.name,28);}
  put32(out+size-4,crc32(out,size-4));return true;
}
inline bool readS3xyRegistry(const uint8_t* data,size_t size,S3xySavedPeer (&out)[3]){
  if(!data||!((size==kS3xyRegistrySize&&data[0]==2)||(size==kS3xyLegacyRegistrySize&&data[0]==1))||get32(data+size-4)!=crc32(data,size-4))return false;
  const size_t stride=data[0]==1?33:kS3xyPeerStride;S3xySavedPeer peers[3]{};
  for(unsigned n=0;n<3;++n){auto* d=data+1+stride*n;auto& p=peers[n];if(d[0]>1||(data[0]==1?d[32]!=0:d[32]>1))return false;
    if(!d[0])for(unsigned b=1;b<stride;++b)if(d[b])return false;
    p.used=d[0];p.addressType=d[1];p.idSize=d[2];std::memcpy(p.address,d+3,6);std::memcpy(p.id,d+9,20);std::memcpy(p.actions,d+29,3);
    p.autoConnect=data[0]==1?true:bool(d[32]);if(data[0]==2)std::memcpy(p.name,d+33,28);
    if(!s3xyPeerValid(p))return false;
    for(unsigned b=p.idSize;b<20;++b)if(p.id[b])return false;
    for(unsigned j=0;j<n;++j)if(p.used&&peers[j].used&&p.idSize==peers[j].idSize&&!std::memcmp(p.id,peers[j].id,p.idSize))return false;
  }
  std::memcpy(out,peers,sizeof(peers));return true;
}
}
