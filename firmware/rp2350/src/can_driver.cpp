// SPDX-License-Identifier: GPL-3.0-or-later
#include "can_driver.hpp"
#include "board_config.hpp"
#include "can_tx_safety.hpp"
#include "tesla_port/ring.hpp"
#include "tesla_port/deferred_sink.hpp"
#include "hardware/clocks.h"
#include "hardware/irq.h"
#include "hardware/sync.h"
#include "pico/stdlib.h"
extern "C" {
#include "can2040.h"
}
using namespace tesla_port;
namespace driver {
static std::atomic<bool> administrativeHold{false};
static std::atomic<bool> silentLock{true};
// Core1 policy is changed before rebuilding PIO. The atomic state is published
// only after all three physical outputs have reached the requested mode.
static bool silentPolicy=true;
static SpscRing<Request, 16> requests;
static SpscRing<Reply, 32> replies;
static SpscRing<Snapshot, 8> snapshots;
static SpscRing<CanFrame, 256> received[3];
struct Intent{CanFrame frame{};uint32_t token=0,generation=0,deadline=0;uint8_t kind=0;};
static SpscRing<Intent,32> businessRequests;static SpscRing<BusinessReply,64> businessReplies;
static std::atomic<uint32_t> requestedGeneration{0};static uint32_t activeGeneration=0;
static std::atomic<uint32_t> revokedThrough[16]{};
static uint32_t outstandingToken[3]{};static uint8_t outstandingKind[3]{255,255,255};
static bool revoked(uint8_t kind,uint32_t token){if(kind>=16)return false;const auto last=revokedThrough[kind].load(std::memory_order_acquire);return last&&int32_t(token-last)<=0;}
// Only core1 mutates the mask during operation. Low bits retain priority
// and the empty case never walks the 16 inactive slots.
static Intent pending[16];
static uint16_t pendingMask=0;
static bool isPending(uint8_t kind){return pendingMask&(1u<<kind);}
static void finishPending(const Intent& intent,bool accepted){
  pendingMask&=~(1u<<intent.kind);
  businessReplies.push({intent.token,intent.generation,accepted});
}
static volatile bool outstanding[3]{};static uint32_t outstandingDeadline[3]{};
static can2040 buses[3];
static Mode modes[3] = {Mode::Silent, Mode::Silent, Mode::Silent};
static uint32_t bitrates[3] = {500000, 500000, 500000};
static console::CanSettings bootCan;
static bool portEnabled[3]{true, true, true};
static volatile uint32_t drops[3]{}, lastRx[3]{}, lastId[3]{},lastServiceRx[3]{};
static volatile bool serviceRxSeen[3]{};
static volatile uint32_t epochs[3]{};
static std::atomic<uint32_t> publishedEpoch[3]{};
static uint32_t previousErrors[3]{}, testCounters[3]{}, lastTest[3]{};
static uint32_t portRestarts=0,serviceQueued=0;
static volatile uint32_t serviceCompleted=0;
static volatile uint32_t totalRx[3]{}, totalTx[3]{};
static uint32_t totalErrors[3]{};
static volatile bool seen[3]{};
static bool sent[3]{};
static constexpr uint irqNumbers[3] = {PIO0_IRQ_0, PIO1_IRQ_0, PIO2_IRQ_0};
static uint32_t nowMs() { return to_ms_since_boot(get_absolute_time()); }
static bool benchEnabled() { return !gpio_get(board::benchEnable); }

static void callback(can2040* bus, uint32_t event, can2040_msg* raw) {
  const uint8_t index = uint8_t(bus - buses);
  if (event == CAN2040_NOTIFY_TX) {
    if (raw && raw->id==0x331 && raw->dlc==6) ++serviceCompleted;
    ++totalTx[index]; outstanding[index]=false;return;
  }
  if (event == CAN2040_NOTIFY_ERROR) { ++drops[index]; return; }
  if (event != CAN2040_NOTIFY_RX) return;
  ++totalRx[index];
  // CAN permits DLC 9..15 with eight data bytes, but the application contract
  // deliberately rejects them rather than silently normalizing malformed input.
  if (raw->dlc > 8) { ++drops[index]; return; }
  CanFrame frame;
  frame.bus = index; frame.id = raw->id & 0x1fffffffu;
  frame.flags = ((raw->id & CAN2040_ID_EFF) ? 1 : 0) | ((raw->id & CAN2040_ID_RTR) ? 2 : 0);
  frame.dlc = uint8_t(raw->dlc); frame.timestampMs = nowMs();
  frame.epoch = epochs[index];frame.timestampUs=time_us_64();
  std::memcpy(frame.data, raw->data, 8);
  if (!validFrame(frame)) { ++drops[index]; return; }
  if(frame.id==0x331&&frame.dlc==6&&!frame.flags){lastServiceRx[index]=frame.timestampMs;serviceRxSeen[index]=true;}
  seen[index] = true; lastRx[index] = frame.timestampMs; lastId[index] = frame.id;
  if (!received[index].push(frame)) ++drops[index];
}
static void irq0() { can2040_pio_irq_handler(&buses[0]); }
static void irq1() { can2040_pio_irq_handler(&buses[1]); }
static void irq2() { can2040_pio_irq_handler(&buses[2]); }

static void restart(uint8_t b, Mode mode, uint32_t bitrate, bool initialized) {
  irq_set_enabled(irqNumbers[b], false);
  // Disconnect physical TX first, including while flushing the old PIO queue.
  holdTxdRecessive(board::canTx[b]);
  if ((mode == Mode::Vehicle && silentPolicy) ||
      (mode == Mode::Bench && (silentPolicy || !benchEnabled())))
    mode = Mode::Silent;
  if (initialized) {
    ++portRestarts;
    can2040_stats stats; can2040_get_statistics(&buses[b], &stats);
    totalErrors[b] += stats.parse_error - previousErrors[b];
    can2040_stop(&buses[b]);
  }
  outstanding[b]=false;
  modes[b] = mode; bitrates[b] = bitrate; ++epochs[b]; seen[b] = false;serviceRxSeen[b]=false;
  sent[b] = false; previousErrors[b] = 0;
  if (mode != Mode::Disabled) {
    can2040_setup(&buses[b], b);
    can2040_callback_config(&buses[b], callback);
    // -1 is upstream can2040's silent mode: neither frames nor ACK bits leave
    // the controller. The actual transceiver TXD remains driven high above.
    can2040_start(&buses[b], clock_get_hz(clk_sys), bitrate, board::canRx[b],
                  (mode == Mode::Bench || mode == Mode::Vehicle) ? board::canTx[b] : -1);
    irq_set_enabled(irqNumbers[b], true);
  }
  publishedEpoch[b].store(epochs[b], std::memory_order_release);
}
static void applySilentTest(bool enabled) {
  silentPolicy=enabled;
  while(pendingMask)finishPending(pending[__builtin_ctz(pendingMask)],false);
  // Rebuild every active bus and change epoch even on a repeated request:
  // nothing queued before this acknowledged transition can be replayed.
  for(uint8_t b=0;b<3;++b)
    restart(b,(!portEnabled[b]||administrativeHold.load(std::memory_order_relaxed))?Mode::Disabled:enabled?Mode::Silent:Mode::Vehicle,
            bitrates[b],modes[b]!=Mode::Disabled);
  silentLock.store(enabled,std::memory_order_release);
}
static ResultCode handle(const Request& request, uint32_t now) {
  const auto& c = request.command;
  if (uint32_t(now - request.receivedMs) > 500) return ResultCode::Busy;
  if(request.control!=Control::Normal){
    if(request.control==Control::SilentOff){
      if(administrativeHold.load(std::memory_order_relaxed))return ResultCode::Busy;
      applySilentTest(false);
    }
    else if(request.control==Control::SilentOn){
      applySilentTest(true);
    }
    else if(request.control==Control::Hold||request.control==Control::Reboot){silentPolicy=true;for(uint8_t b=0;b<3;++b)restart(b,Mode::Disabled,bitrates[b],modes[b]!=Mode::Disabled);silentLock.store(true,std::memory_order_release);administrativeHold.store(true,std::memory_order_release);}
    else if(request.control==Control::Resume||request.control==Control::Reinitialize){administrativeHold.store(false,std::memory_order_release);applySilentTest(true);}
    else if(request.control==Control::ResetStatistics){const uint32_t irq=save_and_disable_interrupts();for(uint8_t b=0;b<3;++b){totalRx[b]=totalTx[b]=drops[b]=totalErrors[b]=0;if(modes[b]!=Mode::Disabled){can2040_stats stats;can2040_get_statistics(&buses[b],&stats);previousErrors[b]=stats.parse_error;}}restore_interrupts(irq);}
    else return ResultCode::Invalid;
    return ResultCode::Ok;
  }
  if(administrativeHold.load(std::memory_order_relaxed)&&!(c.operation==Operation::SetMode&&c.argument==0))return ResultCode::Busy;
  if (c.bus >= 3) return ResultCode::Invalid;
  if (c.operation == Operation::SetMode) {
    if (c.argument > uint8_t(Mode::Vehicle)) return ResultCode::Invalid;
    if (Mode(c.argument) == Mode::Bench && !benchEnabled()) return ResultCode::JumperRequired;
    if ((Mode(c.argument) == Mode::Bench || Mode(c.argument) == Mode::Vehicle) && silentPolicy) return ResultCode::NotBench;
    portEnabled[c.bus] = Mode(c.argument) != Mode::Disabled;
    restart(c.bus, Mode(c.argument), bitrates[c.bus], modes[c.bus] != Mode::Disabled);
    return ResultCode::Ok;
  }
  if (c.operation == Operation::SetBitrate) {
    if (!validBitrate(c.argument)) return ResultCode::Invalid;
    restart(c.bus, modes[c.bus], c.argument, modes[c.bus] != Mode::Disabled);
    return ResultCode::Ok;
  }
  if (c.operation != Operation::SendTest || c.argument != 0) return ResultCode::Invalid;
  if (silentLock.load(std::memory_order_relaxed)) return ResultCode::NotBench;
  const auto permission = benchPermission(benchEnabled(), modes[c.bus], sent[c.bus], now, lastTest[c.bus]);
  if (permission != ResultCode::Ok) return permission;
  if(outstanding[c.bus])return ResultCode::TxQueueFull;
  const auto frame = makeTestFrame(c.bus, now, testCounters[c.bus]++);
  can2040_msg message{}; message.id = frame.id; message.dlc = frame.dlc;
  std::memcpy(message.data, frame.data, 8);
  // Same core as the CAN IRQ, as required by can2040's threading contract.
  if (can2040_transmit(&buses[c.bus], &message) != 0) return ResultCode::TxQueueFull;
  outstandingKind[c.bus]=255;outstanding[c.bus]=true;outstandingDeadline[c.bus]=now+80u;
  lastTest[c.bus] = now; sent[c.bus] = true; return ResultCode::Ok;
}
void revokeBusiness(uint16_t mask,uint32_t throughToken){for(unsigned k=0;k<16;++k)if(mask&(1u<<k))revokedThrough[k].store(throughToken,std::memory_order_release);}
void businessGeneration(uint32_t value){requestedGeneration.store(value,std::memory_order_release);}
bool submitBusiness(const CanFrame& f,uint32_t token,uint32_t generation,uint8_t kind,uint32_t deadline){
  return kind<16&&businessFrameAllowed(f)&&((kind!=13&&kind!=14)||f.id==0x331)&&businessRequests.push({f,token,generation,deadline,kind});
}
bool popBusinessReply(BusinessReply& out){return businessReplies.pop(out);}
static void serviceBusiness(uint32_t now){
  const uint32_t wanted=requestedGeneration.load(std::memory_order_acquire);
  if(wanted!=activeGeneration){
    pendingMask=0;
    for(uint8_t b=0;b<3;++b)
      if(outstanding[b])restart(b,modes[b],bitrates[b],modes[b]!=Mode::Disabled);
    activeGeneration=wanted;
  }
  Intent incoming;
  for(unsigned n=0;n<16&&businessRequests.pop(incoming);++n){
    if(incoming.generation!=activeGeneration||isPending(incoming.kind)){
      businessReplies.push({incoming.token,incoming.generation,false});
      continue;
    }
    pending[incoming.kind]=incoming;
    pendingMask|=1u<<incoming.kind;
  }
  for(uint8_t b=0;b<3;++b)if(outstanding[b]&&(revoked(outstandingKind[b],outstandingToken[b])||int32_t(now-outstandingDeadline[b])>0))restart(b,modes[b],bitrates[b],modes[b]!=Mode::Disabled);
  for(unsigned bits=pendingMask;bits;bits&=bits-1){
    const auto& intent=pending[__builtin_ctz(bits)];
    const auto& f=intent.frame;
    const uint8_t b=f.bus;
    const bool outputMode=modes[b]==Mode::Vehicle||(modes[b]==Mode::Bench&&benchEnabled());
    const bool allowed=!revoked(intent.kind,intent.token)&&businessFrameAllowed(f)&&intent.generation==activeGeneration&&!silentPolicy&&!administrativeHold.load(std::memory_order_relaxed)&&outputMode&&f.epoch==epochs[b]&&int32_t(intent.deadline-now)>=0;
    // A fresh stock 0x331 supersedes optional replay before it reaches the
    // controller. Normal response (kind 11) has its own higher-priority slot.
    const auto superseded=[&](){return (intent.kind==13||intent.kind==14)&&serviceRxSeen[b]&&
      (intent.kind==14?int32_t(lastServiceRx[b]-f.timestampMs)>=0:int32_t(lastServiceRx[b]-f.timestampMs)>0);};
    if(!allowed||superseded()){finishPending(intent,false);continue;}
    if(outstanding[b])continue;
    can2040_msg message{};message.id=f.id;message.dlc=f.dlc;std::memcpy(message.data,f.data,8);
    // Re-read time after queue processing and any bus restarts.
    if(revoked(intent.kind,intent.token)||int32_t(nowMs()-intent.deadline)>0){
      finishPending(intent,false);continue;
    }
    const uint32_t irq=save_and_disable_interrupts();
    if(superseded()){restore_interrupts(irq);finishPending(intent,false);continue;}
    if(can2040_transmit(&buses[b],&message)!=0){restore_interrupts(irq);continue;}
    outstandingKind[b]=intent.kind;outstandingToken[b]=intent.token;outstanding[b]=true;outstandingDeadline[b]=intent.kind==0?intent.deadline:now+80u;restore_interrupts(irq);
    if(f.id==0x331)++serviceQueued;
    finishPending(intent,true);
  }
}
void resetMaintenanceQueues(){Request request;while(requests.pop(request)){}Reply reply;while(replies.pop(reply)){}Snapshot snapshot;while(snapshots.pop(snapshot)){}CanFrame frame;for(auto& ring:received)while(ring.pop(frame)){}Intent intent;while(businessRequests.pop(intent)){}BusinessReply result;while(businessReplies.pop(result)){}pendingMask=0;for(auto& busy:outstanding)busy=false;}
bool held(){return administrativeHold.load(std::memory_order_acquire);}
bool silentLocked(){return silentLock.load(std::memory_order_acquire);}
bool enqueue(const Request& r) { return requests.push(r); }
bool popReply(Reply& r) { return replies.pop(r); }
bool popFrame(uint8_t bus, CanFrame& f) {
  if (bus >= 3) return false;
  while (received[bus].pop(f))
    if (f.epoch == publishedEpoch[bus].load(std::memory_order_acquire)) return true;
  return false;
}
bool popSnapshot(Snapshot& s) { return snapshots.pop(s); }

static void enforceBenchJumper() {
  if (benchEnabled()) return;
  for (uint8_t b = 0; b < 3; ++b)
    if (modes[b] == Mode::Bench) {applySilentTest(true);return;}
}

void setBootCanSettings(const console::CanSettings& settings) { bootCan = settings; }

static void startBuses() {
  const bool held = administrativeHold.load(std::memory_order_relaxed);
  silentPolicy = held || bootCan.silent;
  if (!benchEnabled())
    for (auto mode : bootCan.modes)
      if (mode == Mode::Bench) silentPolicy = true;
  for (uint8_t b = 0; b < 3; ++b) {
    if (held) continue;  // OTA relaunches core1 with existing ports held.
    portEnabled[b] = bootCan.modes[b] != Mode::Disabled;
    restart(b, bootCan.modes[b], bootCan.bitrates[b], false);
  }
  silentLock.store(silentPolicy, std::memory_order_release);
}

void core1Main() {
  gpio_init(board::benchEnable); gpio_set_dir(board::benchEnable, GPIO_IN); gpio_pull_up(board::benchEnable);
  irq_set_exclusive_handler(PIO0_IRQ_0, irq0); irq_set_exclusive_handler(PIO1_IRQ_0, irq1);
  irq_set_exclusive_handler(PIO2_IRQ_0, irq2);
  for (const auto irq : irqNumbers) irq_set_priority(irq, 0x40);
  startBuses();
  uint32_t snapshotAt = nowMs(), previous = snapshotAt, maxGap = 0;
  while (true) {
    const uint32_t now = nowMs();
    if(now-previous>maxGap)maxGap=now-previous;
    previous=now;
    // Removing the physical jumper flushes pending transmissions and restores
    // real silent mode even if C3/USB disconnected or no command arrives.
    enforceBenchJumper();
    Request request;
    if (requests.pop(request)) {
      Reply reply{request.sequence, request.source, handle(request, now),request.control,request.command};
      // Never wait for a slow UI on the CAN core. Missing ACK -> host timeout.
      replies.push(reply);
    }
    serviceBusiness(now);
    if (uint32_t(now - snapshotAt) >= 100) {
      snapshotAt = now; Snapshot snapshot; snapshot.atMs = now; snapshot.benchJumper = benchEnabled();
      for (uint8_t b = 0; b < 3; ++b) {
        if (modes[b] != Mode::Disabled) {
          can2040_stats stats; can2040_get_statistics(&buses[b], &stats);
          totalErrors[b] += stats.parse_error - previousErrors[b]; previousErrors[b] = stats.parse_error;
        }
        auto& out = snapshot.buses[b]; out.mode = modes[b]; out.bitrate = bitrates[b];
        out.rx = totalRx[b]; out.tx = totalTx[b]; out.errors = totalErrors[b]; out.dropped = drops[b];
        out.lastRxAgeMs = seen[b] ? uint32_t(now - lastRx[b]) : kUnknownAge;
        out.lastId = lastId[b]; out.epoch = epochs[b];
      }
      snapshot.maxGap=maxGap;
      snapshot.restarts=portRestarts;
      snapshot.serviceQueued=serviceQueued;
      snapshot.serviceCompleted=serviceCompleted;
      snapshots.push(snapshot);
    }
    tight_loop_contents();
  }
}
}
