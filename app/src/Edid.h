#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

// A timing that a monitor describes in its EDID.
struct EdidTiming {
  uint32_t width, height, totalWidth, totalHeight;
  uint64_t pixelRate; // Hz
  uint32_t MilliHz() const {
    return static_cast<uint32_t>(
        std::lround(1000.0 * pixelRate / (double(totalWidth) * totalHeight)));
  }
};

// Reads the detailed timings of the base block and of CTA-861 and DisplayID
// extensions. Windows offers only one of two rates as close as 71.928 and 72 Hz, but
// the monitor lists both here.
inline std::vector<EdidTiming> ReadEdid(const uint8_t *edid, size_t size) {
  std::vector<EdidTiming> timings;
  const auto add = [&](uint32_t w, uint32_t h, uint32_t blankW, uint32_t blankH, uint64_t rate) {
    if (w != 0 && h != 0 && rate != 0)
      timings.push_back({w, h, w + blankW, h + blankH, rate});
  };
  const auto detailed = [&](const uint8_t *d) { // 18 bytes
    const bool interlaced = (d[17] & 0x80) != 0;
    if (!interlaced)
      add(d[2] | (d[4] & 0xF0) << 4, d[5] | (d[7] & 0xF0) << 4, d[3] | (d[4] & 0x0F) << 8,
          d[6] | (d[7] & 0x0F) << 8, (d[0] | d[1] << 8) * 10000ull);
  };
  // DisplayID type I (unit 10 kHz) and type VII (unit 1 kHz), 20 bytes each.
  const auto displayId = [&](const uint8_t *d, size_t length, uint64_t unit) {
    for (; length >= 20; d += 20, length -= 20) {
      const auto word = [&](int i) { return (d[i] | d[i + 1] << 8) + 1u; };
      if (!(d[3] & 0x10)) // interlaced
        add(word(4), word(12), word(6), word(14), ((d[0] | d[1] << 8 | d[2] << 16) + 1ull) * unit);
    }
  };

  if (size < 128)
    return timings;
  for (int i = 54; i <= 108; i += 18)
    detailed(edid + i);
  for (size_t block = 128; block + 128 <= size; block += 128) {
    const uint8_t *b = edid + block;
    if (b[0] == 0x02) { // CTA-861
      const size_t first = b[2];
      for (size_t i = 4; i < first && first <= 127; i += 1 + (b[i] & 0x1F)) {
        const size_t length = b[i] & 0x1F;
        if (b[i] >> 5 == 7 && length > 2 && b[i + 1] == 0x22 && i + 1 + length <= 127)
          displayId(b + i + 3, length - 2, 1000);
      }
      for (size_t i = first; first >= 4 && i + 18 <= 127; i += 18)
        detailed(b + i);
    } else if (b[0] == 0x70) { // DisplayID
      for (size_t i = 5; i + 3 <= 126; i += 3 + b[i + 2]) {
        const size_t length = b[i + 2];
        if ((b[i] == 0 && length == 0) || i + 3 + length > 127)
          break;
        if (b[i] == 0x03 || b[i] == 0x22)
          displayId(b + i + 3, length, b[i] == 0x03 ? 10000 : 1000);
      }
    }
  }
  return timings;
}
