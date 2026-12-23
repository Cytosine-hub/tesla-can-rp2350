// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "protocol.hpp"
#include "feature_settings.hpp"

namespace tesla_port {
constexpr uint8_t kBusCount = 3;
constexpr uint32_t kStaleMs = 1500;
constexpr uint32_t kUnknownAge = 0xffffffffu;
enum class Mode : uint8_t { Disabled = 0, Silent = 1, Bench = 2, Vehicle = 3 };
enum class Profile : uint8_t { Unknown = 0, Standard399 = 1, Legacy39B = 2, YL399 = 3, Automatic = 4 };
enum class Operation : uint8_t { GetStatus = 1, SetMode = 2, SetBitrate = 3,
                                SetCapture = 4, SendTest = 5, SetProfile = 6,
                                GetLinkDiagnostics = 7, GetFeaturePreview = 8,
                                SetFeaturePreview = 9, GetBusinessSnapshot = 10, GetAdvancedSnapshot = 11, ApplyAction = 12, GetTelemetry = 13 };
enum class ResultCode : uint8_t { Ok = 0, Invalid = 1, JumperRequired = 2,
                                 Busy = 3, NotBench = 4, RateLimited = 5,
                                 TxQueueFull = 6, StorageError = 7 };
struct Command { Operation operation = Operation::GetStatus; uint8_t bus = 0; uint32_t argument = 0; };
inline bool validBitrate(uint32_t v) { return v == 125000 || v == 250000 || v == 500000 || v == 1000000; }
inline Packet commandPacket(uint16_t sequence, const Command& c) {
  Packet p; p.type = PacketType::Command; p.sequence = sequence; p.size = 6;
  p.payload[0] = uint8_t(c.operation); p.payload[1] = c.bus; put32(p.payload + 2, c.argument); return p;
}
inline bool readCommand(const Packet& p, Command& c) {
  if (p.type != PacketType::Command || p.size != 6 || p.payload[0] < 1 || p.payload[0] > 13) return false;
  c = {Operation(p.payload[0]), p.payload[1], get32(p.payload + 2)};
  if (c.operation == Operation::GetStatus) return c.bus == 0 && c.argument == 0;
  if (c.operation == Operation::GetLinkDiagnostics) return c.bus == 0 && c.argument == 0;
  if (c.operation == Operation::GetFeaturePreview || c.operation == Operation::GetBusinessSnapshot || c.operation == Operation::GetAdvancedSnapshot) return c.bus == 0 && c.argument == 0;
  if (c.operation == Operation::SetFeaturePreview) {
    FeaturePreviewSettings settings;
    return c.bus == 0 && unpackFeaturePreviewSettings(c.argument, settings);
  }
  if(c.operation==Operation::GetTelemetry)return c.bus==0&&c.argument<=1;
  if(c.operation==Operation::ApplyAction)return c.bus==0&&c.argument>=1&&c.argument<=24;
  if (c.operation == Operation::SetCapture) return c.bus == 0 && c.argument <= 1;
  if (c.operation == Operation::SetProfile) return c.bus == 0 && c.argument <= uint8_t(Profile::Automatic);
  if (c.bus >= kBusCount) return false;
  if (c.operation == Operation::SetMode) return c.argument <= uint8_t(Mode::Vehicle);
  if (c.operation == Operation::SetBitrate) return validBitrate(c.argument);
  return c.operation == Operation::SendTest && c.argument == 0;
}
inline Packet resultPacket(uint16_t sequence, ResultCode result) {
  Packet p; p.type = PacketType::Result; p.sequence = sequence; p.size = 1;
  p.payload[0] = uint8_t(result); return p;
}
struct CanFrame {
  uint32_t id = 0, timestampMs = 0;
  uint32_t epoch = 0;  // internal RX generation; not part of sampled Frame packets
  uint8_t bus = 0, dlc = 0, flags = 0;  // bit0 extended, bit1 RTR
  uint8_t data[8]{};
  uint64_t timestampUs=0; // internal software IRQ time; sampled v1 wire is unchanged
};
inline bool validFrame(const CanFrame& f) {
  return f.bus < kBusCount && f.dlc <= 8 && !(f.flags & ~3u) &&
         f.id <= ((f.flags & 1) ? 0x1fffffffu : 0x7ffu);
}
inline Packet framePacket(const CanFrame& f, uint16_t sequence) {
  Packet p; p.type = PacketType::Frame; p.sequence = sequence; p.size = 19;
  p.payload[0] = f.bus; p.payload[1] = f.dlc; p.payload[2] = f.flags;
  put32(p.payload + 3, f.id); put32(p.payload + 7, f.timestampMs);
  std::memcpy(p.payload + 11, f.data, 8); return p;
}
struct BusStatus {
  Mode mode = Mode::Silent;
  uint32_t bitrate = 500000, rx = 0, tx = 0, errors = 0, dropped = 0,
           lastRxAgeMs = kUnknownAge, lastId = 0, epoch = 0;
};
struct Status {
  uint32_t bootId = 0, uptimeMs = 0, linkErrors = 0, streamDropped = 0;
  bool benchJumper = false, capture = false;
  Profile profile = Profile::Unknown;
  bool apValid = false, speedValid = false;
  uint8_t apState = 0xff, handsOnState = 0xff, noaPhase = 0;
  uint8_t gear = 0xff;  // 1=P, 2=R, 3=N, 4=D; 0xff=unknown/stale
  int32_t speedKphX100 = 0;
  BusStatus buses[kBusCount]{};
};
inline bool statusRestarted(const Status& previous, const Status& next) {
  return previous.bootId != next.bootId || uint32_t(next.uptimeMs-previous.uptimeMs)>0x7fffffffu;
}
constexpr uint16_t kLegacyStatusSize = 28 + 33 * kBusCount;
constexpr uint16_t kStatusSize = kLegacyStatusSize + 1;
inline Packet statusPacket(const Status& s, uint16_t sequence) {
  Packet p; p.type = PacketType::Status; p.sequence = sequence; p.size = kStatusSize;
  put32(p.payload, s.bootId); put32(p.payload + 4, s.uptimeMs);
  put32(p.payload + 8, s.linkErrors); put32(p.payload + 12, s.streamDropped);
  p.payload[16] = s.benchJumper; p.payload[17] = s.capture; p.payload[18] = uint8_t(s.profile);
  p.payload[19] = s.apValid; p.payload[20] = s.speedValid;
  p.payload[21] = s.apState; p.payload[22] = s.handsOnState; p.payload[23] = s.noaPhase;
  put32(p.payload + 24, uint32_t(s.speedKphX100));
  p.payload[kLegacyStatusSize] = s.gear;
  for (uint8_t b = 0; b < kBusCount; ++b) {
    const auto& v = s.buses[b]; auto* d = p.payload + 28 + 33 * b;
    d[0] = uint8_t(v.mode); put32(d + 1, v.bitrate); put32(d + 5, v.rx);
    put32(d + 9, v.tx); put32(d + 13, v.errors); put32(d + 17, v.dropped);
    put32(d + 21, v.lastRxAgeMs); put32(d + 25, v.lastId); put32(d + 29, v.epoch);
  }
  return p;
}
inline bool readStatus(const Packet& p, Status& s) {
  if (p.type != PacketType::Status || (p.size != kStatusSize && p.size != kLegacyStatusSize)) return false;
  if (p.payload[16] > 1 || p.payload[17] > 1 || p.payload[18] > uint8_t(Profile::Automatic) ||
      p.payload[19] > 1 || p.payload[20] > 1 || p.payload[23] > 3) return false;
  Status next;
  if (p.size == kStatusSize) {
    next.gear = p.payload[kLegacyStatusSize];
    if (next.gear != 0xff && (next.gear < 1 || next.gear > 4)) return false;
  }
  next.bootId = get32(p.payload); next.uptimeMs = get32(p.payload + 4);
  next.linkErrors = get32(p.payload + 8); next.streamDropped = get32(p.payload + 12);
  next.benchJumper = p.payload[16]; next.capture = p.payload[17]; next.profile = Profile(p.payload[18]);
  next.apValid = p.payload[19]; next.speedValid = p.payload[20];
  next.apState = p.payload[21]; next.handsOnState = p.payload[22]; next.noaPhase = p.payload[23];
  next.speedKphX100 = int32_t(get32(p.payload + 24));
  for (uint8_t b = 0; b < kBusCount; ++b) {
    auto& v = next.buses[b]; const auto* d = p.payload + 28 + 33 * b;
    if (d[0] > uint8_t(Mode::Vehicle) || !validBitrate(get32(d + 1))) return false;
    v.mode = Mode(d[0]); v.bitrate = get32(d + 1); v.rx = get32(d + 5); v.tx = get32(d + 9);
    v.errors = get32(d + 13); v.dropped = get32(d + 17); v.lastRxAgeMs = get32(d + 21);
    v.lastId = get32(d + 25); v.epoch = get32(d + 29);
  }
  s = next; return true;
}
// Bench frames are fixed, synthetic traffic. No arbitrary vehicle frame writer.
inline CanFrame makeTestFrame(uint8_t bus, uint32_t now, uint32_t counter) {
  CanFrame f; f.bus = bus; f.id = 0x700u + bus; f.timestampMs = now; f.dlc = 8;
  f.data[0] = 'T'; f.data[1] = 'C'; f.data[2] = 'R'; f.data[3] = bus;
  put32(f.data + 4, counter); return f;
}
inline ResultCode benchPermission(bool jumper, Mode mode, bool sentBefore,
                                  uint32_t now, uint32_t previous) {
  if (!jumper) return ResultCode::JumperRequired;
  if (mode != Mode::Bench) return ResultCode::NotBench;
  if (sentBefore && uint32_t(now - previous) < 100) return ResultCode::RateLimited;
  return ResultCode::Ok;
}
}  // namespace tesla_port
