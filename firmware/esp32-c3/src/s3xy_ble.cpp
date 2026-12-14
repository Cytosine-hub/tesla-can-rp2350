// SPDX-License-Identifier: GPL-3.0-or-later
#include "s3xy_ble.hpp"
#include "route_ble.hpp"
#include <NimBLEDevice.h>
#include <Preferences.h>
#include <atomic>
#include <new>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
using namespace tesla_port;
namespace s3xy {
namespace {
constexpr const char* serviceUuid="00003d46-87d2-479e-7e45-8551415a6de1";
constexpr const char* notifyUuid="00003d50-87d2-479e-7e45-8551415a6de1";
constexpr const char* identityUuid="00003d49-87d2-479e-7e45-8551415a6de1";
enum State:uint8_t {Off,Idle,Connecting,Securing,Discovering,Subscribing,Handshake,Ready,Error};
struct PeerState {State state=Off;uint32_t session=0,gestures[3]{},acks=0,duplicates=0,ambiguous=0;bool saved=false;uint8_t error=0;};
struct Found {uint8_t address[6]{},type=0;int16_t rssi=0;uint32_t at=0;};
struct View {S3xySavedPeer peers[3]{};PeerState states[3]{};Found found[8]{};uint8_t count=0;bool enabled=false,scanning=false,autoConnect=true;uint8_t error=0;uint32_t dropped=0,revision=0;};
struct Raw {uint32_t generation=0,at=0;uint8_t slot=0,size=0,data[64]{};bool ready=false;};
static QueueHandle_t commands=nullptr,notifications=nullptr,advertisements=nullptr,events=nullptr;
static SemaphoreHandle_t viewMutex=nullptr;
static View view{};static std::atomic<bool> available{false},desired{false},liveReady[3]{};
static std::atomic<uint32_t> liveGeneration[3]{},dropped{0};
static S3xySavedPeer peers[3]{};static PeerState states[3]{};static S3xySession sessions[3];
static NimBLEClient* clients[3]{};static std::atomic<bool> initialized{false};static bool autoConnect=true;static uint32_t lastDiscovery=0,lastProbe=0;static uint8_t probed[8]{};static bool paused[3]{};static uint32_t attemptedAt[3]{};
struct LogRow{uint32_t at,session;uint8_t slot,state,error,event;};static LogRow* logs=nullptr;static uint32_t logHead=0,logCount=0,logTotal=0;
static void appendLog(uint8_t slot,uint8_t event){
  // Called with viewMutex held. Navigation alone needs no gesture log.
  if(!logs){
    if(!desired.load())return;
    logs=new(std::nothrow) LogRow[64];
    if(!logs){++dropped;return;}
  }
  const LogRow row{millis(),states[slot].session,slot,uint8_t(states[slot].state),states[slot].error,event};
  if(logCount<64)logs[(logHead+logCount++)%64]=row;
  else{logs[logHead]=row;logHead=(logHead+1)%64;}
  ++logTotal;
}
static void publish(){if(!viewMutex)return;xSemaphoreTake(viewMutex,portMAX_DELAY);for(uint8_t n=0;n<3;++n)if(view.states[n].state!=states[n].state||view.states[n].error!=states[n].error)appendLog(n,0);std::memcpy(view.peers,peers,sizeof(peers));std::memcpy(view.states,states,sizeof(states));view.enabled=desired.load();view.autoConnect=autoConnect;view.dropped=dropped.load();++view.revision;xSemaphoreGive(viewMutex);}
static bool persist(const S3xySavedPeer (&next)[3]){
  uint8_t data[kS3xyRegistrySize]{},check[kS3xyRegistrySize]{};S3xySavedPeer parsed[3]{};
  if(!writeS3xyRegistry(next,data,sizeof(data))||!readS3xyRegistry(data,sizeof(data),parsed))return false;
  Preferences p;if(!p.begin("port-s3xy",false))return false;
  bool ok=p.putBytes("peers",data,sizeof(data))==sizeof(data)&&p.getBytes("peers",check,sizeof(check))==sizeof(check)&&!std::memcmp(data,check,sizeof(data));p.end();return ok;
}
static void load(){Preferences p;uint8_t data[kS3xyRegistrySize]{};if(!p.begin("port-s3xy",true))return;
  const size_t size=p.getBytesLength("peers");if((size==sizeof(data)||size==kS3xyLegacyRegistrySize)&&p.getBytes("peers",data,size)==size)readS3xyRegistry(data,size,peers);autoConnect=p.getBool("auto",true);p.end();}
class Callbacks:public NimBLEClientCallbacks {
 public:Callbacks(uint8_t slot,uint32_t gen):slot_(slot),gen_(gen){}
  void onDisconnect(NimBLEClient*,int)override{if(liveGeneration[slot_].load()==gen_)liveReady[slot_]=false;}
 private:uint8_t slot_;uint32_t gen_;
};
class ScanCallbacks:public NimBLEScanCallbacks {
  // A vehicle may advertise its full name before the active scan response.
  void onDiscovered(const NimBLEAdvertisedDevice* d)override{
    if(!desired.load())route_ble::advertisement(d);
  }
  void onResult(const NimBLEAdvertisedDevice* d)override{
    if(!desired.load()){route_ble::advertisement(d);return;}
    if(!(d->isAdvertisingService(NimBLEUUID(serviceUuid))||d->getName()=="ENH_BTN"))return;
    Found f;auto address=d->getAddress();std::memcpy(f.address,address.getVal(),6);f.type=address.getType();f.rssi=d->getRSSI();f.at=millis();
    if(f.type>1||xQueueSend(advertisements,&f,0)!=pdTRUE)++dropped;
  }
};
static ScanCallbacks scanCallbacks;
static void retire(uint8_t slot){liveReady[slot]=false;sessions[slot].disconnect();liveGeneration[slot]=sessions[slot].generation();
  if(clients[slot]){NimBLEDevice::deleteClient(clients[slot]);clients[slot]=nullptr;}
  states[slot].state=initialized?Idle:Off;states[slot].session=sessions[slot].generation();publish();}
static bool ensure(){if(initialized)return true;if(!NimBLEDevice::init("TeslaPort-Buttons"))return false;
  NimBLEDevice::setSecurityAuth(true,false,true);NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);
  auto* scan=NimBLEDevice::getScan();scan->setScanCallbacks(&scanCallbacks,false);scan->setActiveScan(true);scan->setMaxResults(0);
  initialized=true;for(auto& state:states)state.state=Idle;publish();return true;}
static void stopRadio(){
  if(!initialized)return;
  const bool stopped=NimBLEDevice::deinit(true);
  initialized=NimBLEDevice::isInitialized();
  if(stopped)route_ble::releaseRadio();
}
static bool stillWanted(){return desired.load();}
static bool needsButtonRadio(){
  for(unsigned n=0;n<3;++n){
    if(clients[n] || (autoConnect && peers[n].used && peers[n].autoConnect && !paused[n]))return true;
  }
  return false;
}
static bool encrypted(NimBLEClient* c){return c&&c->isConnected()&&c->getConnInfo().isEncrypted();}
static bool connectPeer(uint8_t slot,const Found& candidate,bool pairing){
  if(slot>=3||!stillWanted()||!ensure())return false;
  attemptedAt[slot]=millis();retire(slot);const auto generation=sessions[slot].begin();liveGeneration[slot]=generation;states[slot].session=generation;states[slot].error=0;
  auto fail=[&](uint8_t error){retire(slot);states[slot].state=Error;states[slot].error=error;publish();return false;};
  auto stage=[&](State state){states[slot].state=state;publish();};
  auto* client=NimBLEDevice::createClient();if(!client)return fail(1);clients[slot]=client;
  client->setClientCallbacks(new Callbacks(slot,generation),true);client->setConnectTimeout(5000);
  stage(Connecting);if(!client->connect(NimBLEAddress(candidate.address,candidate.type))||!stillWanted())return fail(2);
  stage(Securing);if(!client->secureConnection()||!encrypted(client)||!stillWanted())return fail(3);
  stage(Discovering);auto* service=client->getService(NimBLEUUID(serviceUuid));if(!service)return fail(4);
  auto* identity=service->getCharacteristic(NimBLEUUID(identityUuid));auto* notify=service->getCharacteristic(NimBLEUUID(notifyUuid));
  if(!identity||!identity->canRead()||!identity->canWrite()||!notify||!notify->canNotify())return fail(5);
  const auto value=identity->readValue();if(!encrypted(client)||value.size()==0||value.size()>20||!stillWanted())return fail(6);
  S3xySavedPeer next[3];std::memcpy(next,peers,sizeof(peers));auto& peer=next[slot];
  if(!pairing&&(peer.idSize!=value.size()||std::memcmp(peer.id,value.data(),peer.idSize)))return fail(7);
  for(unsigned n=0;n<3;++n)if(n!=slot&&next[n].used&&next[n].idSize==value.size()&&!std::memcmp(next[n].id,value.data(),value.size()))return fail(7);
  if(pairing)peer={};peer.used=true;peer.addressType=candidate.type;std::memcpy(peer.address,candidate.address,6);peer.idSize=value.size();std::memcpy(peer.id,value.data(),value.size());
  stage(Subscribing);
  const bool subscribed=notify->subscribe(true,[slot,generation](NimBLERemoteCharacteristic*,uint8_t* data,size_t size,bool){
    if(!desired.load()||liveGeneration[slot].load()!=generation||size<2||size>64)return;
    const bool ready=liveReady[slot].load();if(!ready&&!s3xyParseNotifyTokensPure(data,size).ack)return;
    Raw raw;raw.slot=slot;raw.generation=generation;raw.at=millis();raw.size=size;raw.ready=ready;std::memcpy(raw.data,data,size);
    if(xQueueSend(notifications,&raw,0)!=pdTRUE)++dropped;
  },true);
  if(!subscribed||!encrypted(client)||!stillWanted())return fail(8);
  stage(Handshake);uint8_t b6=0xb6;if(!identity->writeValue(&b6,1,true)||!encrypted(client)||!stillWanted())return fail(9);
  // A new registry entry becomes authoritative only after the entire secured
  // identity/subscription/B6 pipeline succeeds and storage verifies.
  if(!persist(next))return fail(10);std::memcpy(peers,next,sizeof(peers));states[slot].saved=true;
  if(!sessions[slot].ready(generation,encrypted(client),true,true,true)||!stillWanted())return fail(11);
  states[slot].state=Ready;liveReady[slot]=true;publish();return true;
}
static void scan(){lastDiscovery=millis();for(auto& mask:probed)mask=0;if(!ensure()||!stillWanted())return;
  NimBLEDevice::getScan()->stop();xQueueReset(advertisements);xSemaphoreTake(viewMutex,portMAX_DELAY);view.count=0;xSemaphoreGive(viewMutex);
  NimBLEDevice::getScan()->clearResults();NimBLEDevice::getScan()->start(5000,false,true);
}
static std::atomic<uint32_t> completedToken{0};static std::atomic<bool> completedOk{false};
static void run(void*){
  load();publish();
  TickType_t wait=portMAX_DELAY;
  bool navOwner=false;
  while(true){Request request;
    if(xQueueReceive(commands,&request,wait)==pdTRUE){const unsigned slot=request.slot;bool operationOk=true;
      switch(request.op){
        case Op::NavWake:break;
        case Op::NavPair:case Op::NavForget:
          route_ble::command(request.name,request.op==Op::NavForget);break;
        case Op::Off:
          route_ble::shutdown();
          if(initialized){NimBLEDevice::getScan()->stop();for(unsigned n=0;n<3;++n)retire(n);stopRadio();}
          for(auto& state:states)state.state=Off;xSemaphoreTake(viewMutex,portMAX_DELAY);view.scanning=false;xSemaphoreGive(viewMutex);
          if(events){xQueueReset(events);xQueueReset(notifications);xQueueReset(advertisements);}
          publish();break;
        case Op::On:for(auto& p:paused)p=false;publish();break;
        case Op::Scan:if(stillWanted())scan();break;
        case Op::Pair:{Found found{};bool valid=false;xSemaphoreTake(viewMutex,portMAX_DELAY);
          if(request.found<view.count){found=view.found[request.found];valid=uint32_t(millis()-found.at)<=30000;}xSemaphoreGive(viewMutex);
          if(valid&&!peers[slot].used&&stillWanted()&&ensure()){NimBLEDevice::getScan()->stop();connectPeer(slot,found,true);}break;}
        case Op::Connect:paused[slot]=false;if(peers[slot].used&&stillWanted()){
          Found f;std::memcpy(f.address,peers[slot].address,6);f.type=peers[slot].addressType;connectPeer(slot,f,false);}break;
        case Op::Disconnect:paused[slot]=true;retire(slot);break;
        case Op::Forget:{retire(slot);S3xySavedPeer next[3];std::memcpy(next,peers,sizeof(peers));next[slot]={};
          if(persist(next)){
            if(peers[slot].used&&(initialized||ensure()))NimBLEDevice::deleteBond(NimBLEAddress(peers[slot].address,peers[slot].addressType));
            std::memcpy(peers,next,sizeof(peers));states[slot]={};
            if(initialized&&!stillWanted()){stopRadio();for(auto& state:states)state.state=Off;}
          }
          else{states[slot].error=10;states[slot].state=Error;}publish();break;}
        case Op::Rename:case Op::Auto:if(peers[slot].used){S3xySavedPeer next[3];std::memcpy(next,peers,sizeof(peers));
          if(request.op==Op::Rename)std::memcpy(next[slot].name,request.name,28);else next[slot].autoConnect=request.enabled;
          if(persist(next))std::memcpy(peers,next,sizeof(peers));else states[slot].error=10;publish();}break;
        case Op::AutoMaster:{Preferences p;bool saved=false;if(p.begin("port-s3xy",false)){saved=p.putBool("auto",request.enabled)==sizeof(bool)&&p.getBool("auto",!request.enabled)==request.enabled;p.end();}if(saved)autoConnect=request.enabled;xSemaphoreTake(viewMutex,portMAX_DELAY);view.error=saved?0:10;xSemaphoreGive(viewMutex);publish();break;}
        case Op::Handshake:if(peers[slot].used&&stillWanted()){Found f;std::memcpy(f.address,peers[slot].address,6);f.type=peers[slot].addressType;connectPeer(slot,f,false);}break;
        case Op::ClearLog:{xSemaphoreTake(viewMutex,portMAX_DELAY);logHead=logCount=logTotal=0;delete[] logs;logs=nullptr;xSemaphoreGive(viewMutex);dropped=0;for(unsigned n=0;n<3;++n){sessions[n].clearStatistics();states[n].acks=states[n].duplicates=states[n].ambiguous=0;for(auto& count:states[n].gestures)count=0;}publish();break;}
        case Op::ResetAll:{route_ble::shutdown();for(unsigned n=0;n<3;++n)retire(n);S3xySavedPeer empty[3]{};if(persist(empty)){std::memcpy(peers,empty,sizeof(peers));if(initialized||ensure())operationOk=NimBLEDevice::deleteAllBonds();else operationOk=false;for(auto& state:states)state={};for(auto& session:sessions)session.clearStatistics();if(initialized&&!stillWanted()){stopRadio();}}else{operationOk=false;xSemaphoreTake(viewMutex,portMAX_DELAY);view.error=10;xSemaphoreGive(viewMutex);}publish();break;}
        case Op::Map:if(peers[slot].used){S3xySavedPeer next[3];std::memcpy(next,peers,sizeof(peers));std::memcpy(next[slot].actions,request.actions,3);
          // Mapping changes retire the radio session, so queued gestures cannot
          // acquire a new action binding after their physical press.
          retire(slot);if(persist(next))std::memcpy(peers,next,sizeof(peers));else{states[slot].error=10;states[slot].state=Error;}publish();}break;
      }
      if(request.token){completedOk.store(operationOk,std::memory_order_relaxed);completedToken.store(request.token,std::memory_order_release);}
    }
    // Commands wake an idle worker. Decide the next wait *after* servicing
    // the previous demand, so the last client leaving cannot strand a radio.
    if(!stillWanted()&&(route_ble::configured()||navOwner)){
      navOwner=route_ble::needsRadio();
      if(navOwner)route_ble::step(ensure());
      else{
        route_ble::idle();
        stopRadio();
      }
      wait=navOwner?pdMS_TO_TICKS(20):portMAX_DELAY;
      continue;
    }
    wait=initialized&&stillWanted()?pdMS_TO_TICKS(20):portMAX_DELAY;
    if(!stillWanted())continue;
    Found found;while(xQueueReceive(advertisements,&found,0)==pdTRUE){xSemaphoreTake(viewMutex,portMAX_DELAY);unsigned i=0;
      while(i<view.count&&(view.found[i].type!=found.type||std::memcmp(view.found[i].address,found.address,6)))++i;
      if(i<8){view.found[i]=found;if(i==view.count)++view.count;}else ++dropped;xSemaphoreGive(viewMutex);}
    Raw raw;while(xQueueReceive(notifications,&raw,0)==pdTRUE){const auto slot=raw.slot;
      if(!stillWanted()||!liveReady[slot].load()||!encrypted(clients[slot]))continue;
      const uint8_t ack[]={0xc7,0,1};const auto gesture=sessions[slot].notify(raw.generation,raw.ready?raw.data:ack,raw.ready?raw.size:sizeof(ack),raw.at,millis());
      states[slot].acks=sessions[slot].acks();states[slot].duplicates=sessions[slot].duplicates();states[slot].ambiguous=sessions[slot].ambiguous();
      xSemaphoreTake(viewMutex,portMAX_DELAY);appendLog(slot,gesture.token?uint8_t(gesture.gesture):4);xSemaphoreGive(viewMutex);
      if(gesture.token){++states[slot].gestures[uint8_t(gesture.gesture)-1];Event event{gesture,slot,peers[slot].actions[uint8_t(gesture.gesture)-1]};
        if(xQueueSend(events,&event,0)!=pdTRUE)++dropped;}publish();}
    if(!initialized && needsButtonRadio() && ensure())wait=pdMS_TO_TICKS(20);
    if(initialized){
      for(unsigned n=0;n<3;++n)if(states[n].state==Ready&&(!encrypted(clients[n])||!liveReady[n].load()))retire(n);
      const bool scanning=NimBLEDevice::getScan()->isScanning();
      xSemaphoreTake(viewMutex,portMAX_DELAY);view.scanning=scanning;xSemaphoreGive(viewMutex);
      if(!scanning && !needsButtonRadio()){
        stopRadio();
        wait=portMAX_DELAY;
        continue;
      }
      // One serialized reconnect attempt per worker iteration. Manual
      // disconnect pauses its slot until explicitly connected or restarted.
      if(stillWanted()&&autoConnect&&!scanning){
        bool missing=false;for(unsigned n=0;n<3;++n)missing|=peers[n].used&&peers[n].autoConnect&&!paused[n]&&states[n].state!=Ready;
        if(missing&&uint32_t(millis()-lastDiscovery)>=30000)scan();
        else{
          bool probedPeer=false;
          if(missing&&uint32_t(millis()-lastProbe)>=10000){
            View candidates;xSemaphoreTake(viewMutex,portMAX_DELAY);candidates=view;xSemaphoreGive(viewMutex);
            for(unsigned i=0;i<candidates.count&&!probedPeer;++i){const auto& f=candidates.found[i];if(uint32_t(millis()-f.at)>30000)continue;
              bool known=false;for(const auto& p:peers)known|=p.used&&p.addressType==f.type&&!std::memcmp(p.address,f.address,6);if(known)continue;
              for(unsigned n=0;n<3;++n)if(peers[n].used&&peers[n].autoConnect&&!paused[n]&&states[n].state!=Ready&&!(probed[i]&(1u<<n))){
                probed[i]|=1u<<n;lastProbe=millis();connectPeer(n,f,false);probedPeer=true;break;}
            }
          }
          if(!probedPeer)for(unsigned n=0;n<3;++n)if(peers[n].used&&peers[n].autoConnect&&!paused[n]&&states[n].state!=Ready&&uint32_t(millis()-attemptedAt[n])>=10000){Found f;std::memcpy(f.address,peers[n].address,6);f.type=peers[n].addressType;connectPeer(n,f,false);break;}
        }
      }
    }
  }
}
} // namespace
// Created only from the Arduino loop (including its HTTP handlers). Keeping
// BLE off at boot costs neither a 12 KiB task stack nor any queue allocations.
static bool ensureWorker(){
  if(available.load())return true;
  viewMutex=xSemaphoreCreateMutex();
  commands=xQueueCreate(4,sizeof(Request));
  if(viewMutex && commands &&
     xTaskCreate(run,"s3xy-worker",12288,nullptr,1,nullptr)==pdPASS){
    available=true;
    return true;
  }
  if(commands)vQueueDelete(commands);
  if(viewMutex)vSemaphoreDelete(viewMutex);
  viewMutex=nullptr;
  commands=nullptr;
  return false;
}
// The navigation client never consumes button advertisements or gestures.
// Allocate these before publishing desired=true to the worker/callbacks.
static bool ensureButtonQueues(){
  if(events)return true;
  notifications=xQueueCreate(16,sizeof(Raw));
  advertisements=xQueueCreate(8,sizeof(Found));
  events=xQueueCreate(8,sizeof(Event));
  if(notifications && advertisements && events)return true;
  for(auto handle:{notifications,advertisements,events})if(handle)vQueueDelete(handle);
  notifications=advertisements=events=nullptr;
  return false;
}
bool request(const Request& command){
  if(command.slot>=3||uint8_t(command.op)>uint8_t(Op::NavForget)||command.found>=8)return false;
  for(auto action:command.actions)if(action>16)return false;
  if(command.op==Op::Rename&&!s3xyNameValid(command.name))return false;
  if(route_ble::configured()&&command.op<Op::NavWake&&command.op!=Op::ResetAll&&command.op!=Op::Off)return false;
  if(command.op==Op::Off && !available.load())return true;
  if(!ensureWorker())return false;
  if(command.op==Op::On && !ensureButtonQueues())return false;
  const bool previous=desired.load();
  if(command.op==Op::Off){desired=false;for(auto& ready:liveReady)ready=false;}
  else if(command.op==Op::On)desired=true;
  else if(command.op==Op::Disconnect||command.op==Op::Forget||command.op==Op::Map||command.op==Op::Handshake)liveReady[command.slot]=false;
  if(command.op==Op::ResetAll){desired=false;for(auto& ready:liveReady)ready=false;}
  if(xQueueSend(commands,&command,0)!=pdTRUE){if(command.op==Op::On||command.op==Op::Off||command.op==Op::ResetAll)desired=previous;return false;}
  return true;
}
bool pop(Event& event){if(!available.load()||!events)return false;while(xQueueReceive(events,&event,0)==pdTRUE)
  if(desired.load()&&event.slot<3&&liveReady[event.slot].load()&&liveGeneration[event.slot].load()==event.gesture.session&&uint32_t(millis()-event.gesture.at)<=500)return true;
  return false;}
bool completed(uint32_t token,bool& ok){if(!token||completedToken.load(std::memory_order_acquire)!=token)return false;ok=completedOk.load(std::memory_order_relaxed);return true;}
bool radioActive(){return initialized.load();}
bool enabled(){if(!initialized||!available.load()||!viewMutex||!desired.load())return false;xSemaphoreTake(viewMutex,portMAX_DELAY);const bool active=view.enabled;xSemaphoreGive(viewMutex);return active;}
String logCsv(){String out="at_ms,slot,event,state,error,session\n";if(!available.load()||!viewMutex)return out;xSemaphoreTake(viewMutex,portMAX_DELAY);for(uint32_t n=0;n<logCount;++n){const auto& r=logs[(logHead+n)%64];out+=String(r.at)+","+String(r.slot)+","+String(r.event)+","+String(r.state)+","+String(r.error)+","+String(r.session)+"\n";}xSemaphoreGive(viewMutex);return out;}
String json(){
  if(!ensureWorker())return "{\"supported\":false,\"error\":\"worker_unavailable\"}";
  View s;xSemaphoreTake(viewMutex,portMAX_DELAY);s=view;xSemaphoreGive(viewMutex);
  String j;j.reserve(2200);j="{\"supported\":true,\"enabled\":";j+=s.enabled?"true":"false";j+=",\"requested\":";j+=desired.load()?"true":"false";
  j+=",\"auto_connect\":";j+=s.autoConnect?"true":"false";j+=",\"error\":"+String(s.error);
  j+=",\"scanning\":";j+=s.scanning?"true":"false";j+=",\"dropped\":"+String(dropped.load())+",\"revision\":"+String(s.revision)+",\"slots\":[";
  auto hex=[&](const uint8_t* data,size_t size){for(size_t n=0;n<size;++n){char b[3];snprintf(b,sizeof(b),"%02X",data[n]);j+=b;}};
  for(unsigned n=0;n<3;++n){if(n)j+=',';const auto& p=s.peers[n];const auto& v=s.states[n];j+="{\"slot\":"+String(n)+",\"used\":";j+=p.used?"true":"false";
    j+=",\"state\":"+String(v.state)+",\"error\":"+String(v.error)+",\"session\":"+String(v.session)+",\"ready\":";j+=liveReady[n].load()?"true":"false";
    j+=",\"auto_connect\":";j+=p.autoConnect?"true":"false";j+=",\"name\":\"";
    for(const char* c=p.name;*c;++c){if(*c=='"'||*c=='\\')j+='\\';j+=*c;}j+="\"";
    j+=",\"identity\":\"";hex(p.id,p.idSize);j+="\",\"actions\":["+String(p.actions[0])+","+String(p.actions[1])+","+String(p.actions[2])+"],\"gestures\":["+String(v.gestures[0])+","+String(v.gestures[1])+","+String(v.gestures[2])+"]";
    j+=",\"acks\":"+String(v.acks)+",\"duplicates\":"+String(v.duplicates)+",\"ambiguous\":"+String(v.ambiguous)+'}';}
  j+="],\"found\":[";for(unsigned n=0;n<s.count;++n){if(n)j+=',';j+="{\"index\":"+String(n)+",\"address\":\"";hex(s.found[n].address,6);j+="\",\"type\":"+String(s.found[n].type)+",\"rssi\":"+String(s.found[n].rssi)+",\"age_ms\":"+String(uint32_t(millis()-s.found[n].at))+'}';}return j+"]}";
}
} // namespace s3xy
