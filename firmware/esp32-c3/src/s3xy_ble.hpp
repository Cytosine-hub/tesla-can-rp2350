// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Arduino.h>
#include "tesla_port/s3xy_session.hpp"
namespace s3xy {
// Commands are bounded worker requests, never synchronous GATT in HTTP/UART.
enum class Op:uint8_t {Off,On,Scan,Pair,Connect,Disconnect,Forget,Map,Rename,Auto,AutoMaster,Handshake,ResetAll,ClearLog,NavWake,NavPair,NavForget};
struct Request {Op op=Op::Off;uint8_t slot=0,found=0,actions[3]{};bool enabled=false;uint32_t token=0;char name[28]{};};
struct Event {tesla_port::S3xyGestureEvent gesture{};uint8_t slot=0,action=0;};
bool request(const Request& command);
bool pop(Event& event);
bool radioActive();
bool enabled();
bool completed(uint32_t token,bool& ok);
String json();
String logCsv();
}
