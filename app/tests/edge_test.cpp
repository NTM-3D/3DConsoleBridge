// Finds the lines that a card has mixed with the band between the eyes.
#include "BandEdge.h"

#include <cmath>
#include <cstdio>

namespace {
// The next lines away from the band, of which `share[k]` is band in line k.
bool Check(const char *name, const std::vector<float> &share, float brightness, int expected) {
  const std::array<float, 3> band = {0, 135, 0};
  std::vector<BandLine> lines;
  for (int k = 0; k <= kEdgeLines; ++k) {
    BandLine line;
    const float s = k < static_cast<int>(share.size()) ? share[k] : 0.0f;
    for (int x = 0; x < 240; ++x) {
      std::array<float, 3> color;
      for (int c = 0; c < 3; ++c)
        color[c] = band[c] * s + (1 - s) * brightness *
                                     (120 + 50 * std::sin(x * 0.1f + c + k * 0.03f));
      if (brightness == 0.0f)
        color = band;
      line.push_back(color);
    }
    lines.push_back(line);
  }
  const int found = TouchedLines(lines, band);
  printf("%s %s: %d lines, expected %d\n", found == expected ? "ok    " : "FAILED", name, found,
         expected);
  return found == expected;
}
} // namespace

int main() {
  bool ok = Check("exact lines", {}, 1, 0);
  ok = Check("exact lines, dark", {}, 0.1f, 0) && ok;
  ok = Check("one mixed", {0.4f}, 1, 1) && ok;
  ok = Check("one band, one mixed", {1.0f, 0.5f}, 1, 2) && ok;
  ok = Check("three mixed", {0.9f, 0.6f, 0.2f}, 1, 3) && ok;
  ok = Check("same colour as the band", {}, 0, -1) && ok;
  // {lines at the band, lines at the outside of the other eye, expected}
  constexpr int kMixed[][3] = {{0, 0, 0}, {2, 0, 2}, {4, 4, 0}, {4, 3, 0}, {3, 4, 0},
                               {5, 1, 5}, {1, 0, 1}, {4, -1, -1}, {-1, 0, -1}};
  for (const auto &m : kMixed) {
    const int found = MixedLines(m[0], m[1]);
    printf("%s %d at the band, %d outside: %d mixed, expected %d\n",
           found == m[2] ? "ok    " : "FAILED", m[0], m[1], found, m[2]);
    ok = ok && found == m[2];
  }
  printf(ok ? "edge_test passed\n" : "edge_test FAILED\n");
  return ok ? 0 : 1;
}
