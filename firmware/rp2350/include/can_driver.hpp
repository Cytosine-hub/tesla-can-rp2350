// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "tesla_port/model.hpp"
namespace driver {
struct Request {
  tesla_port::Command command{};
  uint16_t sequence = 0;
  uint8_t source = 0;  // 0=C3 UART, 1=USB; responses return only to sender
  uint32_t receivedMs = 0;
};
struct Reply { uint16_t sequence = 0; uint8_t source = 0; tesla_port::ResultCode code{}; };
struct Snapshot { uint32_t atMs = 0; bool benchJumper = false; tesla_port::BusStatus buses[3]{}; };
bool enqueue(const Request& request);
bool popReply(Reply& reply);
bool popFrame(uint8_t bus, tesla_port::CanFrame& frame);
bool popSnapshot(Snapshot& snapshot);
void core1Main();
}
