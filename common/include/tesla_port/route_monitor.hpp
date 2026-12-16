// SPDX-License-Identifier: GPL-3.0-or-later
// Narrow Tesla vehicle-command v0.4.1 BLE adapter. Only monitor enrollment,
// infotainment session setup and the fixed GetDriveState query are encoded.
#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace route_monitor {
struct Bytes {
  const uint8_t* p = nullptr;
  size_t n = 0;
  bool same(Bytes b) const { return n == b.n && n && !std::memcmp(p,b.p,n); }
  bool present() const { return p != nullptr; }
};
template<size_t N> inline Bytes bytes(const uint8_t (&v)[N]) { return {v,N}; }

template<size_t Capacity> struct Writer {
  uint8_t data[Capacity]{};
  size_t size = 0;
  bool ok = true;
  Bytes view() const { return ok ? Bytes{data,size} : Bytes{}; }
  void raw(Bytes v) {
    if (!v.p || v.n > Capacity-size) { ok=false; return; }
    std::memcpy(data+size,v.p,v.n); size+=v.n;
  }
  void byte(uint8_t v) { if(size==Capacity) ok=false; else data[size++]=v; }
  void var(uint32_t v) {
    while(v>=128){ byte(uint8_t(v)|128); v>>=7; }
    byte(uint8_t(v));
  }
  void number(unsigned tag,uint32_t v){var(tag<<3);var(v);}
  void field(unsigned tag,Bytes v){var((tag<<3)|2);var(v.n);raw(v);}
  void fixed(unsigned tag,uint32_t v){
    var((tag<<3)|5);
    for(unsigned i=0;i<4;i++)byte(v>>(8*i));
  }
  void meta(uint8_t tag,Bytes v){
    if(v.n>255){ok=false;return;}
    byte(tag);byte(v.n);raw(v);
  }
  void scalar(uint8_t tag,uint32_t v){
    byte(tag);byte(4);for(int i=3;i>=0;--i)byte(v>>(8*i));
  }
};

// Reject malformed lengths, wrong wire types, duplicate singular fields,
// truncation and overflowing varints. Unknown repeated fields are skipped.
class Message {
  Bytes data;
  static bool var(Bytes& r,uint64_t& v) {
    v=0;
    for(unsigned i=0;i<10 && r.n;++i){
      uint8_t x=*r.p++;--r.n;
      if(i==9 && x>1)return false;
      v|=uint64_t(x&127)<<(7*i);
      if(!(x&128))return true;
    }
    return false;
  }
public:
  bool ok;
  explicit Message(Bytes v):data(v),ok(v.present()){}
  Bytes get(unsigned tag,unsigned expected=2,uint32_t* number=nullptr){
    Bytes r=data,result{};
    while(ok && r.n){
      uint64_t k=0,v=0;
      if(!var(r,k)||k<8||k>UINT32_MAX){ok=false;break;}
      const unsigned wire=k&7;
      const bool match=(k>>3)==tag;
      if(match&&(wire!=expected||result.present())){ok=false;break;}
      Bytes f{r.p,0};
      if(wire==0){
        if(!var(r,v)||(match&&v>UINT32_MAX)){ok=false;break;}
      } else {
        uint64_t count=wire==1?8:4;
        if(wire==2){if(!var(r,count)){ok=false;break;}}
        else if(wire!=1&&wire!=5){ok=false;break;}
        if(count>r.n){ok=false;break;}
        f={r.p,size_t(count)};r.p+=count;r.n-=count;
        if(match&&wire==5)for(int j=3;j>=0;--j)v=(v<<8)|f.p[j];
      }
      if(match){result=f;if(number)*number=uint32_t(v);}
    }
    return ok?result:Bytes{};
  }
  uint32_t num(unsigned tag,unsigned wire=0){
    uint32_t v=0;get(tag,wire,&v);return v;
  }
  float metric(unsigned tag,float max){
    uint32_t v=0;if(!get(tag,5,&v).present())return -1;
    float x;std::memcpy(&x,&v,4);
    return std::isfinite(x)&&x>=0&&x<=max?x:-1;
  }
};

struct Trip {
  int32_t meters=-1, seconds=-1, percent=-1;
  bool active=false;
};
inline bool decodeTrip(Bytes packet,Trip& result){
  Message response(packet);
  const Bytes status=response.get(1);
  if(status.present()){
    Message ack(status);
    if(ack.num(1)!=0||!ack.ok)return false;
  }
  Message vehicle(response.get(2));
  Message drive(vehicle.get(5));
  const float miles=drive.metric(9,60000), minutes=drive.metric(8,100000);
  const float charge=drive.metric(11,100);
  // The vehicle retains coordinates and arrival energy after End Trip.
  const bool named=drive.get(7).n>0;
  if(!response.ok||!vehicle.ok||!drive.ok)return false;
  result={};
  if((miles>=0||minutes>=0)&&(named||miles>0||minutes>0)){
    result.active=true;
    if(miles>=0)result.meters=std::lround(miles*1609.344);
    if(minutes>=0)result.seconds=std::lround(minutes*60);
    if(charge>=0)result.percent=std::lround(charge);
  }
  return true;
}

inline bool validVin(const char* vin){
  if(!vin||std::strlen(vin)!=17)return false;
  for(unsigned i=0;i<17;i++){
    char c=vin[i];
    if(!((c>='0'&&c<='9')||(c>='A'&&c<='Z'&&c!='I'&&c!='O'&&c!='Q')))return false;
  }
  return true;
}

using Packet=Writer<320>;
enum class Reply { Skip, Ready, Rejected, TooLarge, Invalid, Auth, Wait };
inline bool monitorPair(Packet& out,Bytes publicKey){
  if(publicKey.n!=65||publicKey.p[0]!=4)return false;
  Writer<72> key;key.field(1,publicKey);
  Writer<80> permission;permission.field(1,key.view());permission.number(4,5); // VEHICLE_MONITOR only
  Writer<4> kind;kind.number(1,9);
  Writer<96> enrollment;enrollment.field(5,permission.view());enrollment.field(6,kind.view());
  Writer<104> request;request.field(16,enrollment.view());
  Writer<112> nfc;nfc.field(2,request.view());nfc.number(3,2); // PRESENT_KEY
  out.field(1,nfc.view());return out.ok;
}
inline Reply pairingStatus(Bytes data){
  Message outer(data);Bytes nested=outer.get(10);
  if(!outer.ok)return Reply::Invalid;
  Message event(nested.present()?nested:data);
  Message ack(event.get(4));
  if(!event.ok||!ack.ok)return Reply::Skip;
  uint32_t state=ack.num(1);
  Message enrollment(ack.get(3));
  if(!ack.ok)return Reply::Invalid;
  if(state==1)return Reply::Wait;
  if(state!=0)return Reply::Rejected;
  if(!enrollment.ok)return Reply::Skip;
  const auto info=enrollment.num(1),operation=enrollment.num(3);
  if(!enrollment.ok)return Reply::Invalid;
  if(operation==1)return Reply::Wait;
  if(info||operation)return Reply::Rejected;
  return Reply::Ready; // Must still verify a signed session with the car.
}

// Platform crypto is provided separately so the same wire codec can be
// checked against an independent vehicle-command test peer on the host.
template<class Crypto> class Session {
  uint8_t address[16]{}, uuid[16]{}, epoch[16]{}, secret[16]{}, tag[17]{};
  uint32_t counter=0,clock=0,at=0;
  bool ready=false,pending=false;
  void envelope(Packet& out){
    Writer<4> to;to.number(1,3);
    Writer<20> from;from.field(2,bytes(address));
    out.field(6,to.view());out.field(7,from.view());
    Crypto::random(uuid,sizeof uuid);out.field(51,bytes(uuid));
  }
  Reply match(Message& msg){
    if(!msg.get(50).same(bytes(uuid)))return Reply::Skip;
    Message to(msg.get(6)),from(msg.get(7));
    if(!to.get(2).same(bytes(address))||from.num(1)!=3||!from.ok)return Reply::Skip;
    Bytes status=msg.get(12);
    if(status.present()){
      Message s(status);auto fault=s.num(2);
      if(!s.ok)return Reply::Invalid;
      if(fault==25)return Reply::TooLarge;
      if(fault==3||fault==4||fault==7)return Reply::Rejected;
      if(fault)return Reply::Invalid;
      if(s.num(1)==1)return Reply::Wait;
      if(s.num(1)!=0||!s.ok)return Reply::Invalid;
    }
    return msg.ok?Reply::Ready:Reply::Invalid;
  }
  static void prefix(Writer<128>& m,uint8_t type,Bytes vin){
    m.meta(0,{&type,1});const uint8_t domain=3;
    if(type!=6)m.meta(1,{&domain,1});
    m.meta(2,vin);
  }
public:
  void reset(){ready=pending=false;Crypto::wipe(secret,sizeof secret);}
  bool hello(Packet& out,Bytes pub){
    reset();if(pub.n!=65)return false;
    Crypto::random(address,sizeof address);envelope(out);
    Writer<72> info;info.field(1,pub);out.field(14,info.view());return out.ok;
  }
  Reply accept(Bytes packet,Bytes vin,Bytes key,uint32_t now){
    Message msg(packet);const Reply status=match(msg);if(status!=Reply::Ready)return status;
    Bytes raw=msg.get(15);Message info(raw);
    if(info.num(5)==1)return Reply::Rejected;
    Message sig(msg.get(13)),auth(sig.get(6));
    const auto mac=auth.get(1),pub=info.get(2),id=info.get(3);
    const auto cnt=info.num(1),seconds=info.num(4,5);
    if(!msg.ok||!info.ok||!sig.ok||!auth.ok||mac.n!=32||id.n!=16||pub.n!=65||pub.p[0]!=4||vin.n!=17)
      return Reply::Invalid;
    Writer<128> m;prefix(m,6,vin);m.meta(6,bytes(uuid));m.byte(255);
    if(!m.ok||!Crypto::derive(key,pub,secret)||!Crypto::verify(secret,m.view(),raw,mac)){
      reset();return Reply::Auth;
    }
    std::memcpy(epoch,id.p,16);clock=seconds;counter=cnt;at=now;ready=true;return Reply::Ready;
  }
  bool query(Packet& out,Bytes vin,Bytes pub,uint32_t now){
    if(!ready||pending||counter==UINT32_MAX||vin.n!=17||pub.n!=65)return false;
    const uint32_t expiry=clock+uint32_t(now-at)/1000+8;
    envelope(out);++counter;
    Writer<128> m;prefix(m,5,vin);m.meta(3,bytes(epoch));m.scalar(4,expiry);
    m.scalar(5,counter);m.scalar(7,2);m.byte(255);
    // CarServer.Action.vehicleAction.getVehicleData.getDriveState {}
    constexpr uint8_t drive[]={0x12,4,0x0a,2,0x22,0};
    uint8_t nonce[12],cipher[sizeof drive];Crypto::random(nonce,12);tag[0]=5;
    if(!m.ok||!Crypto::encrypt(secret,nonce,m.view(),bytes(drive),cipher,tag+1))return false;
    Writer<72> identity;identity.field(1,pub);
    Writer<80> gcm;gcm.field(1,bytes(epoch));gcm.field(2,bytes(nonce));gcm.number(3,counter);
    gcm.fixed(4,expiry);gcm.field(5,{tag+1,16});
    Writer<164> signature;signature.field(1,identity.view());signature.field(5,gcm.view());
    out.field(10,bytes(cipher));out.field(13,signature.view());out.number(52,2);
    pending=out.ok;return pending;
  }
  Reply read(Bytes packet,Bytes vin,Trip& result){
    if(!ready||!pending||vin.n!=17)return Reply::Invalid;
    Message msg(packet);auto status=match(msg);if(status!=Reply::Ready)return status;
    Message sig(msg.get(13)),gcm(sig.get(9));
    const auto nonce=gcm.get(1),mac=gcm.get(3),body=msg.get(10);
    Writer<128> m;prefix(m,9,vin);m.scalar(5,gcm.num(2));m.scalar(7,msg.num(52));
    m.meta(8,bytes(tag));m.scalar(9,0);m.byte(255);
    uint8_t plain[1024];
    if(!msg.ok||!sig.ok||!gcm.ok||!m.ok||nonce.n!=12||mac.n!=16||!body.n||body.n>sizeof plain)
      return Reply::Invalid;
    pending=false;
    if(!Crypto::decrypt(secret,nonce.p,m.view(),body,mac.p,plain))return Reply::Auth;
    const bool ok=decodeTrip({plain,body.n},result);
    Crypto::wipe(plain,body.n);
    return ok?Reply::Ready:Reply::Invalid;
  }
};
} // namespace route_monitor
