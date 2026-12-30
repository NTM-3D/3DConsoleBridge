#pragma once

#include <cstdint>
#include <dxgi.h>
#include <functional>
#include <mfidl.h>
#include <mftransform.h>
#include <string>
#include <windows.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

// H.265 or H.264 through Windows' Media Foundation, on the graphics card's own encoder where
// there is one. Everything runs on the thread that calls it.
class VideoEncoder {
public:
  struct Format {
    unsigned width = 0, height = 0;
    double interval = 0.0; // seconds per frame
    bool hevc = true;
    unsigned bitsPerSecond = 0;
  };
  using Output = std::function<void(const uint8_t *data, size_t size, size_t frame)>;
  // How the frames get to the encoder, best first. Not every driver takes textures.
  enum class Way { Textures, Memory, Processor };

  VideoEncoder();
  ~VideoEncoder();

  // Takes H.264 if the graphics card has no H.265, see Hevc(). Leaves out the ways before `first`.
  bool Open(Format format, IMFDXGIDeviceManager *manager, const DXGI_ADAPTER_DESC &card,
            Way first, Output output);
  bool Hevc() const { return m_format.hevc; }
  Way Uses() const { return m_way; }
  UINT BindFlags() const; // that the encoder wants for its textures
  const std::string &Name() const { return m_name; }

  // Frames are numbered from 0 and may leave gaps. Waits until the encoder can take it.
  bool Encode(IMFSample *sample, size_t frame);
  // Hands over what is finished. Call it often. False = it failed.
  bool Collect();
  // Until the encoder has something to say, or the time is over.
  void Wait(DWORD milliseconds);
  // Gets the last frames out and closes it.
  bool Finish();

  // Since the last call: how long Encode() had to wait for the encoder, in milliseconds.
  double TakeWaited();

private:
  class Events;

  bool Try(IMFActivate *activate, Way way, IMFDXGIDeviceManager *manager);
  bool Configure(bool withColors);
  bool TakeOutput();
  void Close();

  Format m_format;
  Output m_output;
  std::string m_name;
  Way m_way = Way::Processor;
  ComPtr<IMFActivate> m_activate;
  ComPtr<IMFTransform> m_transform;
  ComPtr<Events> m_events;
  DWORD m_in = 0, m_out = 0;
  LONGLONG m_duration = 0; // of a frame, in units of 100 ns
  int m_wanted = 0;        // frames that the encoder has asked for
  bool m_drained = false;
  double m_waitedMs = 0.0;
};

// AAC, stereo, 48 kHz.
class SoundEncoder {
public:
  static constexpr uint32_t kRate = 48000;
  static constexpr uint32_t kPriming = 1024; // samples that come out before the first real one
  using Output = std::function<void(const uint8_t *data, size_t size)>;

  bool Open(Output output);
  bool Encode(const float *samples, size_t frames);
  bool Finish();

private:
  bool TakeOutput();

  Output m_output;
  ComPtr<IMFTransform> m_transform;
  uint64_t m_frames = 0;
};
