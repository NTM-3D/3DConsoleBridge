#pragma once

#include <atomic>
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

  // How long after the card captured it the sound should be heard. 0 = silence.
  void SetDelay(double seconds) { m_wantedDelay = seconds; }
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
  mutable std::mutex m_lock;
  std::string m_problem;
};
