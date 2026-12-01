// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
namespace board {
// GPIO numbers, NOT the physical pin numbers on the header. Dedicated board:
// no KVM/PIO-USB firmware may run alongside the three CAN instances.
constexpr uint8_t canTx[3] = {2, 4, 6};
constexpr uint8_t canRx[3] = {3, 5, 7};
constexpr uint8_t bridgeTx = 8, bridgeRx = 9;  // hardware UART1
constexpr uint8_t benchEnable = 22;           // jumper to GND, pulled up
constexpr uint32_t bridgeBaud = 921600;
}
