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

// The same for a coloured band as consoles really send it, all zeros in YCbCr. Colours that don't
// exist in RGB are cut off.
bool CheckColor(const char *name, const std::vector<float> &share, float light, float dark,
                int expected) {
  const auto rgb = [](float y, float cb, float cr) {
    const float l = 1.164f * (y - 16), u = cb - 128, v = cr - 128;
    std::array<float, 3> color = {l + 1.793f * v, l - 0.213f * u - 0.533f * v, l + 2.112f * u};
    for (float &c : color)
      c = std::min(std::max(c, 0.0f), 255.0f);
    return color;
  };
  std::vector<BandLine> lines;
  for (int k = 0; k <= kEdgeLines; ++k) {
    BandLine line;
    const float s = k < static_cast<int>(share.size()) ? share[k] : 0.0f;
    for (int x = 0; x < 240; ++x) {
      const float y = 16 + (k % 4 == 0 ? dark : light) * (0.6f + 0.4f * std::sin(x * 0.1f));
      line.push_back(rgb((1 - s) * y, (1 - s) * (128 + light * 0.1f * std::sin(x * 0.05f)),
                         (1 - s) * (128 - light * 0.1f * std::sin(x * 0.07f))));
    }
    lines.push_back(line);
  }
  const BandLine middle(240, rgb(0, 0, 0));
  const int found = LinesOfColor(lines, middle[0]);
  const bool right = found == expected && ColoredBand(middle, middle[0]);
  printf("%s coloured band, %s: %d lines, expected %d\n", right ? "ok    " : "FAILED", name, found,
         expected);
  return right;
}
} // namespace

int main() {
  bool ok = Check("exact lines", {}, 1, 0);
  ok = Check("exact lines, dark", {}, 0.1f, 0) && ok;
  ok = Check("one mixed", {0.4f}, 1, 1) && ok;
  ok = Check("one band, one mixed", {1.0f, 0.5f}, 1, 2) && ok;
  ok = Check("three mixed", {0.9f, 0.6f, 0.2f}, 1, 3) && ok;
  ok = Check("same colour as the band", {}, 0, -1) && ok;
  ok = CheckColor("clean", {}, 150, 150, 0) && ok;
  ok = CheckColor("one line of it", {1.0f}, 150, 150, 1) && ok;
  ok = CheckColor("two lines", {1.0f, 0.4f}, 150, 150, 2) && ok;
  ok = CheckColor("three mixed", {0.9f, 0.6f, 0.2f}, 200, 200, 3) && ok;
  ok = CheckColor("two lines, dim picture", {1.0f, 0.5f}, 15, 15, 2) && ok;
  ok = CheckColor("two lines, black picture", {1.0f, 0.5f}, 0, 0, 2) && ok;
  ok = CheckColor("clean, black picture", {}, 0, 0, 0) && ok;
  ok = CheckColor("clean, dark line first", {}, 200, 0, 0) && ok;
  ok = CheckColor("clean, bright line first", {}, 10, 200, 0) && ok;
  ok = CheckColor("nothing but the band", std::vector<float>(9, 1.0f), 150, 150, -1) && ok;
  const std::array<float, 3> black = {};
  ok = !ColoredBand(BandLine(240, black), black) && ok; // may be the border of a game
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
