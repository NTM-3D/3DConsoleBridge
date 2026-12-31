#pragma once

#include <array>
#include <cstddef>
#include <vector>

// Some cards scale a frame-packed picture a little, which mixes the blank band
// between the eyes into the lines next to it. This finds those lines in the picture
// itself, so it works for any card.

using BandLine = std::vector<std::array<float, 3>>; // colours along one line

constexpr int kEdgeLines = 8; // how far from the band to look

// `lines` starts right next to the band and goes away from it, kEdgeLines + 1 long.
// Returns how many of them the band has touched, or -1 when the picture there is too
// much like the band to tell.
inline int TouchedLines(const std::vector<BandLine> &lines, const std::array<float, 3> &band) {
  for (size_t k = 0; k + 1 < lines.size(); ++k) {
    // A mixed line lies between the band and the next line. A clean one is like it.
    float own = 0.0f, next = 0.0f, both = 0.0f;
    for (size_t x = 0; x < lines[k].size(); ++x)
      for (int c = 0; c < 3; ++c) {
        const float a = lines[k][x][c] - band[c], b = lines[k + 1][x][c] - band[c];
        own += a * a;
        next += b * b;
        both += a * b;
      }
    const float visible = 900.0f * lines[k].size();
    if (own >= visible && next >= visible && both >= 0.9f * next)
      return static_cast<int>(k);
  }
  return -1;
}

// Some games have a black border of their own, which looks the same next to the band. But it is
// at the outside of the other eye as well, where the band can't have touched anything.
// -1 = can't tell.
inline int MixedLines(int atBand, int atOutside) {
  if (atBand < 0 || atOutside < 0)
    return -1;
  return atBand > atOutside + 1 || atOutside == 0 ? atBand : 0;
}
