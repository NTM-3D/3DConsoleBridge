#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <windows.h>

// Asks a card running open-ms213x firmware what the console is sending, through
// its read-only HID status report. Cards with stock firmware don't answer, and
// then Get() stays false.
class SignalMonitor {
public:
  ~SignalMonitor() { Stop(); }

  // `captureLink` is the Windows path of the card that is being captured.
  void Start(const std::wstring &captureLink);
  void Stop();

  // Size of the HDMI input. False when unknown or when there is no signal.
  bool Get(UINT &width, UINT &height) const;
  // The same once it has stayed for a while. Right after a change the card measures wrong.
  bool GetSettled(UINT &width, UINT &height) const {
    return Get(width, height) && GetTickCount64() - m_changed > 2500;
  }
  // Frames per second of the input by the card's own clock, 0 = not known.
  double Fps() const { return m_fps; }
  // Whether the card stores 1080p frame packing in fewer lines and stretches it back, which
  // makes it slightly too high. False when unknown.
  bool Stretches() const { return m_stretches; }
  // Whether the card answers, so that Get() is false only without a signal.
  bool Answers() const { return m_answers; }
  // Whether the card keeps the shape of the input and adds black borders when it
  // is captured in another size, instead of stretching it.
  bool KeepsShape() const { return m_keepsShape; }
  // Writes to the log how often the card has lost step with the console so far.
  void LogSyncJumps() { m_wantJumps = true; }
  // Milliseconds since the card was asked last, which takes time on the USB cable.
  UINT64 SinceAsked() const { return GetTickCount64() - m_asked; }

private:
  void Run();

  std::thread m_thread;
  std::wstring m_captureLink;
  HANDLE m_stopEvent = nullptr;
  std::atomic<uint32_t> m_size{0}; // width << 16 | height
  std::atomic<double> m_fps{0.0};
  std::atomic<UINT64> m_changed{0}; // when the size changed
  std::atomic<bool> m_answers{false};
  std::atomic<bool> m_keepsShape{false};
  std::atomic<bool> m_stretches{false};
  std::atomic<bool> m_wantJumps{false};
  std::atomic<UINT64> m_asked{0};
};
