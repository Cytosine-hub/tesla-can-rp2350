// SPDX-License-Identifier: GPL-3.0-or-later
// Run the actual core1 driver against fake GPIO/PIO, without opening devices.
// These assertions cover software ordering/gates, not electrical waveforms.
#include <cassert>
#include <cstdio>
#include <vector>
#include "../firmware/rp2350/src/can_driver.cpp"

struct Pin {bool high=false,out=false;uint function=0;};
static Pin pins[30];
static bool jumper=false;
static uint32_t at=100,transmits=0,stops=0;
static std::vector<int> txPins;
struct StopLoop {};
void gpio_put(uint p,bool v){pins[p].high=v;}
void gpio_set_dir(uint p,bool v){pins[p].out=v;}
void gpio_set_function(uint p,uint f){
  if(f==GPIO_FUNC_SIO)assert(pins[p].high&&pins[p].out);
  pins[p].function=f;
}
void gpio_init(uint){}
void gpio_pull_up(uint){}
bool gpio_get(uint){return !jumper;}
void irq_set_enabled(uint,bool){}
void irq_set_priority(uint,uint){}
void irq_set_exclusive_handler(uint,void(*)()){}
uint32_t clock_get_hz(uint){return 150000000;}
uint32_t save_and_disable_interrupts(){return 0;}
void restore_interrupts(uint32_t){}
uint64_t get_absolute_time(){return at;}
uint32_t to_ms_since_boot(uint64_t t){return uint32_t(t);}
uint64_t time_us_64(){return uint64_t(at)*1000;}
void tight_loop_contents(){throw StopLoop{};}
extern "C" {
void can2040_setup(can2040* cd,uint32_t pio){*cd={};cd->pio_num=pio;}
void can2040_callback_config(can2040* cd,can2040_rx_cb cb){cd->rx_cb=cb;}
void can2040_start(can2040* cd,uint32_t,uint32_t,int32_t rx,int32_t tx){
  cd->gpio_rx=rx;cd->gpio_tx=tx;txPins.push_back(tx);
  if(tx>=0){assert(!driver::silentPolicy);assert(driver::modes[cd->pio_num]==Mode::Vehicle||jumper);pins[tx].function=6;}
}
void can2040_stop(can2040* cd){
  const auto& pin=pins[board::canTx[cd->pio_num]];
  assert(pin.high&&pin.out&&pin.function==GPIO_FUNC_SIO);++stops;
}
void can2040_get_statistics(can2040* cd,can2040_stats* stats){*stats=cd->stats;}
void can2040_pio_irq_handler(can2040*){}
int can2040_transmit(can2040* cd,can2040_msg*){
  assert(cd->gpio_tx>=0&&!driver::silentLocked());assert(driver::modes[cd->pio_num]==Mode::Vehicle||jumper);++transmits;return 0;
}
}
static ResultCode control(driver::Control c){return driver::handle({{},1,1,at,c},at);}
static ResultCode command(Operation op,uint8_t bus,uint32_t arg){return driver::handle({{op,bus,arg},1,1,at},at);}
static void boot(){try{driver::core1Main();}catch(const StopLoop&){} }
static CanFrame businessFrame(){CanFrame f;f.bus=0;f.id=0x370;f.dlc=8;f.epoch=driver::epochs[0];return f;}
static void drainReplies(){driver::BusinessReply reply;while(driver::popBusinessReply(reply)){} }
static void complete(uint8_t bus){driver::callback(&driver::buses[bus],CAN2040_NOTIFY_TX,nullptr);}
int main(){
  boot();
  assert(!driver::silentLocked()&&txPins.size()==3&&transmits==0);
  for(uint8_t b=0;b<3;++b)assert(driver::modes[b]==Mode::Vehicle&&txPins[b]==board::canTx[b]);
  console::CanSettings saved;
  saved.modes[0]=Mode::Bench;saved.modes[2]=Mode::Disabled;saved.bitrates[1]=250000;
  driver::setBootCanSettings(saved);
  boot();
  assert(driver::silentLocked()&&driver::modes[0]==Mode::Silent&&driver::modes[1]==Mode::Silent);
  assert(driver::modes[2]==Mode::Disabled&&driver::bitrates[1]==250000&&driver::buses[1].gpio_tx==-1);
  jumper=true;
  boot();
  assert(!driver::silentLocked()&&driver::modes[0]==Mode::Bench&&driver::modes[2]==Mode::Disabled);
  jumper=false;
  saved={};saved.setSilent(true);
  driver::setBootCanSettings(saved);
  txPins.clear();
  boot();assert(driver::silentLocked()&&txPins.size()==3);
  for(auto p:txPins)assert(p==-1);
  for(uint8_t b=0;b<3;++b){
    assert(command(Operation::SetMode,b,3)==ResultCode::NotBench);
    assert(command(Operation::SetMode,b,2)==ResultCode::JumperRequired);
  }
  assert(command(Operation::SetMode,0,4)==ResultCode::Invalid);
  assert(command(Operation::SendTest,0,0)==ResultCode::NotBench);
  driver::businessGeneration(1);
  assert(driver::submitBusiness(businessFrame(),1,1,0,at+80));
  driver::serviceBusiness(at);assert(transmits==0);drainReplies();

  // No jumper and no separate per-feature execution authorization.
  assert(control(driver::Control::SilentOff)==ResultCode::Ok);
  assert(!driver::silentLocked()&&transmits==0);
  for(uint8_t b=0;b<3;++b)assert(driver::modes[b]==Mode::Vehicle&&driver::buses[b].gpio_tx==board::canTx[b]);
  driver::enforceBenchJumper();assert(!driver::silentLocked());
  // Every module slot uses the same real sink on every physical bus.
  const uint32_t ids[]={0x3fd,0x249,0x339,0x3fd,0x370,0x3c2,0x229,0x399,0x3e9,0x082,0x293,0x334};
  for(uint8_t bus=0;bus<3;++bus)for(uint8_t kind=0;kind<12;++kind){
    auto f=businessFrame();f.bus=bus;f.epoch=driver::epochs[bus];f.id=ids[kind];f.dlc=f.id==0x249?4:8;
    if(kind==11&&bus==1){f.id=0x331;f.dlc=6;}
    assert(driver::submitBusiness(f,100+kind,1,kind,at+80));
    const auto before=transmits;driver::serviceBusiness(at);assert(transmits==before+1);
    driver::BusinessReply result;assert(driver::popBusinessReply(result)&&result.accepted);
    if(f.id==0x331){
      assert(driver::serviceQueued==1&&driver::serviceCompleted==0);
      can2040_msg msg{};msg.id=f.id;msg.dlc=f.dlc;
      driver::callback(&driver::buses[bus],CAN2040_NOTIFY_TX,&msg);
    }else complete(bus);
  }
  assert(transmits==36&&driver::serviceQueued==1&&driver::serviceCompleted==1);
  assert(command(Operation::SendTest,0,0)==ResultCode::JumperRequired); // synthetic traffic stays Bench-only

  auto stale=businessFrame();
  assert(driver::submitBusiness(stale,2,1,0,at+80));driver::serviceBusiness(at);assert(transmits==37);
  assert(driver::submitBusiness(stale,3,1,0,at+80));driver::serviceBusiness(at);assert(driver::isPending(0));
  assert(driver::submitBusiness(stale,4,1,1,at+80)); // remains in the cross-core queue
  const auto oldEpoch=driver::epochs[0],oldStops=stops;
  assert(control(driver::Control::SilentOn)==ResultCode::Ok);
  assert(driver::silentLocked()&&stops>oldStops&&!driver::isPending(0));
  for(uint8_t b=0;b<3;++b){assert(!driver::outstanding[b]);assert(driver::modes[b]==Mode::Silent&&driver::buses[b].gpio_tx==-1);}
  assert(driver::epochs[0]!=oldEpoch);
  assert(command(Operation::SetBitrate,0,250000)==ResultCode::Ok&&driver::buses[0].gpio_tx==-1);
  driver::serviceBusiness(at);assert(transmits==37);drainReplies();
  // Old epoch, old generation and expired commands never replay after unlock.
  assert(driver::submitBusiness(stale,5,1,0,at+80));
  assert(control(driver::Control::SilentOff)==ResultCode::Ok);
  driver::serviceBusiness(at);assert(transmits==37);drainReplies();
  assert(driver::submitBusiness(businessFrame(),6,0,0,at+80));driver::serviceBusiness(at);assert(transmits==37);drainReplies();
  assert(driver::submitBusiness(businessFrame(),7,1,0,at-1));driver::serviceBusiness(at);assert(transmits==37);drainReplies();
  assert(command(Operation::SetBitrate,0,500000)==ResultCode::Ok&&driver::buses[0].gpio_tx==board::canTx[0]);
  auto invalid=businessFrame();invalid.id=0x123;assert(!driver::submitBusiness(invalid,8,1,0,at+80));

  // The loop timestamp may predate a bus restart. Recheck at admission.
  auto r79=businessFrame();r79.id=0x3fd;
  assert(driver::submitBusiness(r79,9,1,0,at));++at;
  driver::serviceBusiness(at-1);assert(transmits==37);drainReplies();
  assert(driver::submitBusiness(r79,10,1,0,at+2));driver::serviceBusiness(at);
  assert(driver::outstanding[0]);at+=3;driver::serviceBusiness(at);
  assert(!driver::outstanding[0]&&driver::epochs[0]!=r79.epoch);
  // Disabled ports stay disabled; all other ports follow the global switch.
  assert(command(Operation::SetMode,2,0)==ResultCode::Ok);
  assert(control(driver::Control::SilentOn)==ResultCode::Ok&&driver::modes[2]==Mode::Disabled);
  assert(control(driver::Control::SilentOff)==ResultCode::Ok&&driver::modes[2]==Mode::Disabled);
  assert(command(Operation::SetMode,2,3)==ResultCode::Ok);
  // A Bench jumper loss restores global silence, including Vehicle ports.
  jumper=true;assert(command(Operation::SetMode,0,2)==ResultCode::Ok);
  assert(command(Operation::SendTest,0,0)==ResultCode::Ok);complete(0);
  jumper=false;driver::enforceBenchJumper();assert(driver::silentLocked());
  for(uint8_t b=0;b<3;++b)assert(driver::modes[b]==Mode::Silent&&driver::buses[b].gpio_tx==-1);
  jumper=true;driver::enforceBenchJumper();assert(driver::silentLocked());
  assert(control(driver::Control::Hold)==ResultCode::Ok&&driver::silentLocked());
  assert(control(driver::Control::SilentOff)==ResultCode::Busy);
  assert(control(driver::Control::SilentOn)==ResultCode::Ok);
  for(auto m:driver::modes)assert(m==Mode::Disabled);
  assert(control(driver::Control::Resume)==ResultCode::Ok&&driver::silentLocked());
  assert(control(driver::Control::SilentOff)==ResultCode::Ok);
  assert(control(driver::Control::Reinitialize)==ResultCode::Ok&&driver::silentLocked());
  assert(driver::handle({{},1,1,at-501,driver::Control::SilentOff},at)==ResultCode::Busy&&driver::silentLocked());

  // Revocation covers the cross-core queue, core1 pending and PIO outstanding.
  assert(control(driver::Control::SilentOff)==ResultCode::Ok);
  const auto beforeRevoke=transmits;
  assert(driver::submitBusiness(businessFrame(),500,1,0,at+80));
  driver::revokeBusiness(1u<<0,500);driver::serviceBusiness(at);
  assert(transmits==beforeRevoke);drainReplies();
  assert(driver::submitBusiness(businessFrame(),501,1,0,at+80));driver::serviceBusiness(at);
  assert(transmits==beforeRevoke+1&&driver::outstanding[0]);drainReplies();
  assert(driver::submitBusiness(businessFrame(),502,1,0,at+80));driver::serviceBusiness(at);
  assert(driver::isPending(0));
  driver::revokeBusiness(1u<<0,502);driver::serviceBusiness(at);
  assert(!driver::outstanding[0]&&!driver::isPending(0)&&transmits==beforeRevoke+1);drainReplies();
  assert(driver::submitBusiness(businessFrame(),503,1,0,at+80));driver::serviceBusiness(at);
  assert(transmits==beforeRevoke+2);complete(0);drainReplies();
  // Sparse slots are visited in ascending order even when submitted in reverse.
  for(unsigned slot:{15u,7u,0u})
    assert(driver::submitBusiness(businessFrame(),600+slot,1,slot,at+80));
  driver::serviceBusiness(at);
  assert(driver::outstandingKind[0]==0&&driver::isPending(7)&&driver::isPending(15));
  complete(0);driver::serviceBusiness(at);
  assert(driver::outstandingKind[0]==7&&!driver::isPending(7)&&driver::isPending(15));
  complete(0);driver::businessGeneration(2);driver::serviceBusiness(at);
  assert(!driver::pendingMask&&!driver::outstanding[0]);
  // Optional wake replay has a separate, lower-priority slot and a newer
  // real 0x331 preempts queued replay without discarding the normal response.
  auto restore=businessFrame();restore.id=0x331;restore.dlc=6;restore.bus=1;
  restore.epoch=driver::epochs[1];restore.timestampMs=at;
  const auto beforeReplay=transmits;
  assert(driver::submitBusiness(restore,701,2,14,at+20));
  assert(driver::submitBusiness(restore,702,2,11,at+80));
  driver::serviceBusiness(at);assert(driver::outstandingKind[1]==11&&transmits==beforeReplay+1);
  assert(driver::isPending(14));complete(1);++at;
  can2040_msg stock{};stock.id=0x331;stock.dlc=6;driver::callback(&driver::buses[1],CAN2040_NOTIFY_RX,&stock);
  driver::serviceBusiness(at);assert(!driver::isPending(14)&&transmits==beforeReplay+1);
  assert(driver::submitBusiness(restore,703,2,13,at+20));
  driver::serviceBusiness(at);assert(!driver::isPending(13)&&transmits==beforeReplay+1);
  std::puts("Global silent/real output, all module slots/buses, GPIO order, queue flush and stale-frame gates passed (fake hardware)");
}
