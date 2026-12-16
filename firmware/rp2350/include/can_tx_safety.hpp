// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "hardware/gpio.h"

namespace driver {
// Preload SIO before selecting it: PIO owns the pin in Bench, and selecting
// SIO with a stale low output latch/direction can otherwise glitch TXD low.
inline void holdTxdRecessive(unsigned pin) {
  gpio_put(pin, true);
  gpio_set_dir(pin, GPIO_OUT);
  gpio_set_function(pin, GPIO_FUNC_SIO);
}
}
