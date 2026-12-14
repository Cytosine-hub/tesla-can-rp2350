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
    def test_buttons_only_need_radio_for_clients_or_automatic_reconnect(self):
        worker = (SRC / 's3xy_ble.cpp').read_text()
        button_demand = worker[worker.index('static bool needsButtonRadio()'):worker.index('static bool encrypted(')]
        run_cpp(r'''
#include <cassert>
struct Peer {bool used=false,autoConnect=false;} peers[3];
bool autoConnect=true,paused[3]={},clients[3]={};
''' + button_demand + r'''
int main(){
  assert(!needsButtonRadio());
  peers[2].used=true;assert(!needsButtonRadio());
  peers[2].autoConnect=true;assert(needsButtonRadio());
  paused[2]=true;assert(!needsButtonRadio());
  paused[2]=false;autoConnect=false;assert(!needsButtonRadio());
  clients[0]=true;assert(needsButtonRadio());
}
''')

    def test_navigation_wakes_on_new_demand_and_blocks_when_idle(self):
        code = (SRC / 'route_ble.cpp').read_text()
        worker = (SRC / 's3xy_ble.cpp').read_text()
        requested = code[code.index('bool requested()'):code.index('void disconnect()')]
        suspend = code[code.index('void suspend('):code.index('bool schedule(')]
        radio = code[code.index('bool needsRadio()'):code.index('void shutdown()')]
        wake = code[code.index('void appendStatus('):code.index('  portENTER_CRITICAL', code.index('void appendStatus('))]
        schedule = worker[worker.index('    if(!stillWanted()&&(route_ble::configured()'):worker.index('    wait=initialized&&stillWanted()')]
        run_cpp(r'''
#include <atomic>
#include <cassert>
#include <cstdint>
uint32_t now=UINT32_MAX-2200;
uint32_t millis(){return now;}
bool enqueue=true;
unsigned wakes=0, stops=0, steps=0;
namespace route_ble {std::atomic<uint32_t> demand{0};}
namespace s3xy {
enum class Op {NavWake};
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
''' + requested + suspend + radio + wake + r'''
}
}
bool stillWanted(){return false;}
bool ensure(){return true;}
void stopRadio(){++stops;}
constexpr int portMAX_DELAY=-1;
int pdMS_TO_TICKS(int ms){return ms;}
int tick(){
  static bool navOwner=false;
  int wait=0;
  do {
''' + schedule + r'''
  }while(false);
  return wait;
}
int main(){
  using namespace route_ble;
  int out=0;
  appendStatus(out,true);assert(!wakes&&!needsRadio());
  paired=true;appendStatus(out,false);assert(!wakes&&!needsRadio());
  appendStatus(out,true);assert(wakes==1&&tick()==20&&steps==1);
  now+=500;appendStatus(out,true);assert(wakes==1);
  now+=2999;assert(needsRadio()&&tick()==20);
  now++;assert(!needsRadio()&&tick()==portMAX_DELAY&&stops==1);
  enqueue=false;appendStatus(out,true);assert(!needsRadio()&&wakes==2);
  enqueue=true;appendStatus(out,true);assert(needsRadio()&&wakes==3);
  suspend(true);appendStatus(out,true);assert(!needsRadio()&&tick()==portMAX_DELAY);
  suspend(false);appendStatus(out,true);assert(wakes==4&&tick()==20);
  now+=3000;pairing=true;assert(needsRadio()&&tick()==20);
  pairing=false;assert(tick()==portMAX_DELAY);
}
''')

    def test_preconnect_does_not_block_status_or_consume_data(self):
        server = r'''
#include <cassert>
#include <cstdint>
#include <deque>
#include <memory>
#include <vector>
uint32_t now=UINT32_MAX-20;
uint32_t millis(){return now;}
struct Socket {int id; bool ready=false,open=true;};
struct WiFiClient {
  std::shared_ptr<Socket> socket;
  int fd(){return socket?socket->id:-1;}
  bool available(){return socket&&socket->ready;}
  bool connected(){return socket&&socket->open;}
  void stop(){socket.reset();}
};
enum Status{HC_NONE,HC_WAIT_READ};
struct WebServer {
  Status _currentStatus=HC_NONE;
  WiFiClient _currentClient;
  uint32_t _statusChange=0;
  std::deque<WiFiClient> accepted;
  std::vector<int> handled;
  virtual void handleClient(){
    if(_currentStatus==HC_NONE){
      if(accepted.empty())return;
      _currentClient=accepted.front();accepted.pop_front();
      _currentStatus=HC_WAIT_READ;_statusChange=now;
    }
    if(!_currentClient.available())return;
    handled.push_back(_currentClient.fd());
    if(_currentClient.fd()==2)now+=510;
    _currentClient.stop();_currentStatus=HC_NONE;
  }
};
'''
        run_cpp(r'''
#include "dashboard_server.hpp"
int main(){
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
        labels = code[code.index('enum State'):code.index('struct Credentials')]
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
struct NimBLEUUID{NimBLEUUID(const char*){}};
const char *serviceId="",*writeId="",*notifyId="";
struct NimBLERemoteCharacteristic {
  bool canWrite(){return true;}
  bool canIndicate(){return true;}
  bool canNotify(){return false;}
  template<class T>bool subscribe(bool notify,T,bool){assert(!notify);return stage!=4;}
} ch;
struct Service{auto getCharacteristic(NimBLEUUID){return &ch;}} svc;
struct NimBLEClient {
  void setConnectTimeout(unsigned){}
  bool connect(const NimBLEAddress& a){
    assert(!memcmp(a.getVal(),target.getVal(),6)&&a.getType()==target.getType());
    return stage!=2;
  }
  auto getService(NimBLEUUID){return stage==3?nullptr:&svc;}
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
    NimBLEAdvertisedDevice d{radio.name,target};
    radio.scan=false;radio.matched=false;advertisement(&d);assert(!radio.matched);
    radio.scan=true;d.name="S0123456789abcd00C";advertisement(&d);assert(!radio.matched);
    d.name=radio.name;advertisement(&d);assert(radio.matched);
    d.address={};advertisement(&d);
    State failure=Empty;stage=0;assert(openConnection(failure));
    for(auto expected:{Busy,LinkFailed,ServiceFailed,SubscribeFailed}){
      ++stage;assert(!openConnection(failure));assert(failure==expected);
    }
  }
}
''')
