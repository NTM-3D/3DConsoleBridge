#include "Edid.h"

#include <cstdio>
#include <cstring>

namespace {
void Detailed(uint8_t *d, unsigned rate10k, unsigned w, unsigned bw, unsigned h, unsigned bh) {
  d[0] = rate10k & 255, d[1] = rate10k >> 8;
  d[2] = w & 255, d[3] = bw & 255, d[4] = (w >> 8) << 4 | bw >> 8;
  d[5] = h & 255, d[6] = bh & 255, d[7] = (h >> 8) << 4 | bh >> 8;
}
void DisplayId(uint8_t *d, unsigned rate, unsigned w, unsigned bw, unsigned h, unsigned bh) {
  --rate;
  d[0] = rate & 255, d[1] = rate >> 8 & 255, d[2] = rate >> 16;
  const unsigned words[] = {w, bw, 48, 32, h, bh, 3, 10};
  for (int i = 0; i < 8; ++i)
    d[4 + 2 * i] = (words[i] - 1) & 255, d[5 + 2 * i] = (words[i] - 1) >> 8;
}
} // namespace

int main() {
  // 3840x1200 with a total of 4000x1250: 72 Hz needs 360 MHz.
  uint8_t edid[128 * 4] = {};
  Detailed(edid + 54, 30000, 3840, 160, 1200, 50); // 60 Hz
  uint8_t *cta = edid + 128;
  cta[0] = 2, cta[1] = 3;
  cta[4] = 0x23; // a block to step over
  cta[8] = 7 << 5 | 22, cta[9] = 0x22;
  DisplayId(cta + 11, 479520, 3840, 160, 1200, 50); // 95.904 Hz
  cta[2] = 31;
  Detailed(cta + 31, 35964, 3840, 160, 1200, 50); // 71.928 Hz
  Detailed(cta + 49, 36000, 3840, 160, 1200, 50); // 72 Hz
  uint8_t *id = edid + 256;
  id[0] = 0x70, id[1] = 0x12, id[2] = 121;
  id[5] = 0x7F, id[7] = 2; // a block to step over
  id[10] = 0x03, id[12] = 40;
  DisplayId(id + 13, 48000, 3840, 160, 1200, 50); // 96 Hz
  DisplayId(id + 33, 60000, 3840, 160, 1200, 50); // 120 Hz
  memset(edid + 384, 0xFF, 128);                  // nonsense must do no harm
  edid[384] = 0x02;

  const unsigned expected[] = {60000, 95904, 71928, 72000, 96000, 120000};
  size_t found = 0;
  for (const EdidTiming &t : ReadEdid(edid, 384)) {
    printf("%ux%u %.3f Hz\n", t.width, t.height, t.MilliHz() / 1000.0);
    if (found < 6 && t.width == 3840 && t.height == 1200 && t.MilliHz() == expected[found])
      ++found;
    else
      found = 100;
  }
  for (int tag : {0x02, 0x70})
    for (int fill = 0; fill < 256; ++fill) {
      memset(edid + 384, fill, 128);
      edid[384] = static_cast<uint8_t>(tag);
      ReadEdid(edid, sizeof(edid));
    }
  printf(found == 6 ? "edid_test passed\n" : "edid_test FAILED\n");
  return found == 6 ? 0 : 1;
}
