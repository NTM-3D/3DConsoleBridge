// Checks StereoDetector on generated pictures: random rectangles at different
// depths, arranged the way a console sends them.
#include "StereoDetector.h"

#include <cstdio>
#include <random>
#include <vector>

namespace {
constexpr int W = StereoDetector::kWidth;
constexpr int H = StereoDetector::kHeight;
using Image = std::vector<uint8_t>;

// Draws one eye of scene `seed` into a rectangle of the frame.
void DrawEye(Image &frame, unsigned seed, int eye, int x0, int y0, int w, int h) {
  std::mt19937 random(seed);
  const auto next = [&](int limit) { return static_cast<int>(random() % limit); };
  std::vector<uint8_t> scene(w * h, static_cast<uint8_t>(40 + next(60)));
  for (int i = 0; i < 80; ++i) {
    const int bw = w / 20 + next(w / 5), bh = h / 20 + next(h / 5);
    const int bx = next(w), by = next(h), shade = next(256);
    const int shift = eye ? next(7) - 3 : (next(7), 0); // the same random sequence for both eyes
    for (int y = by; y < by + bh && y < h; ++y)
      for (int x = bx + shift; x < bx + shift + bw; ++x)
        if (x >= 0 && x < w)
          scene[y * w + x] = static_cast<uint8_t>(shade);
  }
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x)
      frame[(y0 + y) * W + x0 + x] = scene[y * w + x];
}

Image Frame(StereoLayout layout, unsigned seed) {
  Image frame(W * H, 0);
  switch (layout) {
  case StereoLayout::FramePacking:
    DrawEye(frame, seed, 0, 0, 0, W, 144);
    DrawEye(frame, seed, 1, 0, 150, W, 144);
    break;
  case StereoLayout::SideBySide:
    DrawEye(frame, seed, 0, 0, 0, W / 2, H);
    DrawEye(frame, seed, 1, W / 2, 0, W / 2, H);
    break;
  case StereoLayout::TopAndBottom:
    DrawEye(frame, seed, 0, 0, 0, W, H / 2);
    DrawEye(frame, seed, 1, 0, H / 2, W, H / 2);
    break;
  case StereoLayout::Mono:
    DrawEye(frame, seed, 0, 0, 0, W, H);
    break;
  }
  return frame;
}

int g_failures = 0;
void Expect(StereoLayout actual, StereoLayout expected, const char *what) {
  if (actual == expected)
    return;
  ++g_failures;
  printf("FAILED %s: got %s, expected %s\n", what, StereoLayoutName(actual),
         StereoLayoutName(expected));
}
} // namespace

int main() {
  constexpr StereoLayout layouts[] = {StereoLayout::Mono, StereoLayout::FramePacking,
                                      StereoLayout::SideBySide, StereoLayout::TopAndBottom};
  // Every switch between layouts is noticed within a second (10 pictures).
  for (StereoLayout from : layouts)
    for (StereoLayout to : layouts)
      for (unsigned seed = 0; seed < 20; ++seed) {
        StereoDetector detector;
        detector.Reset(from);
        for (unsigned i = 0; i < 10; ++i)
          detector.Update(Frame(to, seed * 100 + i).data());
        Expect(detector.Current(), to, "switch");
      }

  // A black loading screen or one odd picture must not change anything.
  for (StereoLayout layout : layouts) {
    StereoDetector detector;
    detector.Reset(layout);
    for (int i = 0; i < 50; ++i)
      detector.Update(Image(W * H, 0).data());
    Expect(detector.Current(), layout, "black screen");
    detector.Update(Frame(layout == StereoLayout::Mono ? StereoLayout::FramePacking
                                                       : StereoLayout::Mono, 1).data());
    Expect(detector.Current(), layout, "single odd picture");
  }

  // Split screen: two different players with a black bar between them is 2D.
  for (unsigned seed = 0; seed < 20; ++seed) {
    Image frame(W * H, 0);
    DrawEye(frame, seed, 0, 0, 0, W, 144);
    DrawEye(frame, seed + 1000, 0, 0, 150, W, 144);
    StereoDetector detector;
    for (int i = 0; i < 20; ++i)
      detector.Update(frame.data());
    Expect(detector.Current(), StereoLayout::Mono, "split screen");
  }

  printf("%s\n", g_failures ? "detector_test FAILED" : "detector_test passed");
  return g_failures != 0;
}
