#pragma once

#include <algorithm>
#include <array>
#include <cmath>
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

// Whether the band is of one colour that isn't black, such as the dark green of consoles that
// send nothing there. No picture has a border like that, so one look at it is enough.
inline bool ColoredBand(const BandLine &middle, const std::array<float, 3> &band) {
  for (const auto &color : middle)
    for (int c = 0; c < 3; ++c)
      if (std::abs(color[c] - band[c]) > 12.0f)
        return false;
  return *std::max_element(band.begin(), band.end()) > 40.0f;
}

// TouchedLines for such a band. Every line has to be a mix of the band and the first clean
// line, because the picture can change from one line to the next by itself, 0 if one isn't. -1 = nothing but the band so far.
inline int LinesOfColor(const std::vector<BandLine> &lines, const std::array<float, 3> &band) {
  const int count = TouchedLines(lines, band);
  for (int k = 0; k < count; ++k) {
    float with = 0.0f, clean = 0.0f, off = 0.0f;
    for (size_t x = 0; x < lines[k].size(); ++x)
      for (int c = 0; c < 3; ++c) {
        const float a = lines[k][x][c] - band[c], b = lines[count][x][c] - band[c];
        with += a * b;
        clean += b * b;
      }
    const float share = with / clean; // of the picture
    for (size_t x = 0; x < lines[k].size(); ++x)
      for (int c = 0; c < 3; ++c) {
        const float d = lines[k][x][c] - band[c] - share * (lines[count][x][c] - band[c]);
        off += d * d;
      }
    if (share > 0.95f || off > 0.1f * clean)
      return 0;
  }
  return count;
}
