// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "tesla_port/model.hpp"
#include "console_settings.hpp"
namespace driver {
enum class Control:uint8_t {Normal,Hold,Resume,ResetStatistics,Reinitialize,Reboot,SilentOn,SilentOff};
struct Request {
  tesla_port::Command command{};
  uint16_t sequence = 0;
  uint8_t source = 0;  // 0=C3 UART, 1=USB; responses return only to sender
  uint32_t receivedMs = 0;
  Control control=Control::Normal;
};
struct Reply { uint16_t sequence = 0; uint8_t source = 0; tesla_port::ResultCode code{}; Control control=Control::Normal; tesla_port::Command command{}; };
struct Snapshot {
  uint32_t maxGap=0, restarts=0, serviceQueued=0, serviceCompleted=0;
  uint32_t atMs = 0; bool benchJumper = false; tesla_port::BusStatus buses[3]{};
};
bool enqueue(const Request& request);
bool popReply(Reply& reply);
bool popFrame(uint8_t bus, tesla_port::CanFrame& frame);
bool popSnapshot(Snapshot& snapshot);
struct BusinessReply {uint32_t token=0,generation=0;bool accepted=false;};
bool submitBusiness(const tesla_port::CanFrame&,uint32_t token,uint32_t generation,uint8_t kind,uint32_t deadline);
void revokeBusiness(uint16_t mask,uint32_t throughToken);
void businessGeneration(uint32_t generation);
bool popBusinessReply(BusinessReply&);
// Caller must have halted core1 behind Hold ACK.
void resetMaintenanceQueues();
bool held();
bool silentLocked();
// Set by core0 before the initial multicore_launch_core1.
void setBootCanSettings(const console::CanSettings& settings);
void core1Main();
}
