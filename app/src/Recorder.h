#pragma once

#include "RecordFile.h"
#include "StereoDetector.h"

#include <atomic>
#include <cstdint>
#include <d3d11.h>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <windows.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

// Saved as numbers, so new ones go to the end.
enum class RecordFormat { FullSideBySide, HalfSideBySide, FullTopAndBottom, HalfTopAndBottom, Count };

struct RecordOptions {
  RecordFormat format = RecordFormat::FullSideBySide;
  bool hevc = true;
  bool oneFile = false; // otherwise a new one each time the console changes its signal
  bool only3D = false;
};

// What the captured frame holds, see RenderSettings.
struct RecordView {
  StereoLayout layout = StereoLayout::Mono;
  bool swapEyes = false;
  float trimAbove = 0.0f, trimBelow = 0.0f, lowerShift = 0.0f;
  bool bt601 = false;
  float source[4] = {};  // x, y, width, height
  double interval = 0.0; // seconds per frame
  bool present = false;  // whether the console sends anything
};

// Records what the capture card sends to MP4 files, next to playing it. Playing never waits for
// it: the thread that gets a frame from the card only orders a copy of it from the graphics
// card. All else happens on a thread and a D3D11 device of its own, both with low priority. If
// they can't keep up, frames are missing in the recording.
class Recorder {
public:
  ~Recorder();

  // `device` is the one that the captured frames are on. False while the last recording is
  // still being saved.
  bool Start(ID3D11Device *device, const RecordOptions &options);
  void Stop(); // doesn't wait until everything is saved
  bool Recording() const { return m_recording; }
  bool Saving() const { return !m_recording && !m_done; }

  void SetView(const RecordView &view);
  // Called on the threads that get frames and sound from the card, and quick when not recording.
  // `steps` = 1 + the frames that the card lost before this one, `arrival` in seconds.
  void OnFrame(ID3D11Texture2D *texture, UINT subresource, UINT width, UINT height, double arrival,
               int steps);
  void OnSound(const float *samples, size_t frames, double firstAt); // null = silence

  struct Status {
    int part = 1;         // number of the current file
    double seconds = 0.0; // of video in it
    uint32_t lost = 0;    // frames of it that this PC was too slow for
    bool waiting = false; // for a steady signal, or for 3D
    std::string text;     // a problem, or something to know
  };
  Status GetStatus() const;

private:
  struct Slot { // one texture that both devices can use
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<IDXGIKeyedMutex> mutex; // 0 = free or being filled, 1 = to be recorded
    HANDLE handle = nullptr;
    ComPtr<ID3D11ShaderResourceView> view; // of the recorder's device
    ComPtr<IDXGIKeyedMutex> viewMutex;
    UINT width = 0, height = 0;
    bool used = false;
  };
  struct Frame {
    std::shared_ptr<Slot> slot;
    RecordView view;
    double arrival = 0.0;
    int64_t number = 0;
    int run = 0;
  };
  struct SoundPart {
    std::vector<float> samples;
    double firstAt = 0.0;
  };
  struct Worker; // what lives on the recorder's thread

  std::shared_ptr<Slot> FreeSlot(ID3D11Texture2D *texture, UINT width, UINT height);
  void Run(RecordOptions options);
  void SetText(const std::string &text);

  // More than an encoder should ever fall behind.
  static constexpr size_t kSlots = 16;

  std::thread m_thread;
  HANDLE m_wake = nullptr;
  std::atomic<bool> m_recording{false};
  std::atomic<bool> m_done{true};
  std::atomic<bool> m_opening{false}; // a file and its encoder. No frames are taken meanwhile
  std::atomic<int> m_part{1};
  std::atomic<double> m_seconds{0.0};
  std::atomic<double> m_takenSec{0.0}; // when the last frame was taken
  std::atomic<uint32_t> m_lost{0};

  mutable std::mutex m_lock;
  ComPtr<ID3D11Device> m_device;
  ComPtr<ID3D11DeviceContext> m_context;
  RecordGate m_gate;
  RecordView m_view;
  double m_viewSec = 0.0; // when it was set
  bool m_only3D = false;
  std::vector<std::shared_ptr<Slot>> m_slots;
  std::vector<Frame> m_frames;
  std::vector<SoundPart> m_sound;
  int64_t m_number = 0;
  double m_presentSec = 0.0; // when the console last sent something
  // What recording cost the thread that gets the frames
  double m_copyMostMs = 0.0, m_copyAllMs = 0.0;
  uint32_t m_copies = 0;
  mutable std::mutex m_textLock;
  std::string m_text;
};
