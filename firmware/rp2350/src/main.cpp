// SPDX-License-Identifier: GPL-3.0-or-later
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/unique_id.h"
#include "hardware/uart.h"
#include "tusb.h"
#include "board_config.hpp"
#include "can_driver.hpp"
#include "tesla_port/observer.hpp"

using namespace tesla_port;
static Status status;
static Observer observer;
static Decoder decoders[2];
static uint16_t sequences[2]{};
static uint32_t streamAt[2]{}, previousEpoch[3]{};
// Core0 owns USB/UART queues. Whole packets are admitted or dropped; no
// blocking serial operation can stall core1's PIO IRQ handling.
struct Output {
  uint8_t bytes[8192]{}; uint32_t head = 0, tail = 0;
  bool enqueue(const Packet& packet) {
    uint8_t wire[kWireCapacity]; const size_t size = encodePacket(packet, wire, sizeof(wire));
    if (!size || size > sizeof(bytes) - (head - tail)) return false;
    for (size_t i = 0; i < size; ++i) bytes[(head++) % sizeof(bytes)] = wire[i];
    return true;
  }
  bool empty() const { return head == tail; }
  uint8_t front() const { return bytes[tail % sizeof(bytes)]; }
  void consume() { ++tail; }
} outputs[2];
static uint32_t nowMs() { return to_ms_since_boot(get_absolute_time()); }
static void sendStatus(uint8_t target) {
  status.uptimeMs = nowMs(); observer.append(status, status.uptimeMs);
  status.linkErrors = 0;
  for (const auto& decoder : decoders)
    status.linkErrors += decoder.counters.crcErrors + decoder.counters.malformed + decoder.counters.overflow;
  if (!outputs[target].enqueue(statusPacket(status, sequences[target]++))) ++status.streamDropped;
}
static void dispatch(uint8_t source, const Packet& p) {
  if (p.type != PacketType::Command) return;
  Command command;
  if (!readCommand(p, command)) { outputs[source].enqueue(resultPacket(p.sequence, ResultCode::Invalid)); return; }
  switch (command.operation) {
    case Operation::GetStatus:
      outputs[source].enqueue(resultPacket(p.sequence, ResultCode::Ok)); sendStatus(source); return;
    case Operation::SetCapture:
      status.capture = command.argument != 0;
      outputs[source].enqueue(resultPacket(p.sequence, ResultCode::Ok)); sendStatus(source); return;
    case Operation::SetProfile:
      observer.setProfile(Profile(command.argument));
      outputs[source].enqueue(resultPacket(p.sequence, ResultCode::Ok)); sendStatus(source); return;
    default:
      if (!driver::enqueue({command, p.sequence, source, nowMs()}))
        outputs[source].enqueue(resultPacket(p.sequence, ResultCode::Busy));
  }
}
static void pumpLinks() {
  Packet packet;
  for (unsigned budget = 0; budget < 1024 && uart_is_readable(uart1); ++budget)
    if (decoders[0].feed(uint8_t(uart_getc(uart1)), packet)) dispatch(0, packet);
  for (unsigned budget = 0; budget < 1024 && tud_cdc_available(); ++budget) {
    uint8_t byte;
    if (tud_cdc_read(&byte, 1) == 1 && decoders[1].feed(byte, packet)) dispatch(1, packet);
  }
  for (unsigned budget = 0; budget < 1024 && !outputs[0].empty() && uart_is_writable(uart1); ++budget) {
    uart_get_hw(uart1)->dr = outputs[0].front(); outputs[0].consume();
  }
  if (tud_cdc_connected()) {
    for (unsigned budget = 0; budget < 1024 && !outputs[1].empty() && tud_cdc_write_available(); ++budget) {
      const uint8_t byte = outputs[1].front();
      if (tud_cdc_write(&byte, 1) != 1) break;
      outputs[1].consume();
    }
    tud_cdc_write_flush();
  } else {
    // Do not replay telemetry/old ACKs when a USB host reconnects.
    outputs[1].tail = outputs[1].head;
  }
}
int main() {
  for (uint8_t b = 0; b < 3; ++b) {
    gpio_set_function(board::canTx[b], GPIO_FUNC_SIO);
    gpio_put(board::canTx[b], true); gpio_set_dir(board::canTx[b], GPIO_OUT);
  }
  pico_unique_board_id_t id; pico_get_unique_board_id(&id);
  status.bootId = crc32(id.id, sizeof(id.id)) ^ time_us_32();
  uart_init(uart1, board::bridgeBaud); uart_set_hw_flow(uart1, false, false);
  uart_set_format(uart1, 8, 1, UART_PARITY_NONE);
  gpio_set_function(board::bridgeTx, GPIO_FUNC_UART); gpio_set_function(board::bridgeRx, GPIO_FUNC_UART);
  tusb_init(); multicore_launch_core1(driver::core1Main);
  uint32_t lastStatus = nowMs();
  while (true) {
    tud_task(); pumpLinks();
    driver::Snapshot snapshot;
    while (driver::popSnapshot(snapshot)) {
      status.benchJumper = snapshot.benchJumper;
      for (uint8_t b = 0; b < 3; ++b) {
        if (previousEpoch[b] != snapshot.buses[b].epoch) observer.reset();
        previousEpoch[b] = snapshot.buses[b].epoch;
        status.buses[b] = snapshot.buses[b];
      }
    }
    driver::Reply reply;
    while (driver::popReply(reply)) outputs[reply.source].enqueue(resultPacket(reply.sequence, reply.code));
    for (uint8_t bus = 0; bus < 3; ++bus) {
      CanFrame frame;
      for (unsigned budget = 0; budget < 64 && driver::popFrame(bus, frame); ++budget) {
        if (previousEpoch[bus] != frame.epoch) { observer.reset(); previousEpoch[bus] = frame.epoch; }
        observer.observe(frame);
        if (status.capture) {
          for (uint8_t target = 0; target < 2; ++target) {
            // Max 50 sampled RX frames/sec/link, leaving room for status/ACK.
            const uint32_t streamNow = nowMs();
            if (uint32_t(streamNow - streamAt[target]) < 20) continue;
            streamAt[target] = streamNow;
            if (!outputs[target].enqueue(framePacket(frame, sequences[target]++))) ++status.streamDropped;
          }
        }
      }
    }
    const uint32_t now = nowMs();
    if (uint32_t(now - lastStatus) >= 500) { lastStatus = now; sendStatus(0); sendStatus(1); }
    tight_loop_contents();
  }
}
