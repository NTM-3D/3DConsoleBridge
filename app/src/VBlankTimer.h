#pragma once

#include <atomic>
#include <string>
#include <thread>
#include <windows.h>

// Measures what a display really refreshes at, by timing its vertical blanks. Windows
// only reports the rate that it was asked for, and timing the pictures of this program
// goes wrong when the PC is too slow for them.
class VBlankTimer {
public:
  ~VBlankTimer() { Stop(); }

  // `display` is its Windows name, \\.\DISPLAY1.
  void Start(const std::wstring &display);
  void Stop();

  // The length of a refresh in seconds, 0 = not known (yet).
  double Interval() const { return m_interval; }
  // Whether this display can't be measured in this way.
  bool Failed() const { return m_failed; }

private:
  void Run(const std::wstring &display);

  std::thread m_thread;
  std::atomic<bool> m_stop{false};
  std::atomic<bool> m_failed{false};
  std::atomic<double> m_interval{0.0};
};
