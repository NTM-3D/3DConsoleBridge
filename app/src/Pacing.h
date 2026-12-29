#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <deque>
#include <functional>
#include <vector>

// Frames reach the program a few milliseconds early or late. Shown as they come, a
// film picture stays on screen for 4, 5 or 6 refreshes at random instead of always
// 5, which is visible as stutter although no frame is lost. So the times of the
// frames and of the display are smoothed, and frames are shown by those.

// Follows something that ticks regularly but is noticed with varying delay.
class SteadyClock {
public:
  // `minSteps` is 0 for ticks that can be noticed nearly a whole one late. If one is
  // taken for the tick after it, that one comes right behind and counts as no step.
  // The interval of such ticks isn't followed, SetInterval() has to tell it.
  void Reset(double interval, int minSteps = 1) {
    m_interval = m_nominal = interval;
    m_tolerance = 0.02;
    m_minSteps = minSteps;
    m_time = 0.0;
  }

  // The interval is known from a longer measurement. From now on only the moment of the
  // ticks is followed, so that a few late ones don't pass for another rhythm.
  void SetInterval(double interval) {
    m_nominal = interval;
    m_tolerance = 0.0003;
    m_interval = std::clamp(m_interval, (1.0 - m_tolerance) * interval,
                            (1.0 + m_tolerance) * interval);
  }

  // `seenAt` is when a tick was noticed. `steps` is how many ticks passed since the
  // last call, -1 = work it out. Returns when the tick really happened. Ticks are
  // noticed late but never early, so 1.6 intervals are one late tick and not two.
  double Tick(double seenAt, int steps = -1) {
    // With `minSteps` 0 even 1.8 are one, unless the last was that late as well.
    const double slack = m_minSteps > 0 ? 0.25 : m_late > 0.75 * m_interval ? 0.3 : 0.1;
    if (steps < 0)
      steps = std::max(m_minSteps, static_cast<int>(std::floor((seenAt - m_time) / m_interval + slack)));
    m_steps = m_time == 0.0 ? 1 : steps;
    m_late = 0.0;
    const double expected = m_time + steps * m_interval;
    const double error = seenAt - expected;
    // A single tick that is far off says nothing about the rhythm. Many in a row do.
    m_off = m_minSteps > 0 && std::abs(error) > 0.005 ? m_off + 1 : 0;
    if (m_time == 0.0 || std::abs(error) > 1.5 * m_interval || steps > 30 || m_off >= 10) {
      m_off = 0;
      return m_time = seenAt; // first tick, or out of step
    }
    m_late = error;
    if (m_minSteps == 0) { // the earliest are right, however many come late
      m_time = expected + (error < 0.0 ? 0.5 * error : 0.1 * std::min(error, 0.0005));
      return m_time;
    }
    const double trusted = std::clamp(error, -0.002, 0.002);
    m_time = expected + 0.1 * trusted;
    m_interval = std::clamp(m_interval + 0.0025 * trusted / steps,
                            (1.0 - m_tolerance) * m_nominal, (1.0 + m_tolerance) * m_nominal);
    return m_time;
  }

  double Time() const { return m_time; }   // of the last tick
  double Interval() const { return m_interval; }
  int Steps() const { return m_steps; }    // of the last tick
  double Late() const { return m_late; }   // of the last tick, negative = early

private:
  double m_interval = 1.0 / 60.0;
  double m_nominal = 1.0 / 60.0;
  double m_tolerance = 0.02;
  int m_minSteps = 1;
  double m_time = 0.0;
  double m_late = 0.0;
  int m_steps = 1;
  int m_off = 0; // ticks in a row that were far off
};

// Measures how long one tick takes: the straight line through many seconds of ticks.
// A single late tick, or all of them moving by some milliseconds, hardly tilts it.
class RateMeter {
public:
  explicit RateMeter(double window = 20.0) : m_window(window) {}
  void Reset() { *this = RateMeter(m_window); }
  void Add(double time, int steps) {
    m_count += steps;
    m_ticks.push_back({m_count, time});
    while (time - m_ticks.front().time > m_window)
      m_ticks.pop_front();
    const double n = double(m_ticks.size());
    double count = 0.0, at = 0.0, both = 0.0, square = 0.0;
    for (const Tick &t : m_ticks) {
      count += (t.count - m_count) / n;
      at += (t.time - time) / n;
    }
    for (const Tick &t : m_ticks) {
      both += (t.count - m_count - count) * (t.time - time - at);
      square += (t.count - m_count - count) * (t.count - m_count - count);
    }
    m_interval = square > 0.0 ? both / square : 0.0;
  }
  double Seconds() const { return m_ticks.empty() ? 0.0 : m_ticks.back().time - m_ticks.front().time; }
  double Interval() const { return m_interval; }

private:
  struct Tick { double count, time; };
  double m_window;
  std::deque<Tick> m_ticks;
  double m_count = 0.0;
  double m_interval = 0.0;
};

// Measures the rate of a display from the times at which its refreshes were noticed,
// some of them late and some not at all. Counting refreshes would go wrong then, so this
// finds the frequency that fits all of the times best.
class RefreshMeter {
public:
  // `roughly` is the expected length of a refresh, right within 5%.
  void Reset(double roughly) {
    *this = RefreshMeter();
    m_rate = 1.0 / roughly;
  }
  void Add(double time) {
    m_times.push_back(time);
    while (time - m_times.front() > 20.0)
      m_times.pop_front();
    const double seconds = time - m_times.front();
    if (seconds < 5.0 || time < m_nextAt)
      return;
    m_nextAt = time + 1.0;
    // The peak is 1 / seconds wide on both sides.
    const double step = 0.25 / seconds, range = m_known ? 4.0 * step : 0.05 * m_rate;
    double best = m_rate, strength = 0.0;
    for (double rate = m_rate - range; rate <= m_rate + range; rate += step)
      if (const double s = Strength(rate); s > strength) {
        strength = s;
        best = rate;
      }
    const double below = Strength(best - step), above = Strength(best + step);
    const double bend = below - 2.0 * strength + above;
    m_rate = bend < 0.0 ? best + 0.5 * step * (below - above) / bend : best;
    m_known = true;
  }
  // The length of a refresh in seconds, 0 = not known yet.
  double Interval() const { return m_known ? 1.0 / m_rate : 0.0; }

private:
  double Strength(double rate) const {
    double x = 0.0, y = 0.0;
    for (double time : m_times) {
      const double angle = 6.283185307179586 * rate * (time - m_times.back());
      x += std::cos(angle);
      y += std::sin(angle);
    }
    return std::sqrt(x * x + y * y);
  }

  std::deque<double> m_times;
  double m_rate = 60.0;
  double m_nextAt = 0.0;
  bool m_known = false;
};

// Tells whether the console sends a picture, from the time between frames. Without one,
// cards send nothing or a few frames per second, far fewer than any video has.
class SignalWatch {
public:
  static constexpr double kSilence = 0.25; // as long as this without a frame is no signal
  void Reset() { *this = SignalWatch(); }
  // `gap` is the time since the last frame. Returns whether there is no signal.
  bool Add(double gap) {
    const bool slow = gap > 0.1; // or some lost frames, if it is only one gap
    if (gap >= kSilence || (slow && m_slow))
      m_gone = true;
    m_slow = slow;
    m_steady = slow ? 0 : m_steady + 1;
    if (m_steady >= 10)
      m_gone = false;
    return m_gone;
  }
  bool Gone() const { return m_gone; }

private:
  bool m_gone = false;
  bool m_slow = false;
  int m_steady = 0; // frames in a row that came as fast as video
};

// Video comes at one of a few rates, which are closer to the truth than a measurement
// that is nearly there. Anything else stays as measured.
inline double VideoInterval(double measured) {
  for (double rate : {24000.0 / 1001, 24.0, 25.0, 30000.0 / 1001, 30.0, 50.0, 60000.0 / 1001, 60.0})
    if (std::abs(measured * rate - 1.0) < 0.0005)
      return 1.0 / rate;
  return measured;
}

// How much later than usual frames may come and still be shown in time. More means
// more delay, so it follows only lateness that keeps coming back, slowly enough to be
// invisible itself, and goes back down when that is over.
class LateAllowance {
public:
  void Reset() { *this = LateAllowance(); }
  double Update(double late) {
    m_recent.push_back(late);
    if (m_recent.size() > 240)
      m_recent.pop_front();
    if (m_recent.size() >= 24) {
      std::vector<double> sorted(m_recent.begin(), m_recent.end());
      std::nth_element(sorted.begin(), sorted.begin() + 2, sorted.end(), std::greater<>());
      const double needed = std::clamp(sorted[2], 0.001, 0.008);
      if (needed > m_allowed)
        m_allowed += 0.0001;
      else if (needed < m_allowed - 0.001)
        m_allowed -= 0.00002;
    }
    return m_allowed;
  }

private:
  std::deque<double> m_recent;
  double m_allowed = 0.002;
};

// Where a frame is due so close to a refresh that it could go either way, the usual
// number of refreshes decides. A frame may come forward by the first and stay back by
// the second. The first is delay for every frame, so it is the shorter one.
inline double EarlyMargin(double refresh) { return std::min(0.002, 0.15 * refresh); }
inline double LateMargin(double refresh) { return std::min(0.004, 0.25 * refresh); }

// How many waiting frames to take off the queue at this refresh. The last of them is
// shown. `dueAt(i)` is when waiting frame i should be shown, `held` for how many
// refreshes the current one has been.
template <typename DueAt>
size_t FramesToTake(size_t waiting, DueAt dueAt, double now, int held, double interval,
                    double refresh) {
  if (waiting == 0)
    return 0;
  const double late = LateMargin(refresh);
  const bool enough = held >= std::lround(interval / refresh);
  if (dueAt(0) > now + (enough ? EarlyMargin(refresh) : -late))
    return 0;
  size_t take = 1;
  while (take < waiting && dueAt(take) <= now - late)
    ++take;
  return take;
}

// Where the refresh rate is no multiple of the frame rate, some pictures have to stay
// for one refresh longer than others. Instead, the refresh in which a picture ends can
// show a mix of it and the next one, so that both get exactly their time.
class BlendDecision {
public:
  void Reset() { *this = BlendDecision(); }
  // Call once per refresh with the lengths that RateMeter found. Every change is a
  // small stutter itself, so it takes 15 seconds that all say the same.
  bool Update(double interval, double refresh) {
    const double ratio = interval / refresh;
    // Refreshes too many or too few per second.
    const double corrections = std::abs(ratio - std::round(ratio)) / interval;
    // Near one refresh per picture, every refresh would be a mix, which looks worse
    // than one correction now and then.
    const bool wanted = ratio > 1.9 && corrections > 1.0 / 60.0;
    m_against = wanted == m_blend ? 0.0 : m_against + refresh;
    if (!m_decided || m_against > 15.0) {
      m_blend = wanted;
      m_against = 0.0;
    }
    m_decided = true;
    return m_blend;
  }

private:
  bool m_decided = false;
  bool m_blend = false;
  double m_against = 0.0;
};

// How much time before its refresh a frame has to be drawn. As little as this PC can keep
// up with, because all of it is delay. Each step is taken when refreshes keep being missed.
class DrawAhead {
public:
  // `queue`: how many refreshes ahead to begin with.
  // `tryLate`: whether drawing in the second half of the refresh is worth a try.
  void Reset(int queue = 1, bool tryLate = true) {
    *this = DrawAhead();
    m_queue = queue;
    m_late = tryLate;
  }
  // What was missed until then says nothing, such as while the display switches.
  void Settle(double until) {
    m_settled = until;
    m_misses.clear();
  }
  // Call for every refresh with the number of them since the last call.
  void Note(int steps, double now) {
    if (steps < 2 || now < m_settled)
      return;
    m_misses.push_back(now);
    while (now - m_misses.front() > 10.0)
      m_misses.pop_front();
    if (Late(now)) {
      if (m_misses.size() < 2)
        return;
      m_late = false; // trying again would only miss some more
      m_lateFailed = true;
    } else {
      // One moment in which the PC was busy is not worth the delay, however many it cost.
      if (m_misses.size() < 3 || now - m_misses.front() < 1.0 || m_queue == 2)
        return;
      m_queue = 2;
    }
    m_misses.clear();
  }
  // Whether a frame can be drawn in the second half of the refresh before its own.
  bool Late(double now) const { return m_queue == 1 && m_late && now >= m_settled; }
  bool LateFailed() const { return m_lateFailed; }
  // How many refreshes ahead frames are drawn: 2 lets a slow one take longer than a refresh.
  int Queue() const { return m_queue; }

private:
  std::deque<double> m_misses;
  double m_settled = 0.0;
  bool m_late = true;
  bool m_lateFailed = false;
  int m_queue = 1;
};
