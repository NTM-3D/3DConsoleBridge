// Plays a tone through SoundBuffer between two clocks that differ, and checks that it
// stays in time, without gaps or clicks.
#include "SoundBuffer.h"

#include <cstdio>
#include <random>

namespace {
constexpr double kRate = 48000.0, kPi = 3.14159265358979;

// `drift`: how much faster the card's clock runs. `delay` is what is asked for.
bool Play(double drift, double delay, double expected) {
  std::mt19937 random(1);
  std::uniform_real_distribution<double> jitter(0.0, 0.003);
  SoundBuffer buffer(kRate);
  std::vector<float> in(960), out(960);
  const double tone = 2 * kPi * 440.0; // at the time of capture
  double captured = 0.0, played = 0.0, arrives = 0.012, asks = 0.0;
  long long written = 0;
  double worstDelay = 0.0, worstStep = 0.0;
  float last = 0.0f;
  while (played < 120.0) {
    if (arrives < asks) { // 10 ms of sound from the card
      const double first = captured;
      for (int i = 0; i < 480; ++i, captured += 1.0 / (kRate * (1.0 + drift)))
        in[i * 2] = in[i * 2 + 1] = static_cast<float>(0.5 * std::sin(tone * captured));
      buffer.Push(in.data(), 480, first + jitter(random) * 0.1);
      arrives = captured + 0.012 + jitter(random);
      continue;
    }
    played = written / kRate; // heard 22 ms after it is asked for
    buffer.Pull(out.data(), 480, asks + 0.022, delay);
    written += 480;
    for (int i = 0; i < 480; ++i) {
      if (played > 60.0) {
        worstStep = std::max<double>(worstStep, std::abs(out[i * 2] - last));
      }
      last = out[i * 2];
    }
    if (played > 60.0)
      worstDelay = std::max(worstDelay, std::abs(buffer.Delay() - expected));
    asks = written / kRate;
  }
  const double steepest = 0.5 * tone / kRate * 1.01;
  const bool ok = worstDelay < (delay == expected ? 0.004 : 0.006) && worstStep < steepest && buffer.Gaps() <= (delay == expected ? 0 : 1);
  printf("Clock off by %+.0f ppm, %.0f ms asked: %.1f ms off at most, steepest step %.4f of %.4f, "
         "%d gaps %s\n", drift * 1e6, delay * 1000, worstDelay * 1000, worstStep, steepest,
         buffer.Gaps(), ok ? "ok" : "WRONG");
  return ok;
}
// Sound that comes late for a few seconds makes the delay grow, but not for good. Before
// and after, this one needs 44 to 54 ms, and 5 ms are kept in reserve.
bool Settles() {
  SoundBuffer buffer(kRate);
  std::vector<float> in(960, 0.1f), out(960);
  double grown = 0.0, delay = 0.0, step = 0.0;
  for (int i = 0, arrived = 0; i < 30000; ++i) { // 10 ms each
    const double now = i * 0.01, late = now > 20.0 && now < 22.0 ? 0.060 : 0.012;
    for (; (arrived + 1) * 0.01 + late <= now; ++arrived)
      buffer.Push(in.data(), 480, arrived * 0.01);
    buffer.Pull(out.data(), 480, now + 0.022, 0.043);
    if (now > 100.0)
      step = std::max(step, std::abs(buffer.Delay() - delay));
    delay = buffer.Delay();
    grown = std::max(grown, delay);
  }
  const bool ok = grown > 0.080 && delay < 0.060 && step < 0.0005;
  printf("Late for 2 s: delay grew to %.1f ms, %.1f ms after 5 minutes %s\n", grown * 1000,
         delay * 1000, ok ? "ok" : "WRONG");
  return ok;
}
// The first sound comes 60 ms later than the rest. That must not delay it for long.
bool Starts() {
  SoundBuffer buffer(kRate);
  std::vector<float> in(960, 0.1f), out(960);
  double first = 0.0, delay = 0.0, silent = 0.0;
  for (int i = 0, arrived = 0; i < 1000; ++i) { // 10 ms each
    const double now = i * 0.01, late = now < 0.5 ? 0.072 : 0.012;
    for (; (arrived + 1) * 0.01 + late <= now; ++arrived)
      buffer.Push(in.data(), 480, arrived * 0.01);
    buffer.Pull(out.data(), 480, now + 0.022, 0.058);
    if (now < 1.0)
      first = std::max(first, buffer.Delay());
    if (now > 3.5)
      delay = std::max(delay, buffer.Delay());
    for (int s = 0; now > 1.0 && s < 480; ++s)
      silent += out[s * 2] == 0.0f ? 1000.0 / kRate : 0.0;
  }
  const bool ok = first > 0.1 && delay < 0.075 && silent < 1.0;
  printf("Late at the start: %.1f ms, then %.1f ms, %.1f ms silent %s\n", first * 1000,
         delay * 1000, silent, ok ? "ok" : "WRONG");
  return ok;
}
} // namespace

int main() {
  bool ok = Play(0.0, 0.062, 0.062);
  ok = Play(150e-6, 0.062, 0.062) && ok;
  ok = Play(-150e-6, 0.062, 0.062) && ok;
  ok = Play(1.0 / 1000, 0.062, 0.062) && ok; // a console that sends 60 fps as 59.94
  ok = Play(100e-6, 0.010, 0.050) && ok;     // less than this PC can do, so it grows
  ok = Settles() && ok;
  ok = Starts() && ok;
  printf(ok ? "sound_test passed\n" : "sound_test FAILED\n");
  return ok ? 0 : 1;
}
