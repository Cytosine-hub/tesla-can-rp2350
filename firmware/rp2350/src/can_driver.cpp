// SPDX-License-Identifier: GPL-3.0-or-later
#include "can_driver.hpp"
#include "board_config.hpp"
#include "tesla_port/ring.hpp"
#include "hardware/clocks.h"
#include "hardware/irq.h"
#include "pico/stdlib.h"
extern "C" {
#include "can2040.h"
}
using namespace tesla_port;
namespace driver {
static SpscRing<Request, 16> requests;
static SpscRing<Reply, 32> replies;
static SpscRing<Snapshot, 8> snapshots;
static SpscRing<CanFrame, 256> received[3];
static can2040 buses[3];
static Mode modes[3] = {Mode::Silent, Mode::Silent, Mode::Silent};
static uint32_t bitrates[3] = {500000, 500000, 500000};
static volatile uint32_t drops[3]{}, lastRx[3]{}, lastId[3]{};
static volatile uint32_t epochs[3]{};
static std::atomic<uint32_t> publishedEpoch[3]{};
static uint32_t previousErrors[3]{}, testCounters[3]{}, lastTest[3]{};
static volatile uint32_t totalRx[3]{}, totalTx[3]{};
static uint32_t totalErrors[3]{};
static volatile bool seen[3]{};
static bool sent[3]{};
static constexpr uint irqNumbers[3] = {PIO0_IRQ_0, PIO1_IRQ_0, PIO2_IRQ_0};
static uint32_t nowMs() { return to_ms_since_boot(get_absolute_time()); }
static bool benchEnabled() { return !gpio_get(board::benchEnable); }

static void callback(can2040* bus, uint32_t event, can2040_msg* raw) {
  const uint8_t index = uint8_t(bus - buses);
  if (event == CAN2040_NOTIFY_TX) { ++totalTx[index]; return; }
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
  frame.epoch = epochs[index];
  std::memcpy(frame.data, raw->data, 8);
  if (!validFrame(frame)) { ++drops[index]; return; }
  seen[index] = true; lastRx[index] = frame.timestampMs; lastId[index] = frame.id;
  if (!received[index].push(frame)) ++drops[index];
}
static void irq0() { can2040_pio_irq_handler(&buses[0]); }
static void irq1() { can2040_pio_irq_handler(&buses[1]); }
static void irq2() { can2040_pio_irq_handler(&buses[2]); }

static void restart(uint8_t b, Mode mode, uint32_t bitrate, bool initialized) {
  irq_set_enabled(irqNumbers[b], false);
  if (initialized) {
    can2040_stats stats; can2040_get_statistics(&buses[b], &stats);
    totalErrors[b] += stats.parse_error - previousErrors[b];
    can2040_stop(&buses[b]);
  }
  // Set the transceiver's TXD recessive before touching direction/function.
  gpio_set_function(board::canTx[b], GPIO_FUNC_SIO);
  gpio_put(board::canTx[b], true); gpio_set_dir(board::canTx[b], GPIO_OUT);
  modes[b] = mode; bitrates[b] = bitrate; ++epochs[b]; seen[b] = false;
  sent[b] = false; previousErrors[b] = 0;
  if (mode != Mode::Disabled) {
    can2040_setup(&buses[b], b);
    can2040_callback_config(&buses[b], callback);
    // -1 is upstream can2040's silent mode: neither frames nor ACK bits leave
    // the controller. The actual transceiver TXD remains driven high above.
    can2040_start(&buses[b], clock_get_hz(clk_sys), bitrate, board::canRx[b],
                  mode == Mode::Bench ? board::canTx[b] : -1);
    irq_set_enabled(irqNumbers[b], true);
  }
  publishedEpoch[b].store(epochs[b], std::memory_order_release);
}
static ResultCode handle(const Request& request, uint32_t now) {
  const auto& c = request.command;
  if (uint32_t(now - request.receivedMs) > 500) return ResultCode::Busy;
  if (c.bus >= 3) return ResultCode::Invalid;
  if (c.operation == Operation::SetMode) {
    if (c.argument > 2) return ResultCode::Invalid;
    if (Mode(c.argument) == Mode::Bench && !benchEnabled()) return ResultCode::JumperRequired;
    restart(c.bus, Mode(c.argument), bitrates[c.bus], modes[c.bus] != Mode::Disabled);
    return ResultCode::Ok;
  }
  if (c.operation == Operation::SetBitrate) {
    if (!validBitrate(c.argument)) return ResultCode::Invalid;
    restart(c.bus, modes[c.bus], c.argument, modes[c.bus] != Mode::Disabled);
    return ResultCode::Ok;
  }
  if (c.operation != Operation::SendTest || c.argument != 0) return ResultCode::Invalid;
  const auto permission = benchPermission(benchEnabled(), modes[c.bus], sent[c.bus], now, lastTest[c.bus]);
  if (permission != ResultCode::Ok) return permission;
  const auto frame = makeTestFrame(c.bus, now, testCounters[c.bus]++);
  can2040_msg message{}; message.id = frame.id; message.dlc = frame.dlc;
  std::memcpy(message.data, frame.data, 8);
  // Same core as the CAN IRQ, as required by can2040's threading contract.
  if (can2040_transmit(&buses[c.bus], &message) != 0) return ResultCode::TxQueueFull;
  lastTest[c.bus] = now; sent[c.bus] = true; return ResultCode::Ok;
}
bool enqueue(const Request& r) { return requests.push(r); }
bool popReply(Reply& r) { return replies.pop(r); }
bool popFrame(uint8_t bus, CanFrame& f) {
  if (bus >= 3) return false;
  while (received[bus].pop(f))
    if (f.epoch == publishedEpoch[bus].load(std::memory_order_acquire)) return true;
  return false;
}
bool popSnapshot(Snapshot& s) { return snapshots.pop(s); }

void core1Main() {
  gpio_init(board::benchEnable); gpio_set_dir(board::benchEnable, GPIO_IN); gpio_pull_up(board::benchEnable);
  irq_set_exclusive_handler(PIO0_IRQ_0, irq0); irq_set_exclusive_handler(PIO1_IRQ_0, irq1);
  irq_set_exclusive_handler(PIO2_IRQ_0, irq2);
  for (uint8_t b = 0; b < 3; ++b) {
    irq_set_priority(irqNumbers[b], 0x40);
    restart(b, Mode::Silent, 500000, false);
  }
  uint32_t snapshotAt = nowMs();
  while (true) {
    const uint32_t now = nowMs();
    // Removing the physical jumper flushes pending transmissions and restores
    // real silent mode even if C3/USB disconnected or no command arrives.
    if (!benchEnabled()) for (uint8_t b = 0; b < 3; ++b)
      if (modes[b] == Mode::Bench) restart(b, Mode::Silent, bitrates[b], true);
    Request request;
    if (requests.pop(request)) {
      Reply reply{request.sequence, request.source, handle(request, now)};
      // Never wait for a slow UI on the CAN core. Missing ACK -> host timeout.
      replies.push(reply);
    }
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
      snapshots.push(snapshot);
    }
    tight_loop_contents();
  }
}
}
