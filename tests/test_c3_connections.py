"""Exercise the C3's HTTP socket scheduling and vehicle BLE connection code."""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / 'firmware/esp32-c3/src'


def run_cpp(code, headers=None):
    with tempfile.TemporaryDirectory() as directory:
        for name, content in (headers or {}).items():
            (Path(directory) / name).write_text(content)
        exe = Path(directory) / 'test'
        subprocess.run(['c++', '-std=c++17', '-I', directory, '-I', str(SRC),
                        '-x', 'c++', '-', '-o', str(exe)], input=code, text=True, check=True)
        subprocess.run([str(exe)], check=True)


class C3Connections(unittest.TestCase):
    def test_quality_counts_each_loss_once_and_handles_clock_wrap(self):
        run_cpp(r'''
#include "connection_quality.hpp"
#include <cassert>
int main(){
  StationQuality wifi;
  wifi.disconnected(400,201);assert(!wifi.losses);
  wifi.acquired();wifi.acquired();wifi.disconnected(800,4);wifi.disconnected(900,5);
  assert(wifi.losses==1&&wifi.lastLoss==800&&wifi.reason==4);
  wifi.acquired();wifi.disconnected(1000,8);
  assert(wifi.losses==2&&wifi.lastLoss==1000&&wifi.reason==8);
  StatusQuality rp;
  rp.observe(599,UINT32_MAX-900,1500);assert(!rp.gaps&&rp.longest==1500);
  rp.observe(600,UINT32_MAX-900,1500);rp.observe(1000,UINT32_MAX-900,1500);
  assert(rp.gaps==1&&rp.lastGap==599&&rp.longest==1901);
  rp.received();rp.observe(2501,1000,1500);
  assert(rp.gaps==2&&rp.lastGap==2500&&rp.longest==1901);
}
''')

    def test_navigation_over_wifi_obeys_origin_interface_and_park_checks(self):
        source=(SRC/'main.cpp').read_text()
        checks=source[source.index('static bool navParked()'):source.index('static void navHttp()')]
        run_cpp(r'''
#include <cassert>
#include <cstdint>
#include <string>
using String=std::string;
constexpr int WL_CONNECTED=1,HTTP_POST=2;
bool stationEnabled=true,origin=true,online=true,mdnsReady=true;
const char* kLocalDomain="zzb.local";
bool localOrigin(){return origin;}
bool linked(){return online;}
struct {int gear=1;bool speedValid=true;int speedKphX100=0;} latest;
struct Ip {
  operator uint32_t()const{return 0x0a000002;}
  String toString()const{return "10.0.0.2";}
};
struct {
  int status(){return WL_CONNECTED;}
  Ip localIP(){return {};}
  uint32_t subnetMask(){return 0xffffff00;}
} WiFi;
struct {
  int method(){return HTTP_POST;}
  String host=kLocalDomain,screen="devices";
  uint32_t local=0x0a000002,remote=0x0a000001;
  auto client(){return *this;}
  auto localIP(){return local;}
  auto remoteIP(){return remote;}
  String header(const char*){return screen;}
  String hostHeader(){return host;}
} server;
''' + checks + r'''
int main(){
  assert(navParked()&&onNavigationStation());
  server.host="10.0.0.2";assert(onNavigationStation());
  origin=false;assert(!onNavigationStation());origin=true;
  server.screen="";assert(!onNavigationStation());server.screen="devices";
  server.host="192.168.4.1";assert(!onNavigationStation());server.host=kLocalDomain;
  server.remote=0x0a000101;assert(!onNavigationStation());server.remote=0x0a000001;
  server.local=0xc0a80401;assert(!onNavigationStation());
  latest.gear=4;assert(!navParked());latest.gear=1;
  latest.speedKphX100=1;assert(!navParked());latest.speedKphX100=0;
  latest.speedValid=false;assert(navParked());
  latest.gear=255;assert(!navParked());latest.gear=1;latest.speedValid=true;
  online=false;assert(!navParked());
}
''')
        self.assertIn('if(forget&&!direct)',source)

    def test_dashboard_sleep_override_and_bluetooth_handoff(self):
        wifi = r'''
enum wifi_ps_type_t { WIFI_PS_NONE, WIFI_PS_MIN_MODEM, WIFI_PS_MAX_MODEM };
constexpr int ESP_OK=0;
wifi_ps_type_t current=WIFI_PS_MAX_MODEM;
bool fail=false;
int writes=0;
int esp_wifi_get_ps(wifi_ps_type_t* mode){*mode=current;return 0;}
int esp_wifi_set_ps(wifi_ps_type_t mode){
  if(fail)return -1;
  current=mode;++writes;return 0;
}
'''
        run_cpp(r'''
#include "dashboard_power.hpp"
#include <cassert>
int main(){
  auto& power=dashboardPower;
  uint32_t now=UINT32_MAX-300;
  power.service(now,true,false);assert(writes==0);
  power.request(now);
  power.service(now,false,false);power.service(now,true,true);assert(writes==0);
  power.service(now,true,false);assert(current==WIFI_PS_NONE && power.active());
  for(int i=0;i<10;i++){
    now+=500;power.request(now);power.service(now,true,false);
  }
  assert(writes==1);
  power.service(now+2999,true,false);assert(power.active());
  power.service(now+3000,true,false);assert(!power.active()&&current==WIFI_PS_MAX_MODEM);
  power.service(now+3001,true,false);assert(writes==2);
  now+=3100;power.request(now);power.service(now,true,false);
  fail=true;assert(!power.restore()&&power.active());
  fail=false;assert(power.restore()&&!power.active());
  power.service(now,true,true);assert(current==WIFI_PS_MAX_MODEM);
  power.service(now,true,false);assert(power.active());
  power.service(now,false,false);assert(!power.active()&&current==WIFI_PS_MAX_MODEM);
}
''', {'esp_wifi.h':wifi})
        worker=(SRC/'nav_worker.cpp').read_text()
        self.assertLess(worker.index('dashboardPower.restore()'),worker.index('xQueueSend('))

    def test_navigation_only_firmware(self):
        page=(ROOT/'web/index.html').read_text()
        firmware=''.join(path.read_text() for path in SRC.iterdir() if path.suffix in ('.cpp','.hpp','.inc'))
        for token in ('/api/buttons','s3xy::','s3xy_ble.hpp','TeslaPort-Buttons','data-s3xy','buttons-panel'):
            self.assertNotIn(token,firmware+page)
        self.assertIn('"/api/navigation"',firmware)
        self.assertIn("'/api/navigation'",page)
        self.assertIn('route_ble::suspend(true)',firmware)
        self.assertIn('NimBLEDevice::deleteAllBonds()',firmware)

    def test_navigation_wakes_on_new_demand_and_blocks_when_idle(self):
        code = (SRC / 'route_ble.cpp').read_text()
        worker = (SRC / 'nav_worker.cpp').read_text()
        requested = code[code.index('bool requested()'):code.index('void disconnect()')]
        suspend = code[code.index('void suspend('):code.index('bool schedule(')]
        radio = code[code.index('bool needsRadio()'):code.index('void shutdown()')]
        wake = code[code.index('void appendStatus('):code.index('  portENTER_CRITICAL', code.index('void appendStatus('))]
        schedule = worker[worker.index('bool stopRadio()'):worker.index('void run(')]
        run_cpp(r'''
#include <atomic>
#include <cassert>
#include <cstdint>
uint32_t now=UINT32_MAX-2200;
uint32_t millis(){return now;}
bool enqueue=true;
unsigned wakes=0, stops=0, steps=0, clients=0;
bool initialized=false;
struct NimBLEDevice {
  static unsigned getCreatedClientCount(){return clients;}
  static bool deinit(bool clear){assert(clear&&!clients);return true;}
  static bool isInitialized(){return false;}
};
namespace route_ble {std::atomic<uint32_t> demand{0};}
namespace nav_worker {
enum class Op {Wake};
struct Request {Op op;};
bool request(Request){assert(route_ble::demand==now);++wakes;return enqueue;}
}
namespace route_ble {
using String=int;
std::atomic<bool> paused{false},paired{false},pairing{false};
enum {Idle,Busy} state=Idle;
bool configured(){return true;}
void step(bool radio){assert(radio);++steps;}
void idle(){}
void releaseRadio(){++stops;}
''' + requested + suspend + radio + wake + r'''
}
}
using TickType_t=int;
bool ensure(){initialized=true;return true;}
constexpr int portMAX_DELAY=-1;
int pdMS_TO_TICKS(int ms){return ms;}
''' + schedule + r'''
int main(){
  using namespace route_ble;
  int out=0;
  appendStatus(out,true);assert(!wakes&&!needsRadio());
  paired=true;appendStatus(out,false);assert(!wakes&&!needsRadio());
  appendStatus(out,true);assert(wakes==1&&serviceRadio()==20&&steps==1);
  now+=500;appendStatus(out,true);assert(wakes==1);
  now+=2999;assert(needsRadio()&&serviceRadio()==20);
  now++;clients=1;
  assert(!needsRadio()&&serviceRadio()==100&&!stops&&initialized);
  clients=0;assert(serviceRadio()==portMAX_DELAY&&stops==1&&!initialized);
  assert(serviceRadio()==portMAX_DELAY&&stops==1);
  enqueue=false;appendStatus(out,true);assert(!needsRadio()&&wakes==2);
  enqueue=true;appendStatus(out,true);assert(needsRadio()&&wakes==3);
  suspend(true);appendStatus(out,true);assert(!needsRadio()&&serviceRadio()==portMAX_DELAY);
  suspend(false);appendStatus(out,true);assert(wakes==4&&serviceRadio()==20);
  now+=3000;pairing=true;assert(needsRadio()&&serviceRadio()==20);
  pairing=false;assert(serviceRadio()==portMAX_DELAY);
}
''')

    def test_preconnect_does_not_block_status_or_consume_data(self):
        server = r'''
#include <cassert>
#include <cstdint>
#include <deque>
#include <memory>
#include <vector>
#include <cstring>
#include <string>
#include <sys/socket.h>
struct String:std::string{
  using std::string::string;
  bool equalsIgnoreCase(const char* v)const{return !strcasecmp(c_str(),v);}
};
static std::string sent;
static bool shortWrite=false,blocked=false;
static std::string chunks;
static int fakeSend(int fd,const char* bytes,size_t size,int flags){
  assert(fd>=0&&flags==MSG_DONTWAIT);
  if(fd==20&&memcmp(bytes,"HTTP/",5)!=0){
    if(blocked){errno=EAGAIN;return -1;}
    assert(size<=2920);
    size=size>700?700:size;
    chunks.append(bytes,size);
    return int(size);
  }
  sent.assign(bytes,size);
  return int(size)-int(shortWrite);
}
#define send fakeSend
static bool partial=false;
static int fakeRecv(int fd,char* p,size_t n,int flags){
  assert(flags==(MSG_PEEK|MSG_DONTWAIT));
  const char* raw=fd==9&&partial?"GET /":"GET / HTTP/1.1\r\n\r\n";
  assert(strlen(raw)==n);memcpy(p,raw,n);return int(n);
}
#define recv fakeRecv
uint32_t now=UINT32_MAX-20;
uint32_t millis(){return now;}
struct Socket {int id; bool ready=false,open=true;};
struct WiFiClient {
  std::shared_ptr<Socket> socket;
  int fd(){return socket?socket->id:-1;}
  int available(){return socket&&socket->ready ? (fd()==9&&partial?5:18):0;}
  bool connected(){return socket&&socket->open;}
  void stop(){socket.reset();}
};
enum Status{HC_NONE,HC_WAIT_READ};
struct WebServer {
  Status _currentStatus=HC_NONE;
  unsigned _currentVersion=1;
  String connection="keep-alive";
  bool body=false;
  String header(const char*){return connection.c_str();}
  bool hasHeader(const char*){return body;}
  void (*respond)(WebServer*)=nullptr;
  WiFiClient _currentClient;
  uint32_t _statusChange=0;
  std::deque<WiFiClient> accepted;
  struct Listener {
    std::deque<WiFiClient>& q;
    WiFiClient available(){
      if(q.empty())return {};
      auto next=q.front();q.pop_front();return next;
    }
  } _server{accepted};
  std::vector<int> handled;
  virtual void handleClient(){
    if(_currentStatus==HC_NONE){
      if(accepted.empty())return;
      _currentClient=accepted.front();accepted.pop_front();
      _currentStatus=HC_WAIT_READ;_statusChange=now;
    }
    if(!_currentClient.available())return;
    handled.push_back(_currentClient.fd());
    if(respond)respond(this);
    if(_currentClient.fd()==2)now+=510;
    _currentClient.stop();_currentStatus=HC_NONE;
  }
};
'''
        run_cpp(r'''
#include "dashboard_server.hpp"
int main(){
  {
    DashboardServer d;
    auto a=std::make_shared<Socket>(Socket{9,true});
    auto phone=std::make_shared<Socket>(Socket{10,true});
    partial=true;
    d.accepted={{a},{phone}};d.handleClient();d.handleClient();
    assert(d.handled.size()==1&&d.handled.back()==10);
    partial=false;d.handleClient();assert(d.handled.back()==9);
    partial=true;d.accepted={{a}};d.handleClient();now+=2001;d.handleClient();
    assert(d.incompleteHeaders==1&&a.use_count()==1);partial=false;
    static const uint8_t body[5000]={1,2,3};
    d.respond=[](WebServer* server){
      if(server->_currentClient.fd()==20)
        static_cast<DashboardServer*>(server)->sendAsset("text/html",body,sizeof body);
    };
    auto slow=std::make_shared<Socket>(Socket{20,true});
    d.accepted={{slow},{phone}};d.handleClient();
    assert(sent.find("Content-Length: 5000\r\n")!=std::string::npos);
    blocked=true;d.handleClient();assert(d.handled.back()==10&&chunks.empty());
    blocked=false;
    for(int i=0;i<10;i++){now+=10;d.handleClient();}
    assert(chunks.size()==sizeof body&&!memcmp(chunks.data(),body,sizeof body));
    assert(!d.assetFailures&&slow.use_count()==1);
    d.accepted={{slow}};d.handleClient();now+=6001;d.handleClient();
    assert(d.assetFailures==1&&slow.use_count()==1);
  }
  {
    DashboardServer d;
    d.respond=[](WebServer* server){
      server->_currentClient.socket->ready=false;
      static_cast<DashboardServer*>(server)->sendDashboard("{\"linked\":true}");
    };
    auto phone=std::make_shared<Socket>(Socket{10,true});
    d.accepted={{phone}};
    d.handleClient();
    assert(sent.find("Content-Length: 15\r\nConnection: keep-alive\r\n\r\n{\"linked\":true}")!=std::string::npos);
    for(unsigned i=0;i<120;i++){
      now+=500;phone->ready=true;d.handleClient();
    }
    assert(d.statusReads==121 && d.statusReused==120 && d.handled.size()==121);
    auto other=std::make_shared<Socket>(Socket{11,true});
    auto third=std::make_shared<Socket>(Socket{12,true});
    d.accepted={{other},{third}};d.handleClient();d.handleClient();
    assert(third.use_count()==1 && sent.find("Connection: close")!=std::string::npos);
    now+=2001;d.handleClient();assert(phone.use_count()==1 && other.use_count()==1);
    d.connection="close";phone->ready=true;d.accepted={{phone}};d.handleClient();
    assert(phone.use_count()==1);
    d.connection="";d.body=true;phone->ready=true;d.accepted={{phone}};d.handleClient();
    assert(phone.use_count()==1);
    d.body=false;d._currentVersion=0;phone->ready=true;d.accepted={{phone}};d.handleClient();
    assert(phone.use_count()==1);
    d._currentVersion=1;shortWrite=true;phone->ready=true;d.accepted={{phone}};d.handleClient();
    assert(phone.use_count()==1 && d.statusWriteFailures==1);
    shortWrite=false;
  }
  now=UINT32_MAX-20;
  DashboardServer s;
  auto a=std::make_shared<Socket>(Socket{1});
  auto b=std::make_shared<Socket>(Socket{2,true});
  s.accepted={{a},{b}};
  s.handleClient();assert(s.handled.empty()&&s.deferred==1);
  s.handleClient();assert(s.handled.size()==1&&s.handled[0]==2);
  assert(s.longestMs==510&&s.slow==1);
  a->ready=true;s.handleClient();assert(s.handled.size()==2&&s.handled[1]==1);
  a->ready=false;
  s.accepted={{a},{a},{a},{b}};
  for(int i=0;i<4;++i)s.handleClient();
  assert(s.accepted.empty()&&s.handled.back()==2&&s.handled.size()==3);
  auto c=std::make_shared<Socket>(Socket{3});
  s.accepted={{c}};s.handleClient();
  assert(a.use_count()==3); // only two of the three idle sockets remain
  c->ready=true;s.handleClient();assert(s.handled.back()==3);
  now+=1001;s.handleClient();
  assert(a.use_count()==1);
  s.accepted={{a}};s.handleClient();a->open=false;
  s.handleClient();assert(a.use_count()==1);
}
''', {'WebServer.h': server})

    def test_vehicle_address_type_order_and_failure_states(self):
        code = (SRC / 'route_ble.cpp').read_text()
        labels = code[code.index('NimBLEUUID vehicleUuid'):code.index('struct Credentials')]
        page = (ROOT / 'web/index.html').read_text()
        messages = page[page.index('const routeStates'):page.index('let navReading')]
        for label in re.findall(r'"([a-z_]+)"', labels):
            self.assertRegex(messages, r'\b' + label + r':')
        # The pointer overload in NimBLE 2.3.6 reverses getVal()'s native bytes.
        harness = r'''
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
struct NimBLEAddress{
  uint8_t raw[6]{},type=0;
  NimBLEAddress()=default;
  NimBLEAddress(const uint8_t* p,uint8_t t):type(t){std::reverse_copy(p,p+6,raw);}
  auto getVal()const{return raw;}
  auto getType()const{return type;}
};
struct NimBLEAdvertisedDevice{
  std::string name;
  NimBLEAddress address;
  bool haveName()const{return !name.empty();}
  auto getName()const{return name;}
  auto getAddress()const{return address;}
};
NimBLEAddress target;
int stage=0,lock=0;
void portENTER_CRITICAL(int*){}
void portEXIT_CRITICAL(int*){}
struct NimBLEUUID{
  uint32_t id;
  NimBLEUUID(uint32_t a,uint16_t b,uint16_t c,uint64_t d):id(a){
    assert(b==0xb2d1&&c==0x43f0&&d==0x9b88960cebf8b91eULL);
  }
  bool operator==(const NimBLEUUID& other)const{return id==other.id;}
};
NimBLEUUID vehicleUuid(uint32_t);
struct NimBLERemoteCharacteristic {
  uint32_t id;
  auto getUUID(){return vehicleUuid(id);}
  bool canWrite(){assert(id==0x212);return stage!=7;}
  bool canIndicate(){return stage!=8&&stage!=10;}
  bool canNotify(){return stage==10;}
  template<class T>bool subscribe(bool notify,T,bool ack){
    assert(id==0x213&&notify==(stage==10)&&ack);return stage!=4;
  }
} tx{0x212},rx{0x213},other{0x214};
struct Service{
  uint32_t id;
  auto getUUID(){return vehicleUuid(id);}
  std::vector<NimBLERemoteCharacteristic*> getCharacteristics(bool refresh){
    assert(id==0x211&&refresh);
    if(stage==5)return {&other,&rx};
    if(stage==6)return {&tx,&other};
    return {&other,&rx,&tx};
  }
} svc{0x211},unrelated{0x1812};
struct NimBLEClient {
  void setConnectTimeout(unsigned){}
  bool connect(const NimBLEAddress& a){
    assert(!memcmp(a.getVal(),target.getVal(),6)&&a.getType()==target.getType());
    return stage!=2;
  }
  bool isConnected(){return stage!=9;}
  std::vector<Service*> getServices(bool refresh){
    assert(refresh);
    if(stage==3)return {&unrelated};
    return {&unrelated,&svc};
  }
} client;
struct NimBLEDevice{static auto createClient(){return stage==1?nullptr:&client;}};
using StreamBufferHandle_t=void*;
size_t xStreamBufferSend(void*,void*,size_t n,int){return n;}
struct Crypto{};
template<class T>struct Session{};
'''
        radio = code[code.index('struct Radio {'):code.index('Bytes vin()')]
        connect = code[code.index('bool openConnection('):code.index('void startSession()')]
        beacon = code[code.index('void advertisement('):code.index('void idle(')]
        run_cpp(harness + labels + radio + connect + beacon + r'''
int main(){
  Radio radio;link=&radio;
  strcpy(radio.name,"S0123456789abcdefC");
  const uint8_t bytes[]={0xc7,0x23,0x01,0x45,0x56,0x67};
  for(uint8_t type:{0,1}){
    target=NimBLEAddress(bytes,type);
    NimBLEAddress restored;
    assert(!recent.take(restored,10));
    recent.remember(target,UINT32_MAX-100);
    assert(recent.take(restored,50)&&restored.getType()==type&&!memcmp(target.raw,restored.raw,6));
    assert(!recent.take(restored,51));
    recent.remember(target,100);
    assert(!recent.take(restored,900100));
    NimBLEAdvertisedDevice d{radio.name,target};
    radio.scan=false;radio.matched=false;advertisement(&d);assert(!radio.matched);
    radio.scan=true;d.name="S0123456789abcd00C";advertisement(&d);assert(!radio.matched);
    d.name=radio.name;advertisement(&d);assert(radio.matched);
    d.address={};advertisement(&d);
    State failure=Empty;stage=0;assert(openConnection(failure));
    assert(radio.tx==&tx);
    for(auto expected:{Busy,LinkFailed,ServiceFailed,SubscribeFailed,TxMissing,RxMissing,
                       TxMissing,RxMissing,Disconnected}){
      ++stage;assert(!openConnection(failure));assert(failure==expected);
    }
    stage=10;assert(openConnection(failure)&&radio.tx==&tx);
  }
}
''')
