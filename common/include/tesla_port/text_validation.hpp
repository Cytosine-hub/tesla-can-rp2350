// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>

namespace tesla_port {
inline bool validUtf8Label(const char* text, size_t size) {
  for (size_t n = 0; n < size;) {
    const auto first = uint8_t(text[n]);
    if (first < 0x80) {
      if (first < 0x20 || first == 0x7f) return false;
      ++n;
      continue;
    }
    const unsigned count = first >= 0xc2 && first <= 0xdf ? 2 :
        first >= 0xe0 && first <= 0xef ? 3 : first >= 0xf0 && first <= 0xf4 ? 4 : 0;
    if (!count || count > size - n) return false;
    for (unsigned i = 1; i < count; ++i)
      if ((uint8_t(text[n+i]) & 0xc0) != 0x80) return false;
    const auto second = uint8_t(text[n+1]);
    if ((first == 0xe0 && second < 0xa0) || (first == 0xed && second >= 0xa0) ||
        (first == 0xf0 && second < 0x90) || (first == 0xf4 && second >= 0x90))
      return false;
    n += count;
  }
  return true;
}
}
