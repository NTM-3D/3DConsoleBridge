#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

// Holds sound between the capture card and the speakers and plays it a fixed time after
// it was captured. The clocks of the two differ a little, so it is played up to 0.3%
// faster or slower to keep that time, which can't be heard. Stereo only.
class SoundBuffer {
public:
  explicit SoundBuffer(double rate) : m_rate(rate), m_data(kFrames * 2) {}

  // `firstAt` is when the first of the samples was captured.
  void Push(const float *samples, size_t frames, double firstAt) {
    const double start = firstAt - m_written / m_rate; // time of sample 0
    if (m_written == 0 || std::abs(start - m_start) > 0.05) {
      m_start = start; // the first, or the card paused
    } else {
      m_start += (start - m_start) * 0.01;
      if (m_ranDry) { // it only came too late
        ++m_gaps;
        m_shortest = std::min(m_played + 0.005, 0.2);
      }
    }
    m_ranDry = false;
    for (size_t i = 0; i < frames; ++i, ++m_written)
      for (int c = 0; c < 2; ++c)
        m_data[(m_written % kFrames) * 2 + c] = samples ? samples[i * 2 + c] : 0.0f;
  }

  // Fills `out` with what is to be heard from `heardAt` on, `delay` seconds after it was
  // captured. When it hasn't arrived by then, the delay grows. It goes back once all sound
  // of half a minute was there early enough for less.
  void Pull(float *out, size_t frames, double heardAt, double delay) {
    const double wanted = std::max(delay, m_shortest);
    const double target = (heardAt - wanted - m_start) * m_rate;
    const double error = target - m_read;
    double step = 1.0;
    if (!m_playing || std::abs(error) > 0.06 * m_rate) {
      m_read = target; // start, or too far off to catch up unheard
      m_gain = 0.0f;
      m_playing = true;
    } else {
      m_error += (error - m_error) * 0.05;
      step = 1.0 + std::clamp(m_error / m_rate, -0.003, 0.003);
    }
    m_delay = heardAt - (m_start + m_read / m_rate);
    for (size_t i = 0; i < frames; ++i, m_read += step) {
      const auto at = static_cast<int64_t>(std::floor(m_read));
      const bool there = at >= 1 && at + 2 < static_cast<int64_t>(m_written) &&
                         at > static_cast<int64_t>(m_written) - static_cast<int64_t>(kFrames) + 1;
      if (!there) {
        // Nothing to play. It fades in again once there is.
        if (m_written > 0 && at + 2 >= static_cast<int64_t>(m_written))
          m_ranDry = true;
        m_gain = 0.0f;
        out[i * 2] = out[i * 2 + 1] = 0.0f;
        continue;
      }
      const float t = static_cast<float>(m_read - at);
      for (int c = 0; c < 2; ++c) {
        const float a = Sample(at - 1, c), b = Sample(at, c), d = Sample(at + 1, c),
                    e = Sample(at + 2, c);
        out[i * 2 + c] = m_gain * (b + 0.5f * t * (d - a + t * (2 * a - 5 * b + 4 * d - e +
                                                             t * (3 * (b - d) + e - a))));
      }
      m_gain = std::min(1.0f, m_gain + 1.0f / 240.0f);
    }
    m_played = wanted;
    if (m_ranDry) {
      m_playing = false;
      m_spare = 1.0;
      m_spareFrames = 0;
      return;
    }
    // How much earlier it could have been played.
    m_spare = std::min(m_spare, (static_cast<double>(m_written) - m_read) / m_rate);
    m_spareFrames += frames;
    if (m_spareFrames > 30.0 * m_rate) {
      m_shortest = std::min(m_shortest, std::max(0.0, m_delay - m_spare + 0.005));
      m_spare = 1.0;
      m_spareFrames = 0;
    }
  }

  double Delay() const { return m_delay; }     // of what was pulled last
  int Gaps() const { return m_gaps; }          // times that sound came too late

private:
  static constexpr size_t kFrames = 1 << 16; // over a second

  float Sample(int64_t frame, int channel) const {
    return m_data[(static_cast<size_t>(frame) % kFrames) * 2 + channel];
  }

  double m_rate;
  std::vector<float> m_data;
  uint64_t m_written = 0;
  double m_start = 0.0;
  double m_read = 0.0;
  double m_error = 0.0;
  double m_shortest = 0.0; // delay that this PC needs
  double m_spare = 1.0;    // seconds that the sound was there too early, at least
  size_t m_spareFrames = 0; // played while that was measured
  double m_played = 0.0;   // delay that was asked for last
  double m_delay = 0.0;
  float m_gain = 0.0f;
  bool m_playing = false;
  bool m_ranDry = false;
  int m_gaps = 0;
};
