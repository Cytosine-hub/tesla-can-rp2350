// SPDX-License-Identifier: GPL-3.0-or-later
#include "tesla_port/s3xy_session.hpp"
#include <cassert>
#include <cstdio>
using namespace tesla_port;
int main(){
  S3xySession s;const uint8_t single[]={0xc1,1},dbl[]={1,0xc1,2,0},mixed[]={0xc1,1,0xc3,1},ack[]={0xc7,0,0xc3};
  auto gen=s.begin();assert(!s.notify(gen,single,2,100,100).token);assert(!s.ready(gen,false,true,true,true));
  assert(!s.ready(gen,true,true,false,true)&&!s.ready(gen,true,true,true,false));assert(s.ready(gen,true,true,true,true));
  auto e=s.notify(gen,single,2,100,100);assert(e.token&&e.gesture==S3xyGesture::Single);
  assert(!s.notify(gen,single,2,101,101).token&&s.duplicates()==1);
  assert(s.notify(gen,dbl,4,150,150).gesture==S3xyGesture::Double);
  assert(!s.notify(gen,mixed,4,200,200).token&&s.ambiguous()==1);
  assert(!s.notify(gen,ack,3,250,250).token&&s.acks()==1);
  assert(!s.notify(gen,single,2,300,801).token);
  s.disconnect();assert(!s.notify(gen,single,2,1000,1000).token&&!s.ready(gen,true,true,true,true));
  gen=s.generation();assert(s.ready(gen,true,true,true,true));assert(s.notify(gen,single,2,0xfffffff0u,10).token);
  S3xySavedPeer peers[3]{},out[3]{};uint8_t raw[kS3xyRegistrySize]{};
  peers[0].used=true;peers[0].idSize=3;peers[0].id[0]=7;peers[0].actions[0]=11;
  assert(writeS3xyRegistry(peers,raw,sizeof(raw))&&readS3xyRegistry(raw,sizeof(raw),out));assert(out[0].id[0]==7&&out[0].actions[0]==11);
  raw[4]^=1;assert(!readS3xyRegistry(raw,sizeof(raw),out)&&out[0].id[0]==7);
  assert(writeS3xyRegistry(peers,raw,sizeof(raw)));raw[1+kS3xyPeerStride+2]=255;put32(raw+sizeof(raw)-4,crc32(raw,sizeof(raw)-4));assert(!readS3xyRegistry(raw,sizeof(raw),out));
  peers[0].autoConnect=false;std::strcpy(peers[0].name,"左键");assert(writeS3xyRegistry(peers,raw,sizeof(raw))&&readS3xyRegistry(raw,sizeof(raw),out));assert(!out[0].autoConnect&&!std::strcmp(out[0].name,"左键"));
  uint8_t legacy[kS3xyLegacyRegistrySize]{};legacy[0]=1;legacy[1]=1;legacy[3]=1;legacy[10]=7;put32(legacy+100,crc32(legacy,100));assert(readS3xyRegistry(legacy,sizeof(legacy),out)&&out[0].autoConnect&&out[0].id[0]==7);
  peers[1]=peers[0];assert(writeS3xyRegistry(peers,raw,sizeof(raw))&&!readS3xyRegistry(raw,sizeof(raw),out));
  peers[1]={};peers[0].idSize=21;assert(!writeS3xyRegistry(peers,raw,sizeof(raw)));
  std::puts("S3XY: encrypted/identity/subscribe/handshake gate, epoch, age, duplicate/ambiguity and CRC registry passed");
}
