// SPDX-License-Identifier: GPL-3.0-or-later
#include "route_ble.hpp"
#include "route_crypto.hpp"
#include "nav_worker.hpp"
#include "tesla_port/protocol.hpp"
#include <NimBLEDevice.h>
#include <Preferences.h>
#include <freertos/stream_buffer.h>
#include <algorithm>
#include <atomic>
#include <new>

namespace route_ble {
using namespace route_monitor;
namespace {
// Tesla vehicle-command BLE service and characteristics. Use full 128-bit
// UUIDs even though the three identifiers differ only in their first word.
NimBLEUUID vehicleUuid(uint32_t id){
  return NimBLEUUID(id,0xb2d1,0x43f0,0x9b88960cebf8b91eULL);
}
enum State : uint8_t {
  Empty, Unpaired, Idle, Searching, Connecting, Card, Verifying, Online,
  ScanFailed, Missing, LinkFailed, ServiceFailed, SubscribeFailed, Disconnected,
  TxMissing, RxMissing, WriteFailed, SessionTimeout, ReadTimeout,
  Denied, Oversize, Error, Storage, Busy, StateCount
};
const char* const labels[]={
  "empty","unpaired","idle","searching","connecting","card","verifying","online",
  "scan_failed","missing","link_failed","service_failed","subscribe_failed","disconnected",
  "tx_missing","rx_missing","write_failed","session_timeout","read_timeout",
  "denied","oversize","error","storage","busy"
};
static_assert(sizeof labels/sizeof *labels==StateCount,"navigation states");
struct Credentials {
  char vin[18]{};
  uint8_t key[32]{};
  uint8_t version=1,paired=0;
  uint32_t crc=0;
};
static_assert(sizeof(Credentials)==56,"settings format");
Credentials saved{};
uint8_t pub[65]{};
std::atomic<bool> known{false},paired{false},pairing{false},queued{false},paused{false};
std::atomic<State> state{Empty};
std::atomic<int> bleError{0};
std::atomic<uint32_t> demand{0};
portMUX_TYPE lock=portMUX_INITIALIZER_UNLOCKED;
Trip trip{};
uint32_t measured=0;
void publish(const Trip& value={}){
  portENTER_CRITICAL(&lock);
  trip=value;measured=millis();
  portEXIT_CRITICAL(&lock);
}
bool persist(){
  saved.crc=tesla_port::crc32(reinterpret_cast<const uint8_t*>(&saved),offsetof(Credentials,crc));
  Preferences p;
  if(!p.begin("port-nav",false))return false;
  Credentials check{};
  bool ok=p.putBytes("monitor",&saved,sizeof saved)==sizeof saved&&
    p.getBytes("monitor",&check,sizeof check)==sizeof check&&!std::memcmp(&check,&saved,sizeof saved);
  p.end();Crypto::wipe(&check,sizeof check);
  if(ok){known=true;paired=saved.paired==1;}
  return ok;
}

struct Radio {
  Session<Crypto> session;
  NimBLEClient* client=nullptr;
  NimBLERemoteCharacteristic* tx=nullptr;
  StreamBufferHandle_t incoming=nullptr;
  std::atomic<unsigned> generation{0};
  std::atomic<bool> overflow{false};
  char name[19]{};
  NimBLEAddress address{};
  bool matched=false,tryingRecent=false;
  std::atomic<bool> scan{false};
  uint8_t rx[1200]{};
  size_t used=0;
  uint32_t deadline=0,next=0,refresh=0;
  enum Phase { Down, Discovery, Approval, Delay, Hello, Connected, Awaiting } phase=Down;
};
// Allocate receive storage only once the owner opts in.
Radio* link=nullptr;
// Worker only. A short-lived address hint survives radio teardown, never
// a reboot. Pairing always scans. Every connection needs a fresh session.
struct RecentPeer {
  NimBLEAddress address{};
  uint32_t last=0;
  bool valid=false;
  void remember(const NimBLEAddress& peer,uint32_t now){
    address=peer;last=now;valid=true;
  }
  bool take(NimBLEAddress& out,uint32_t now){
    if(!valid)return false;
    valid=false; // one attempt, then rediscover if the vehicle has rotated its address
    if(uint32_t(now-last)>=900000)return false;
    out=address;return true;
  }
} recent;
Bytes vin(){return {reinterpret_cast<const uint8_t*>(saved.vin),17};}
bool due(uint32_t at){return int32_t(millis()-at)>=0;}
bool requested(){auto t=demand.load();return t&&uint32_t(millis()-t)<3000;}
void disconnect(){
  if(!link)return;
  Radio& r=*link;
  ++r.generation;
  if(r.scan){NimBLEDevice::getScan()->stop();r.scan=false;}
  if(r.client){NimBLEDevice::deleteClient(r.client);r.client=nullptr;}
  r.tx=nullptr;r.phase=Radio::Down;r.session.reset();r.used=0;
  if(r.incoming)xStreamBufferReset(r.incoming);
  publish();
}
void fail(State s){
  if(link&&link->client)bleError=link->client->getLastError();
  const bool rediscover=link&&link->tryingRecent&&s!=Denied;
  if(link)link->tryingRecent=false;
  disconnect();pairing=false;state=s;
  if(link)link->next=millis()+(s==Denied?60000:rediscover?500:10000);
}
bool send(const Packet& frame){
  auto& r=*link;
  if(!r.tx||!frame.ok||!frame.size)return false;
  uint8_t wire[sizeof frame.data+2];
  wire[0]=frame.size>>8;wire[1]=frame.size;
  std::memcpy(wire+2,frame.data,frame.size);
  const size_t mtu=r.client->getMTU();
  if(mtu<23)return false;
  size_t offset=0;
  while(offset<frame.size+2){
    size_t count=std::min(mtu-3,frame.size+2-offset);
    if(!r.tx->writeValue(wire+offset,count,true))return false;
    offset+=count;
  }
  return true;
}
bool openConnection(State& failure){
  auto& r=*link;
  failure=Busy;
  r.client=NimBLEDevice::createClient();
  if(!r.client)return false;
  r.client->setConnectTimeout(4500);
  failure=LinkFailed;
  if(!r.client->connect(r.address))return false;
  failure=ServiceFailed;
  // Some peers answer primary-service discovery but not ATT Find By
  // Type Value. Discover once, filter locally and never use handle order.
  const auto serviceId=vehicleUuid(0x211),writeId=vehicleUuid(0x212),notifyId=vehicleUuid(0x213);
  r.tx=nullptr;
  NimBLERemoteCharacteristic* notify=nullptr;
  for(auto* service:r.client->getServices(true)){
    if(!(service->getUUID()==serviceId))continue;
    failure=TxMissing;
    for(auto* ch:service->getCharacteristics(true)){
      if(ch->getUUID()==writeId)r.tx=ch;
      if(ch->getUUID()==notifyId)notify=ch;
    }
    break;
  }
  if(!r.client->isConnected()){failure=Disconnected;return false;}
  if(!r.tx||!r.tx->canWrite())return false;
  failure=RxMissing;
  if(!notify||(!notify->canIndicate()&&!notify->canNotify()))return false;
  const unsigned gen=++r.generation;
  r.overflow=false;
  failure=SubscribeFailed;
  // Tesla's SDK prefers indications. NimBLE's first argument means
  // notifications, the inverse of go-ble's "ind" argument.
  return notify->subscribe(!notify->canIndicate(),[gen](NimBLERemoteCharacteristic*,uint8_t* p,size_t n,bool){
    if(gen!=link->generation.load())return;
    if(xStreamBufferSend(link->incoming,p,n,0)!=n)link->overflow=true;
  },true);
}
void startSession(){
  Packet q;
  if(!link->session.hello(q,bytes(pub))){fail(Error);return;}
  if(!send(q)){fail(WriteFailed);return;}
  state=Verifying;link->phase=Radio::Hello;link->deadline=millis()+5500;
}
void handle(Bytes data){
  Radio& r=*link;
  Trip value;
  Reply reply=Reply::Skip;
  switch(r.phase){
    case Radio::Approval:reply=pairingStatus(data);break;
    case Radio::Hello:reply=r.session.accept(data,vin(),bytes(saved.key),millis());break;
    case Radio::Awaiting:reply=r.session.read(data,vin(),value);break;
    default:return;
  }
  if(reply==Reply::Skip||reply==Reply::Wait)return;
  if(reply!=Reply::Ready){
    fail(reply==Reply::TooLarge?Oversize:reply==Reply::Rejected?Denied:Error);return;
  }
  if(r.phase==Radio::Approval){
    state=Verifying;r.phase=Radio::Delay;r.deadline=millis()+1700;return;
  }
  if(r.phase==Radio::Hello){
    r.refresh=millis()+1800000;r.next=millis();
  }else{
    if(!saved.paired){
      saved.paired=1;
      if(!persist()){saved.paired=0;fail(Storage);return;}
    }
    recent.remember(r.address,millis());
    r.tryingRecent=false;
    pairing=false;state=Online;publish(value);r.next=millis()+3000;
  }
  r.phase=Radio::Connected;
}
void receive(){
  auto& r=*link;
  if(r.overflow.exchange(false)){fail(Error);return;}
  r.used+=xStreamBufferReceive(r.incoming,r.rx+r.used,sizeof r.rx-r.used,0);
  while(r.used>=2){
    const size_t length=size_t(r.rx[0])*256+r.rx[1];
    if(!length||length>sizeof r.rx-2){fail(length?Oversize:Error);return;}
    if(r.used<length+2)break;
    handle({r.rx+2,length});
    if(r.phase==Radio::Down)return;
    r.used-=length+2;
    std::memmove(r.rx,r.rx+length+2,r.used);
  }
}
} // namespace

bool load(){
  Preferences p;
  if(!p.begin("port-nav",true))return false;
  bool ok=p.getBytesLength("monitor")==sizeof saved&&p.getBytes("monitor",&saved,sizeof saved)==sizeof saved;
  p.end();
  if(!ok||saved.version!=1||saved.paired>1||saved.vin[17]||!validVin(saved.vin)||
     tesla_port::crc32(reinterpret_cast<const uint8_t*>(&saved),offsetof(Credentials,crc))!=saved.crc){
    Crypto::wipe(&saved,sizeof saved);return false;
  }
  known=true;paired=saved.paired;state=paired?Idle:Unpaired;return paired;
}
bool configured(){return known||queued;}
bool pending(){return pairing||queued;}
void suspend(bool value){
  if(value==paused.load())return;
  paused=value;
  if(value)demand=0;
}
bool schedule(const String& name,bool forget){
  if(pending()||name.length()>17||(!forget&&name.length()&&
    (name.length()!=17||!validVin(name.c_str())))||(!forget&&!name.length()&&!known))return false;
  nav_worker::Request req{};
  req.op=forget?nav_worker::Op::Forget:nav_worker::Op::Pair;
  name.toCharArray(req.vin,sizeof req.vin);
  queued=true;
  if(nav_worker::request(req))return true;
  queued=false;return false;
}
void command(const char* name,bool forget){
  disconnect();pairing=false;
  recent=RecentPeer{};
  if(link)link->tryingRecent=false;
  if(forget){
    demand=0;
    Preferences p;
    if(p.begin("port-nav",false)&&p.clear()){
      known=paired=false;state=Empty;Crypto::wipe(&saved,sizeof saved);Crypto::wipe(pub,sizeof pub);
    }else state=Storage;
    p.end();
  }else if(known&&name[0]&&std::strcmp(name,saved.vin)){
    state=Denied;
  }else{
    if(!known){
      saved=Credentials{};
      std::memcpy(saved.vin,name,18);
      if(!Crypto::identity(saved.key,pub,true)||!persist()){
        state=Storage;queued=false;return;
      }
    }
    pairing=true;state=Searching;
    if(link)link->next=millis();
  }
  queued=false;
}
bool needsRadio(){return !paused&&(pairing||(paired&&requested()));}
void shutdown(){disconnect();pairing=false;queued=false;demand=0;}
// Only the serialized worker may free callback storage, after the BLE host
// has stopped and no notification or scan callback can still be running.
void releaseRadio(){
  if(!link)return;
  if(link->incoming)vStreamBufferDelete(link->incoming);
  delete link;
  link=nullptr;
}
void advertisement(const NimBLEAdvertisedDevice* d){
  if(!d->haveName())return;
  const auto name=d->getName();
  const auto addr=d->getAddress();
  portENTER_CRITICAL(&lock);
  if(link&&link->scan&&!link->matched&&name==link->name){
    // Copy the typed address while the scan record is alive. The byte-array
    // constructor would reverse the native bytes returned by getVal().
    link->address=addr;link->matched=true;
  }
  portEXIT_CRITICAL(&lock);
}
void idle(){
  if(pairing){fail(Busy);return;}
  if(link&&link->phase!=Radio::Down)disconnect();
  if(state==Online||state==Verifying||state==Searching||state==Connecting)state=paired?Idle:Empty;
}
void step(bool radio){
  if(!needsRadio()){idle();return;}
  if(!radio){fail(Busy);return;}
  if(!link){
    auto* allocated=new(std::nothrow) Radio;
    portENTER_CRITICAL(&lock);link=allocated;portEXIT_CRITICAL(&lock);
  }
  if(!link){fail(Busy);return;}
  Radio& r=*link;
  if(r.phase==Radio::Down){
    if(r.next&&!due(r.next))return;
    bleError=0;
    if(!r.incoming)r.incoming=xStreamBufferCreate(1536,1);
    uint8_t hash[20];
    if(!r.incoming||mbedtls_sha1_ret(vin().p,17,hash)||
       (pub[0]!=4&&!Crypto::identity(saved.key,pub,false))){fail(Storage);return;}
    r.tryingRecent=!pairing&&paired&&recent.take(r.address,millis());
    if(!r.tryingRecent){
      char name[19]="S";
      for(unsigned i=0;i<8;i++)snprintf(name+1+2*i,3,"%02x",hash[i]);
      name[17]='C';
      portENTER_CRITICAL(&lock);
      std::memcpy(r.name,name,sizeof name);r.matched=false;r.scan=true;
      portEXIT_CRITICAL(&lock);
      const uint32_t scanMs=pairing?15000:4500;
      if(!NimBLEDevice::getScan()->start(scanMs,false,true)){fail(ScanFailed);return;}
      state=Searching;r.phase=Radio::Discovery;r.deadline=millis()+scanMs+500;return;
    }
  }
  if(r.phase==Radio::Discovery){
    portENTER_CRITICAL(&lock);const bool found=r.matched;portEXIT_CRITICAL(&lock);
    if(!found){if(due(r.deadline))fail(Missing);return;}
    NimBLEDevice::getScan()->stop();r.scan=false;
  }
  if(r.phase==Radio::Discovery||r.phase==Radio::Down){
    state=Connecting;
    State failure;
    if(!openConnection(failure)){fail(failure);return;}
    if(!needsRadio()){fail(Busy);return;}
    if(pairing){
      Packet q;
      if(!monitorPair(q,bytes(pub))){fail(Error);return;}
      if(!send(q)){fail(WriteFailed);return;}
      r.phase=Radio::Approval;state=Card;r.deadline=millis()+75000;
    }else startSession();
    return;
  }
  if(!r.client->isConnected()){fail(Disconnected);return;}
  receive();
  if(r.phase==Radio::Down)return;
  if(r.phase==Radio::Connected){
    if(due(r.refresh)){startSession();return;}
    if(due(r.next)){
      Packet q;
      if(!r.session.query(q,vin(),bytes(pub),millis())){fail(Error);return;}
      if(!send(q)){fail(WriteFailed);return;}
      r.phase=Radio::Awaiting;r.deadline=millis()+6000;
    }
  }else if(due(r.deadline)){
    if(r.phase==Radio::Delay||r.phase==Radio::Approval)startSession();
    else fail(r.phase==Radio::Hello?SessionTimeout:ReadTimeout);
  }
}
String stateJson(bool editable,bool direct){
  String j="{\"state\":\""; j+=labels[state.load()];
  j+="\",\"configured\":";j+=known?"true":"false";
  j+=",\"paired\":";j+=paired?"true":"false";
  j+=",\"busy\":";j+=pending()?"true":"false";
  j+=",\"ble_error\":";j+=bleError.load();
  j+=",\"can_forget\":";j+=direct&&editable?"true":"false";
  j+=",\"editable\":";j+=editable?"true":"false";return j+"}";
}
void appendStatus(String& json,bool requestedByHome){
  if(!requestedByHome||!paired||paused)return;
  const uint32_t now=millis();
  // Publish demand before waking a sleeping worker, including after a
  // maintenance pause. A failed enqueue must allow the next GET to retry.
  const uint32_t previous=demand.exchange(now);
  const bool wake=!previous||uint32_t(now-previous)>=3000;
  if(wake&&!nav_worker::request({nav_worker::Op::Wake})){demand=0;state=Busy;return;}
  portENTER_CRITICAL(&lock);
  const Trip t=trip;const uint32_t when=measured;
  portEXIT_CRITICAL(&lock);
  if(state!=Online||uint32_t(now-when)>8000||!t.active)return;
  json+=",\"navigation\":{\"active\":true";
  if(t.meters>=0){
    json+=",\"km\":";json+=t.meters/1000;json+='.';
    if(t.meters%1000<100)json+='0';
    if(t.meters%1000<10)json+='0';
    json+=t.meters%1000;
  }
  if(t.seconds>=0){
    json+=",\"minutes\":";json+=t.seconds/60;json+='.';
    const int fraction=(t.seconds%60*100+30)/60;
    if(fraction<10)json+='0';
    json+=fraction;
  }
  if(t.percent>=0){json+=",\"arrival_percent\":";json+=t.percent;}
  json+='}';
}
} // namespace route_ble
