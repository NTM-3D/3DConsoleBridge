#pragma once

#include <cstdint>

// What the card's own status says, as plain decisions. SignalMonitor asks for it.

// Windows takes every frame of the card as BT.709 colours. The card turns RGB into BT.601, and
// passes YCbCr on as it is, which is BT.709 in HD. `colorSpace`: 0 = RGB, see page 0. 1080i
// comes as 1920x540.
inline bool SentAsBt601(uint8_t colorSpace, unsigned width, unsigned height) {
  return colorSpace == 0 || width * height < 1280 * 720;
}

// The latency setting that the card should have, or `now` to leave it. `own` is what it had before.
// 1080p 3D fills the card's memory with one frame, so there is nothing to gain. Above 61 Hz
// the card would tear the frames. fps 0 = not known yet.
inline int WantedLatency(int own, int now, unsigned width, unsigned height,
                         double fps) {
  if (own != 0 || width == 0)
    return now;
  if (width == 1920 && height > 1200)
    return own;
  return fps == 0.0 ? now : fps <= 61.0 ? 1 : own;
}

// Transmission errors on the HDMI cable, per colour channel. 0xFFFF = no count.
struct LinkErrors {
  bool started = false;
  unsigned last[3] = {};
  // Adds a reading and returns how many are new. The first one holds those of the start, when
  // there are always some. When the card has started counting anew, all are new.
  unsigned Add(const uint16_t (&now)[3]) {
    unsigned more = 0;
    for (int i = 0; i < 3; ++i) {
      const unsigned count = now[i] == 0xFFFF ? 0 : now[i];
      if (started)
        more += count >= last[i] ? count - last[i] : count;
      last[i] = count;
    }
    started = true;
    return more;
  }
};
