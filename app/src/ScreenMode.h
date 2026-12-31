#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

struct ScreenMode {
  unsigned width = 0, height = 0;
  unsigned milliHz = 0; // 23976 and 24000 are different modes
  bool operator==(const ScreenMode &o) const {
    return width == o.width && height == o.height && milliHz == o.milliHz;
  }
};

// The best size for a picture of 16:9 per eye. `across` and `down` are how many eyes the
// output puts next to and below each other at full size. `own` is what the display runs at,
// `listed` what the monitor says about itself, its own size first, and `offered` everything
// that Windows offers, which can include sizes that the PC only scales to.
inline ScreenMode SuggestSize(const ScreenMode &own, const std::vector<ScreenMode> &listed,
                              const std::vector<ScreenMode> &offered, unsigned across,
                              unsigned down) {
  const auto eyeAspect = [&](const ScreenMode &m) {
    return (double(m.width) / across) / (double(m.height) / down);
  };
  const auto bothFit = [&](const ScreenMode &m) {
    return across * down > 1 && eyeAspect(m) > 1.25 && eyeAspect(m) < 2.5;
  };
  const auto larger = [](const ScreenMode &a, const ScreenMode &b) {
    return a.width * a.height > b.width * b.height;
  };
  ScreenMode best = own;
  if (!bothFit(own)) {
    if (!listed.empty() && larger(listed[0], best))
      best = listed[0];
    for (const ScreenMode &m : listed)
      if (bothFit(m) && (larger(m, best) || !bothFit(best)))
        best = m;
  }
  // Without the lines that would stay black, such as 3840x1080 instead of 3840x1200.
  const ScreenMode full = best;
  for (const ScreenMode &m : bothFit(full) ? offered : listed)
    if (m.width == full.width && m.height < full.height &&
        std::abs(eyeAspect(m) - 16.0 / 9.0) < 0.02)
      best = m;
  return best;
}

// Firmware may add up to three unused lines at the bottom, because Windows has
// trouble with odd heights such as 2205.
inline bool IsFramePackedSize(unsigned width, unsigned height) {
  return (width == 1920 && height >= 2205 && height <= 2208) ||
         (width == 1280 && height >= 1470 && height <= 1472);
}

// How far a display with this rate is off from video with `fps`, as a share of the time. 0
// where every frame gets the same number of refreshes.
inline double Unevenness(unsigned milliHz, double fps) {
  const double rate = milliHz / 1000.0, ratio = rate / fps;
  const double refreshes = std::abs(ratio - std::max(1.0, std::round(ratio))) * fps; // per second
  return refreshes < 0.02 ? 0.0 : refreshes / rate; // the rates are rounded
}

// The rate behind a measured one: a whole number of frames per second, or that / 1.001 as in
// 59.94. 0 = it isn't close enough to either.
inline double StandardRate(double fps) {
  const double whole = std::round(fps);
  for (const double rate : {whole, whole / 1.001})
    if (rate > 0.0 && std::abs(fps / rate - 1.0) < 0.00025) // the two are 0.001 apart
      return rate;
  return 0.0;
}

// The rate of the console as the card reports it, by its own clock: the length of a frame in
// steps of 1 / 24 MHz. Right after a change that can be wrong, so two in a row have to agree.
class CardRate {
public:
  // 0 = not known yet.
  double Update(unsigned ticks) {
    const double fps = ticks ? 24e6 / ticks : 0.0;
    const bool same = fps > 0.0 && std::abs(fps / m_last - 1.0) < 0.0001;
    m_last = fps;
    if (!same)
      return 0.0;
    const double standard = StandardRate(fps);
    return standard != 0.0 ? standard : fps;
  }

private:
  double m_last = 0.0;
};

// The best rate in this size: the fastest of those that are even with the video, otherwise
// of those that come closest to that. All 0 if there is none.
inline ScreenMode SuggestMode(const std::vector<ScreenMode> &modes, unsigned width,
                              unsigned height, double fps) {
  ScreenMode best;
  for (const ScreenMode &m : modes) {
    if (m.width != width || m.height != height || m.milliHz == 0)
      continue;
    const double gain = Unevenness(best.milliHz, fps) - Unevenness(m.milliHz, fps);
    if (best.milliHz == 0 || gain > 1e-5 || (gain > -1e-5 && m.milliHz > best.milliHz))
      best = m;
  }
  return best;
}
