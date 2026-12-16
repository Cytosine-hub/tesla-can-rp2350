// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "protocol.hpp"

namespace tesla_port {
// PL011 UARTDR bits; the RP2350 integration checks these against SDK constants.
struct UartRxDiagnostics {
  uint32_t bytes = 0, framing = 0, parity = 0, breaks = 0, overruns = 0;
  uint8_t observe(uint32_t word) {
    ++bytes;
    framing += bool(word & (1u << 8));
    parity += bool(word & (1u << 9));
    breaks += bool(word & (1u << 10));
    overruns += bool(word & (1u << 11));
    return uint8_t(word);
  }
};

struct LinkDiagnostics {
  uint32_t baud = 0;
  UartRxDiagnostics uart;
  LinkCounters uartPackets, usbPackets;
  bool rxHigh = false;
};
constexpr uint16_t kLinkDiagnosticsSize = 58;
inline Packet linkDiagnosticsPacket(const LinkDiagnostics& d, uint16_t sequence) {
  Packet p; p.type = PacketType::LinkDiagnostics; p.sequence = sequence;
  p.size = kLinkDiagnosticsSize; p.payload[0] = 1; // diagnostic schema version
  const uint32_t values[] = {
    d.baud, d.uart.bytes, d.uartPackets.good, d.uartPackets.malformed,
    d.uartPackets.crcErrors, d.uartPackets.overflow, d.uart.framing,
    d.uart.parity, d.uart.breaks, d.uart.overruns, d.usbPackets.good,
    d.usbPackets.malformed, d.usbPackets.crcErrors, d.usbPackets.overflow
  };
  for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); ++i)
    put32(p.payload + 1 + 4 * i, values[i]);
  p.payload[57] = d.rxHigh;
  return p;
}
}  // namespace tesla_port
