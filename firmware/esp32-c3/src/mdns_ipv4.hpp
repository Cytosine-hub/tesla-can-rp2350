// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>

namespace mdns_ipv4 {
inline constexpr char kLocalHostname[] = "zzb";
inline constexpr char kLocalDomain[] = "zzb.local";
constexpr size_t kNsecBytes = 17;
constexpr size_t kMaxDatagram = 1460;

inline uint16_t read16(const uint8_t* p) {
  return uint16_t(p[0]) << 8 | p[1];
}

// Only inspects locally generated records. Follow backward compression
// references without recursion, leaving pos after the encoded owner.
inline bool owner(const uint8_t* data, size_t len, size_t& pos, bool& ours) {
  size_t i = pos, end = 0, labels = 0;
  ours = true;
  for (unsigned steps = 0; i < len && steps < 32; ++steps) {
    const uint8_t n = data[i++];
    if (!n) {
      pos = end ? end : i;
      ours = ours && labels == 2;
      return true;
    }
    if ((n & 0xc0) == 0xc0) {
      if (i == len) return false;
      const size_t offset = ((n & 63) << 8) | data[i];
      if (offset < 12 || offset >= i-1) return false;
      if (!end) end = i+1;
      i = offset;
      continue;
    }
    if (n > 63 || n > len-i) return false;
    const char* expected = labels == 0 ? kLocalHostname : "local";
    if (labels > 1 || n != std::strlen(expected) || std::memcmp(data+i,expected,n)) ours = false;
    ++labels;
    i += n;
  }
  return false;
}

// Locate a live, unique IPv4 record for our host. Never claim other names,
// answer probes, or contradict records the SDK already emits.
inline size_t ipv4Owner(const uint8_t* data, size_t len) {
  if (!data || len < 12 || len > kMaxDatagram-kNsecBytes ||
      read16(data+2) != 0x8400 || read16(data+4) || read16(data+8)) return 0;
  const unsigned count = read16(data+6) + read16(data+10);
  if (!count || count > 64) return 0;
  size_t pos = 12, offset = 0;
  for (unsigned rr = 0; rr < count; ++rr) {
    const size_t start = pos;
    bool ours;
    if (!owner(data,len,pos,ours) || len-pos < 10) return 0;
    const uint16_t size = read16(data+pos+8);
    if (size > len-pos-10) return 0;
    if (ours) {
      if (read16(data+pos) != 1 || read16(data+pos+2) != 0x8001 || size != 4 ||
          !(read16(data+pos+4) || read16(data+pos+6))) return 0;
      if (!offset) offset = start;
    }
    pos += 10+size;
  }
  return pos == len ? offset : 0;
}

// RFC 6762 §6.1. Reuse the owner for the NSEC next name. Bitmap window 0
// contains just type A, explicitly excluding AAAA. Cache for 120 seconds.
inline void appendNsec(uint8_t* copy, const uint8_t* data, size_t len, size_t offset) {
  std::memcpy(copy,data,len);
  const uint16_t extra = read16(copy+10)+1;
  copy[10] = extra >> 8;
  copy[11] = extra & 255;
  const auto hi = uint8_t(0xc0 | (offset >> 8)), lo = uint8_t(offset);
  const uint8_t nsec[] = {hi,lo, 0,47, 0x80,1, 0,0,0,120, 0,5, hi,lo, 0,1,0x40};
  static_assert(sizeof nsec == kNsecBytes);
  std::memcpy(copy+len,nsec,sizeof nsec);
}
} // namespace mdns_ipv4
