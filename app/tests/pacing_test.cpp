// Plays simulated video with uneven arrival on simulated displays and counts the
// pictures that stay on screen for a wrong number of refreshes.
#include "ScreenMode.h"
#include "Pacing.h"

#include <cstdio>
#include <deque>
#include <random>

namespace {
double DueTime(SteadyClock &frames, LateAllowance &allowance, double arrival) {
  const double steady = frames.Tick(arrival);
  return steady + allowance.Update(frames.Late()) + 0.002;
}

struct Result {
  int uneven = 0;  // wrong number of refreshes
  int skipped = 0; // frames never shown
};

Result Play(double fps, double nominalFps, double hz, double nominalHz, bool steady) {
  std::mt19937 random(1);
  std::uniform_real_distribution<double> jitter(0.0, 0.005), wake(0.0, 0.0007), chance(0.0, 1.0);
  constexpr double kSeconds = 600.0;

  SteadyClock frames, refreshes;
  frames.Reset(1.0 / nominalFps);
  refreshes.Reset(1.0 / nominalHz);
  LateAllowance allowance;
  std::deque<double> queue;
  Result result;
  double nextFrame = 1.0, arrival = 1.0;
  int held = 0, count = 0;
  const double ratio = hz / fps;
  for (int r = 0; r < kSeconds * hz; ++r) {
    const double seen = 1.003 + r / hz + wake(random);
    while (arrival <= seen) {
      queue.push_back(steady ? DueTime(frames, allowance, arrival) : 0.0);
      if (queue.size() > (steady ? 4u : 2u)) {
        queue.pop_front();
        ++result.skipped;
      }
      nextFrame += 1.0 / fps;
      arrival = nextFrame + jitter(random) + (chance(random) < 0.01 ? 0.003 : 0.0);
    }
    const double now = refreshes.Tick(seen);
    size_t take = queue.empty() ? 0 : 1;
    if (steady)
      take = FramesToTake(queue.size(), [&](size_t i) { return queue[i]; }, now, held,
                          frames.Interval(), refreshes.Interval());
    if (take > 0) {
      result.skipped += static_cast<int>(take) - 1;
      queue.erase(queue.begin(), queue.begin() + take);
      if (++count > 10 * fps && (held < std::floor(ratio + 0.01) || held > std::ceil(ratio - 0.01)))
        ++result.uneven;
      held = 0;
    }
    ++held;
  }
  return result;
}

// One hiccup of the PC, as in a real log: a refresh missed and a frame 13 ms late.
// Only the pictures right at the hiccup may suffer.
bool CheckHiccup() {
  constexpr double kFps = 24 / 1.001, kHz = 72;
  SteadyClock frames, refreshes;
  LateAllowance allowance;
  frames.Reset(1.0 / 24);
  refreshes.Reset(1.0 / kHz);
  std::deque<double> queue;
  int frame = 0, held = 0, uneven = 0;
  const int hiccup = static_cast<int>(25 * kHz);
  for (int r = 0; r < 35 * kHz; ++r) {
    if (r == hiccup)
      continue;
    const double seen = 1.003 + r / kHz;
    const auto arrival = [&] {
      const double at = 1.0 + frame / kFps;
      return std::abs(at - 1.0 - hiccup / kHz) < 0.5 / kFps ? at + 0.0132 : at;
    };
    for (; arrival() <= seen; ++frame)
      queue.push_back(DueTime(frames, allowance, arrival()));
    const double now = refreshes.Tick(seen);
    held += refreshes.Steps();
    const size_t take =
        FramesToTake(queue.size(), [&](size_t i) { return queue[i]; }, now, held,
                     frames.Interval(), refreshes.Interval());
    if (take > 0) {
      queue.erase(queue.begin(), queue.begin() + take);
      if (r > hiccup && held != 3)
        ++uneven;
      held = 0;
    }
  }
  printf("After one hiccup: %d uneven\n", uneven);
  return uneven <= 3; // two at the hiccup, one because 72 Hz isn't 71.928
}

// What a real card did: 23.976 fps on a display of 71.928 Hz, but every 40 seconds the
// frames start to come some milliseconds earlier or later. Neither the measured rates
// nor the pictures may show that. This program wakes up late now and then, and is at
// times so late that it really misses a refresh.
bool CheckSteps() {
  constexpr double kFps = 24 / 1.001, kHz = 71.928;
  std::mt19937 random(4);
  std::uniform_real_distribution<double> jitter(0.0, 0.0015), chance(0.0, 1.0);
  SteadyClock frames, refreshes;
  RateMeter frameRate(30.0);
  RefreshMeter refreshRate;
  refreshRate.Reset(1.0 / 72);
  LateAllowance allowance;
  BlendDecision decision;
  frames.Reset(1.0 / 24);
  refreshes.Reset(1.0 / 72, 0); // what Windows says
  std::deque<std::pair<double, double>> queue; // due, arrived
  int frame = 0, held = 0, uneven = 0, blended = 0, missed = 0, pictures = 0, skipped = 0;
  double delay = 0.0, slowest = 1e9, fastest = 0.0;
  for (int r = 0; r < 600 * kHz; ++r) {
    if (r > 0 && chance(random) < 0.0003) {
      ++skipped;
      continue;
    }
    const double seen = 1.003 + r / kHz + jitter(random) +
                        (chance(random) < 0.0005 ? 0.8 / kHz : 0.0);
    const double start = refreshes.Tick(seen);
    refreshRate.Add(seen);
    if (refreshRate.Interval() != 0.0)
      refreshes.SetInterval(refreshRate.Interval());
    const double now = start + 0.5 * refreshes.Interval();
    const auto arrival = [&] {
      const double at = 1.0 + frame / kFps;
      return at + (static_cast<int>(at / 40.0) % 2 ? 0.0045 : 0.0);
    };
    for (; arrival() + jitter(random) <= now; ++frame) {
      const double at = arrival() + jitter(random);
      const double steady = frames.Tick(at, 1);
      frameRate.Add(at, 1);
      if (frameRate.Seconds() > 8.0)
        frames.SetInterval(VideoInterval(frameRate.Interval()));
      queue.push_back({steady + allowance.Update(frames.Late()) + EarlyMargin(1.0 / kHz), at});
    }
    held += refreshes.Steps();
    missed += refreshes.Steps() - 1;
    if (r > 10 * kHz) {
      blended += decision.Update(VideoInterval(frameRate.Interval()), refreshRate.Interval());
      slowest = std::min(slowest, 1.0 / refreshRate.Interval());
      fastest = std::max(fastest, 1.0 / refreshRate.Interval());
    }
    const size_t take =
        FramesToTake(queue.size(), [&](size_t i) { return queue[i].first; }, now, held,
                     frames.Interval(), refreshes.Interval());
    if (take > 0) {
      if (r > 10 * kHz) {
        uneven += held != 3;
        delay += 1.003 + (r + 1) / kHz - queue[take - 1].second;
        ++pictures;
      }
      queue.erase(queue.begin(), queue.begin() + take);
      held = 0;
    }
  }
  const bool ok = uneven <= 2 + 2 * skipped && blended == 0 && missed == skipped && slowest > 71.925 &&
                  fastest < 71.931 && delay / pictures < 0.030;
  printf("Frames that step by 4.5 ms every 40 s, 10 minutes: %d uneven, blended %d, missed %d of %d, "
         "measured %.3f to %.3f Hz, %.1f ms from card to screen %s\n", uneven, blended, missed, skipped,
         slowest, fastest, delay / pictures * 1000.0, ok ? "ok" : "WRONG");
  return ok;
}

// A card that loses frames: every one is counted by the card's times, and the rate of the
// film stays right.
bool CheckLosses() {
  constexpr double kFps = 24 / 1.001;
  std::mt19937 random(5);
  std::uniform_real_distribution<double> jitter(-0.002, 0.002), chance(0.0, 1.0);
  SteadyClock stamps;
  stamps.Reset(1.0 / 24);
  RateMeter rate(30.0);
  int lost = 0, counted = 0;
  double worst = 0.0;
  for (int frame = 0; frame < 300 * kFps; ++frame) {
    if (frame > 0 && (frame % 48 == 0 || chance(random) < 0.02)) {
      ++lost;
      continue;
    }
    const double at = 1.0 + frame / kFps + jitter(random);
    stamps.Tick(at);
    counted += stamps.Steps() - 1;
    rate.Add(at, stamps.Steps());
    if (rate.Seconds() > 8.0)
      worst = std::max(worst, std::abs(1.0 / rate.Interval() - kFps));
  }
  const bool ok = counted == lost && worst < 0.012;
  printf("Card that loses frames: %d of %d counted, rate off by %.4f fps at most %s\n", counted,
         lost, worst, ok ? "ok" : "WRONG");
  return ok;
}

// A PC that is far too slow notices refreshes at any time after they happened, or not at
// all. The measured rate has to be true even then, from any first guess.
bool CheckOverload() {
  bool ok = true;
  for (double hz : {23.976, 59.94, 60.0, 71.928, 95.904, 119.88, 240.0})
    for (double guess : {0.96, 1.0, 1.04}) {
      std::mt19937 random(6);
      std::uniform_real_distribution<double> chance(0.0, 1.0);
      RefreshMeter meter;
      meter.Reset(guess / hz);
      double worst = 0.0, seen = 1000.0;
      for (int r = 0; r < 60 * hz;) {
        seen = std::max(seen, 1000.0 + r / hz) + 1e-4;
        if (chance(random) < 0.3)
          seen += chance(random) * 3.0 / hz;
        meter.Add(seen);
        if (meter.Interval() != 0.0)
          worst = std::max(worst, std::abs(1.0 / meter.Interval() - hz));
        r = static_cast<int>((seen - 1000.0) * hz + 1e-6) + 1;
      }
      const double end = std::abs(1.0 / meter.Interval() - hz);
      if (worst < 0.03 && end < 0.004)
        continue;
      ok = false;
      printf("Overloaded PC, %.3f Hz: off by %.4f at most, %.4f at the end WRONG\n", hz, worst, end);
    }
  printf("Overloaded PC: measured rates %s\n", ok ? "ok" : "WRONG");
  return ok;
}

// As in a real log: at 119.88 Hz the GPU gets slow for 0.2 s every 2.3 s, and a refresh in
// which a frame comes from the card takes 10 ms then, more than a refresh. Working ahead has
// to end the misses. A PC that is fast enough, or slow only once, must not get that delay.
bool CheckDrawAhead(const char *name, double slowMs, double every, int expectedQueue) {
  constexpr double kHz = 119.88;
  DrawAhead ahead;
  ahead.Settle(2.0);
  std::deque<int> shown;     // refreshes at which the frames that wait are shown
  double finished = 0.0;     // when the GPU is done with everything so far
  int last = 0, lateMisses = 0, misses = 0;
  for (int r = 0; r < 300 * kHz;) {
    const double start = r / kHz;
    const int steps = r - last;
    last = r;
    if (r > 0)
      ahead.Note(steps, start);
    misses += steps > 1 ? steps - 1 : 0;
    lateMisses += start > 100.0 && steps > 1;
    const bool slow = std::fmod(start, every) < 0.2 && start > 3.0;
    const double begin = start + (ahead.Late(start) ? 0.5 / kHz : 0.0);
    finished = std::max(finished, begin) + (slow && r % 5 == 0 ? slowMs : 2.5) / 1000.0;
    int at = std::max(static_cast<int>(std::ceil(finished * kHz)), r + 1);
    if (!shown.empty())
      at = std::max(at, shown.back() + 1);
    shown.push_back(at);
    // The next one can be drawn once fewer than Queue() are waiting.
    while (static_cast<int>(shown.size()) >= ahead.Queue() && !shown.empty()) {
      r = std::max(r, shown.front());
      shown.pop_front();
    }
  }
  const bool ok = ahead.Queue() == expectedQueue && lateMisses == 0;
  printf("%s: %d refreshes missed, %d after 100 s, drawn %d ahead %s\n", name, misses, lateMisses,
         ahead.Queue(), ok ? "ok" : "WRONG");
  return ok;
}

// The gaps are from a real log of a game being started: the card sends 8.4 frames per
// second without a signal. Single lost frames are no lost signal.
bool CheckSignalWatch() {
  SignalWatch watch;
  bool ok = true;
  const auto add = [&](int count, double gap, bool goneAfter) {
    for (int i = 0; i < count; ++i)
      watch.Add(gap);
    ok = ok && watch.Gone() == goneAfter;
  };
  add(100, 1 / 59.94, false);
  add(1, 2 / 59.94, false); // one frame lost
  add(1, 4 / 23.976, false); // three film frames lost
  add(100, 1 / 23.976, false);
  add(1, 0.35, true);
  add(20, 0.117, true);
  add(9, 1 / 59.94, true);
  add(1, 1 / 59.94, false);
  add(1, 0.208, false);
  add(1, 0.208, true); // the second one in a row
  printf("No signal is told from lost frames %s\n", ok ? "ok" : "WRONG");
  return ok;
}

// Rates from the logs of real displays, and what fits films and games best on each.
bool CheckSuggestions() {
  const auto check = [](std::vector<unsigned> rates, unsigned film, unsigned game) {
    std::vector<ScreenMode> modes = {{1920, 1080, 239760}}; // another size
    for (unsigned rate : rates)
      modes.push_back({3840, 2160, rate});
    const unsigned f = SuggestMode(modes, 3840, 2160, 24000.0 / 1001).milliHz;
    const unsigned g = SuggestMode(modes, 3840, 2160, 60000.0 / 1001).milliHz;
    const bool ok = f == film && g == game;
    printf("Suggested %.3f Hz for films, %.3f Hz for games %s\n", f / 1000.0, g / 1000.0,
           ok ? "ok" : "WRONG");
    return ok;
  };
  bool ok = check({120000, 59940, 59997, 119880, 164975}, 119880, 119880);
  ok = check({60000, 95904, 71928, 72000, 96000, 120000}, 95904, 120000) && ok;
  ok = check({60000, 59940, 50000, 24000, 23976}, 23976, 59940) && ok;
  ok = check({60000}, 60000, 60000) && ok;
  ok = check({60000, 164975}, 164975, 60000) && ok;
  ok = SuggestMode({}, 3840, 2160, 24.0) == ScreenMode{} && ok;
  // Consoles that send 60 and not 59.94
  const auto whole = [](std::vector<unsigned> rates, double fps, unsigned want) {
    std::vector<ScreenMode> modes;
    for (unsigned rate : rates)
      modes.push_back({3840, 2160, rate});
    const unsigned got = SuggestMode(modes, 3840, 2160, fps).milliHz;
    printf("%.3f Hz for %.3f fps %s\n", got / 1000.0, fps, got == want ? "ok" : "WRONG");
    return got == want;
  };
  ok = whole({120000, 59940, 59997, 119880, 164975}, 60.0, 120000) && ok;
  ok = whole({60000, 119880}, 60.0, 60000) && ok;
  ok = whole({119880}, 60.0, 119880) && ok;
  ok = whole({60000, 71928, 72000, 95904, 100000}, 24.0, 72000) && ok;
  ok = whole({60000, 100000, 119880}, 50.0, 100000) && ok;

  const auto standard = [](double fps, double want) {
    const double got = StandardRate(fps);
    const bool right = std::abs(got - want) < 1e-9;
    printf("%.4f fps means %.4f %s\n", fps, got, right ? "ok" : "WRONG");
    return right;
  };
  ok = standard(60.009, 60.0) && ok;
  ok = standard(59.932, 60.0 / 1.001) && ok;
  ok = standard(23.978, 24.0 / 1.001) && ok;
  ok = standard(24.003, 24.0) && ok;
  ok = standard(50.0, 50.0) && ok;
  ok = standard(59.97, 0.0) && ok;
  ok = standard(0.0, 0.0) && ok;

  const auto card = [](std::vector<unsigned> ticks, double want) {
    CardRate rate;
    double got = 0.0;
    for (const unsigned t : ticks)
      got = rate.Update(t);
    const bool right = std::abs(got - want) < 1e-9;
    printf("Card says %.4f fps %s\n", got, right ? "ok" : "WRONG");
    return right;
  };
  ok = card({400000, 400001}, 60.0) && ok;
  ok = card({400400, 400388}, 60.0 / 1.001) && ok;
  ok = card({1001000, 1001007}, 24.0 / 1.001) && ok;
  ok = card({400000}, 0.0) && ok;                 // once isn't enough
  ok = card({400000, 400400}, 0.0) && ok;         // still changing
  ok = card({400000, 0, 400400}, 0.0) && ok;
  ok = card({400000, 400400, 400400}, 60.0 / 1.001) && ok;
  ok = card({400200, 400200}, 24e6 / 400200) && ok; // no video has it, but it is what comes

  const auto size = [](ScreenMode own, std::vector<ScreenMode> listed,
                       std::vector<ScreenMode> offered, unsigned across, unsigned down,
                       ScreenMode want) {
    const ScreenMode got = SuggestSize(own, listed, offered, across, down);
    const bool right = got.width == want.width && got.height == want.height;
    printf("Suggested %ux%u for %u x %u eyes on %ux%u %s\n", got.width, got.height, across, down,
           own.width, own.height, right ? "ok" : "WRONG");
    return right;
  };
  // Glasses: 16:9 per eye, whether the desktop is in one shape or the other
  const std::vector<ScreenMode> glasses = {{1920, 1200}, {3840, 1200}, {1920, 1080}};
  const std::vector<ScreenMode> all = {{3840, 1200}, {3840, 1080}, {1920, 1200}, {1920, 1080}};
  ok = size({3840, 1200}, glasses, all, 2, 1, {3840, 1080}) && ok;
  ok = size({3840, 1080}, glasses, all, 2, 1, {3840, 1080}) && ok;
  ok = size({1920, 1200}, glasses, all, 2, 1, {3840, 1080}) && ok;
  ok = size({1920, 1200}, glasses, all, 1, 1, {1920, 1080}) && ok;
  ok = size({3840, 1200}, glasses, {{3840, 1200}}, 2, 1, {3840, 1200}) && ok;
  // A normal display keeps its own size, also where the PC could scale to another one
  const std::vector<ScreenMode> scaled = {{2560, 1600}, {2560, 1440}, {1920, 1080}};
  ok = size({2560, 1600}, {{2560, 1600}}, scaled, 1, 1, {2560, 1600}) && ok;
  ok = size({1920, 1080}, {{3840, 2160}}, {{3840, 2160}, {1920, 1080}}, 2, 1, {3840, 2160}) && ok;
  ok = size({3440, 1440}, {{3440, 1440}, {1920, 1080}}, {}, 1, 1, {3440, 1440}) && ok;
  // Both eyes at full size on top of each other
  ok = size({1920, 1080}, {{1920, 1080}, {1920, 2160}}, {}, 1, 2, {1920, 2160}) && ok;
  return ok;
}

// Blended playback: every picture has to get the same share of the screen time.
bool CheckBlending(double fps, double hz, bool expected) {
  std::mt19937 random(3);
  std::uniform_real_distribution<double> jitter(0.0, 0.002);
  SteadyClock frames, refreshes;
  RateMeter frameRate(30.0);
  RefreshMeter refreshRate;
  refreshRate.Reset(1.0 / hz);
  frames.Reset(1.0 / std::ceil(fps - 0.01));
  refreshes.Reset(1.0 / hz);
  LateAllowance allowance;
  BlendDecision decision;
  std::deque<std::pair<int, double>> queue; // number and due time
  std::vector<double> shown(static_cast<size_t>(fps * 130), 0.0);
  int current = -1, frame = 0, switched = 0;
  bool blend = false;
  double arrival = 1.0;
  for (int r = 0; r < 120 * hz; ++r) {
    const double seen = 1.003 + r / hz;
    for (; arrival <= seen; arrival = 1.0 + frame / fps + jitter(random)) {
      frameRate.Add(arrival, 1);
      if (frameRate.Seconds() > 8.0)
        frames.SetInterval(VideoInterval(frameRate.Interval()));
      queue.push_back({frame++, DueTime(frames, allowance, arrival) - 0.002});
    }
    const double now = refreshes.Tick(seen, 1), length = refreshes.Interval();
    refreshRate.Add(seen);
    if (r > 10 * hz) {
      const bool wanted = decision.Update(VideoInterval(frameRate.Interval()), refreshRate.Interval());
      switched += wanted != blend;
      blend = wanted;
    }
    while (!queue.empty() && queue.front().second + length <= now) {
      current = queue.front().first;
      queue.pop_front();
    }
    double share = 0.0;
    if (!queue.empty() && queue.front().second < now) {
      share = (now - queue.front().second) / length;
      shown[queue.front().first] += share;
    }
    if (current >= 0)
      shown[current] += 1.0 - share;
  }
  double worst = 0.0;
  for (int i = static_cast<int>(20 * fps); i < static_cast<int>(100 * fps); ++i)
    worst = std::max(worst, std::abs(shown[i] / (hz / fps) - 1.0));
  const bool ok = blend == expected && switched == (expected ? 1 : 0) && (!expected || worst < 0.02);
  printf("%7.3f fps at %7.3f Hz: blending %s, switched %d times, screen time off by %.2f%% at "
         "most %s\n", fps, hz, blend ? "on" : "off", switched, blend ? worst * 100.0 : 0.0,
         ok ? "ok" : "WRONG");
  return ok;
}
} // namespace

int main() {
  // What can't be avoided is one correction each time the two rates have drifted
  // apart by a whole refresh.
  const struct { double fps, nominalFps, hz, nominalHz; } cases[] = {
      {24 / 1.001, 24, 24 / 1.001, 23.976}, {24 / 1.001, 24, 24, 24},
      {24 / 1.001, 24, 60, 60},         {24 / 1.001, 24, 72, 72},
      {24 / 1.001, 24, 120, 120},       {24 / 1.001, 24, 120 / 1.001, 119.88},
      {60 / 1.001, 60, 60, 60},         {60 / 1.001, 60, 60 / 1.001, 59.94},
      {60 / 1.001, 60, 120, 120},       {60, 60, 60 / 1.001, 59.94},
  };
  bool ok = CheckHiccup();
  ok = CheckSteps() && ok;
  ok = CheckLosses() && ok;
  ok = CheckOverload() && ok;
  ok = CheckSignalWatch() && ok;
  ok = CheckSuggestions() && ok;
  ok = CheckDrawAhead("GPU slow now and then", 10.0, 2.3, 2) && ok;
  ok = CheckDrawAhead("Fast PC", 3.0, 2.3, 1) && ok;
  ok = CheckDrawAhead("Too slow for drawing late", 6.0, 2.3, 1) && ok;
  ok = CheckDrawAhead("One hiccup a minute", 10.0, 1000.0, 1) && ok;
  const struct { double fps, hz; bool blend; } blends[] = {
      {24 / 1.001, 72, true},           {24 / 1.001, 60, true},
      {24 / 1.001, 120, true},          {24 / 1.001, 72 / 1.001, false},
      {24 / 1.001, 71.927, false},      {24 / 1.001, 120 / 1.001, false},
      {24, 72, false},                  {60 / 1.001, 120, true},
      {60 / 1.001, 60, false},          {60 / 1.001, 120 / 1.001, false},
  };
  for (const auto &b : blends)
    ok = CheckBlending(b.fps, b.hz, b.blend) && ok;
  for (const auto &c : cases) {
    const Result before = Play(c.fps, c.nominalFps, c.hz, c.nominalHz, false);
    const Result now = Play(c.fps, c.nominalFps, c.hz, c.nominalHz, true);
    const double ratio = c.hz / c.fps;
    const double drift = std::abs(c.hz - c.fps * std::round(ratio));
    const int allowed = std::abs(ratio - std::round(ratio)) > 0.1 ? 0 : int(drift * 600.0) + 2;
    const bool good = now.uneven + now.skipped <= allowed;
    ok = ok && good;
    printf("%7.3f fps at %7.3f Hz, 10 minutes: %5d uneven, %3d skipped as they come; "
           "%3d uneven, %3d skipped when paced (up to %d expected) %s\n",
           c.fps, c.hz, before.uneven, before.skipped, now.uneven, now.skipped, allowed,
           good ? "ok" : "WRONG");
  }
  printf(ok ? "pacing_test passed\n" : "pacing_test FAILED\n");
  return ok ? 0 : 1;
}
