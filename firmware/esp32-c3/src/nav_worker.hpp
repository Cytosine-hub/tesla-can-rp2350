// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace nav_worker {
enum class Op : uint8_t { Wake, Pair, Forget, FactoryReset };
struct Request {
  Op op;
  uint32_t token=0;
  char vin[18]{};
};
bool request(const Request& request);
bool radioActive();
bool completed(uint32_t token,bool& ok);
}
