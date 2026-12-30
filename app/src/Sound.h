#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <windows.h>

// Plays the sound of the capture card on the default speakers, in time with the picture.
// Follows Windows when another speaker becomes the default one.
class Sound {
public:
  ~Sound() { Stop(); }

  // `captureLink` is the Windows path of the card that is being captured.
  void Start(const std::wstring &captureLink);
  void Stop();
  bool Running() const { return m_thread.joinable(); }

  // Called on another thread with all sound of the card, null = silence, and the time of its
  // first sample. Set it before the first start.
  std::function<void(const float *samples, size_t frames, double firstAt)> onSound;

  // How long after the card captured it the sound should be heard. 0 = silence.
  void SetDelay(double seconds) { m_wantedDelay = seconds; }
  // Checks soon whether the delay can be shorter, for when everything runs steadily.
  void Settle() { m_settle = true; }
  // Opens everything again. After a display changes its mode, a speaker inside it can stay
  // silent although Windows reports no error.
  void Reopen() { m_reopen = true; }
  double Delay() const { return m_delay; } // as measured, 0 = nothing is playing
  std::string Problem() const;             // why there is no sound, empty = all is well

private:
  void Run();
  void Play(HANDLE captureReady, HANDLE renderReady);
  void SetProblem(const std::string &text);

  std::thread m_thread;
  std::wstring m_captureLink;
  HANDLE m_stopEvent = nullptr;
  std::atomic<double> m_wantedDelay{0.0};
  std::atomic<double> m_delay{0.0};
  std::atomic<bool> m_settle{false};
  std::atomic<bool> m_reopen{false};
  double m_patienceSec = 2.0; // without anything from the card, until it is opened again
  double m_silentSec = 5.0;   // the same for pure silence, as long as nothing was heard yet
  bool m_heard = false;       // anything but silence since Start()
  mutable std::mutex m_lock;
  std::string m_problem;
};
