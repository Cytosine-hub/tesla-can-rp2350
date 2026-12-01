// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace tesla_port {
constexpr uint8_t kProtocolVersion = 1;
constexpr size_t kMaxPayload = 256;
constexpr size_t kRawCapacity = 6 + kMaxPayload + 4;
constexpr size_t kWireCapacity = kRawCapacity + kRawCapacity / 254 + 2;
enum class PacketType : uint8_t { Status = 1, Command = 2, Result = 3, Frame = 4 };
struct Packet {
  PacketType type = PacketType::Status;
  uint16_t sequence = 0;
  uint16_t size = 0;
  uint8_t payload[kMaxPayload]{};
};
inline uint32_t crc32(const uint8_t* bytes, size_t size) {
  uint32_t crc = 0xffffffffu;
  for (size_t i = 0; i < size; ++i) {
    crc ^= bytes[i];
    for (unsigned bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}
inline void put16(uint8_t* p, uint16_t v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); }
inline void put32(uint8_t* p, uint32_t v) {
  for (unsigned i = 0; i < 4; ++i) p[i] = uint8_t(v >> (8 * i));
}
inline uint16_t get16(const uint8_t* p) { return uint16_t(p[0] | uint16_t(p[1]) << 8); }
inline uint32_t get32(const uint8_t* p) {
  return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}
inline size_t cobsEncode(const uint8_t* in, size_t size, uint8_t* out, size_t capacity) {
  if (capacity < size + size / 254 + 2) return 0;
  size_t index = 1, codeIndex = 0;
  uint8_t code = 1;
  for (size_t i = 0; i < size; ++i) {
    if (!in[i]) { out[codeIndex] = code; codeIndex = index++; code = 1; }
    else {
      out[index++] = in[i];
      if (++code == 0xff) { out[codeIndex] = code; codeIndex = index++; code = 1; }
    }
  }
  out[codeIndex] = code;
  out[index++] = 0;
  return index;
}
inline size_t encodePacket(const Packet& packet, uint8_t* out, size_t capacity) {
  if (packet.size > kMaxPayload) return 0;
  uint8_t raw[kRawCapacity];
  raw[0] = kProtocolVersion; raw[1] = uint8_t(packet.type);
  put16(raw + 2, packet.sequence); put16(raw + 4, packet.size);
  std::memcpy(raw + 6, packet.payload, packet.size);
  put32(raw + 6 + packet.size, crc32(raw, 6 + packet.size));
  return cobsEncode(raw, 10 + packet.size, out, capacity);
}
struct LinkCounters { uint32_t good = 0, malformed = 0, crcErrors = 0, overflow = 0; };
class Decoder {
 public:
  LinkCounters counters{};
  // Produces one complete packet at a zero delimiter. Overflow discards the
  // entire record; no suffix of an oversized command can be executed.
  bool feed(uint8_t value, Packet& packet) {
    if (value) {
      if (discard_) return false;
      if (used_ == sizeof(encoded_)) { discard_ = true; ++counters.overflow; }
      else encoded_[used_++] = value;
      return false;
    }
    if (discard_) { used_ = 0; discard_ = false; return false; }
    if (!used_) return false;
    const size_t encodedSize = used_; used_ = 0;
    uint8_t raw[kRawCapacity]; size_t read = 0, written = 0;
    while (read < encodedSize) {
      const uint8_t code = encoded_[read++];
      const size_t count = size_t(code) - 1;
      if (!code || read + count > encodedSize || written + count > sizeof(raw))
        return bad();
      std::memcpy(raw + written, encoded_ + read, count);
      read += count; written += count;
      if (code != 0xff && read < encodedSize) {
        if (written == sizeof(raw)) return bad();
        raw[written++] = 0;
      }
    }
    if (written < 10 || raw[0] != kProtocolVersion || raw[1] < 1 || raw[1] > 4)
      return bad();
    const uint16_t payloadSize = get16(raw + 4);
    if (payloadSize > kMaxPayload || written != size_t(payloadSize) + 10) return bad();
    if (get32(raw + written - 4) != crc32(raw, written - 4)) {
      ++counters.crcErrors; return false;
    }
    packet.type = PacketType(raw[1]); packet.sequence = get16(raw + 2);
    packet.size = payloadSize;
    std::memcpy(packet.payload, raw + 6, payloadSize);
    ++counters.good; return true;
  }
 private:
  bool bad() { ++counters.malformed; return false; }
  uint8_t encoded_[kWireCapacity - 1]{};
  size_t used_ = 0;
  bool discard_ = false;
};
}  // namespace tesla_port
