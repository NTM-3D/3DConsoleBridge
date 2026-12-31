#pragma once

#include "Pacing.h"

#include <atomic>
#include <cstdint>
#include <d3d11.h>
#include <deque>
#include <functional>
#include <memory>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mutex>
#include <string>
#include <vector>
#include <windows.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

struct CaptureDeviceInfo {
  std::wstring name;
  std::wstring symbolicLink;
};

struct CaptureFormat {
  DWORD nativeIndex = 0; // Media Foundation's index, not the position in our list
  UINT32 width = 0;
  UINT32 height = 0;
  UINT32 fpsNumerator = 0;
  UINT32 fpsDenominator = 1;
  bool compressed = false;
  std::string name; // "1920x1080 @ 60.00 YUY2"
};

struct CapturedFrame {
  ComPtr<ID3D11Texture2D> texture;
  ComPtr<ID3D11ShaderResourceView> srv;
  UINT width = 0;
  UINT height = 0;
  double arrivalSec = 0.0; // QueryPerformanceCounter time
  double dueSec = 0.0;     // when to show it, see Pacing.h
  double lateSec = 0.0;    // how much later than usual it came
  UINT missingBefore = 0;  // frames the card lost just before this one
};
using FramePtr = std::shared_ptr<CapturedFrame>;

class CaptureCallback; // IMFSourceReaderCallback implementation

class Capture {
public:
  Capture();
  ~Capture();

  bool Initialize(ComPtr<ID3D11Device> device);

  std::vector<CaptureDeviceInfo> EnumerateDevices();
  std::vector<CaptureFormat> GetSupportedFormats(const std::wstring &symbolicLink);

  bool StartDevice(const std::wstring &symbolicLink, const CaptureFormat &format);
  void StopDevice();

  // The frame to show from now on, or null to keep the current one, which has been
  // on screen for `held` refreshes. Call once per display refresh.
  FramePtr NextFrame(double now, int held, double refresh);
  // The same when pictures are blended. `next` is the picture that starts during this
  // refresh, if any, and `share` how much of the refresh belongs to it.
  FramePtr NextFrameBlended(double now, double refresh, FramePtr &next, float &share);
  double FrameInterval(); // of the source, measured, in seconds
  bool RateKnown();       // whether that was measured for long enough to rely on
  double LastArrival() const { return m_lastArrivalSec; }
  double MeasuredFps();
  // What the console sends, also when frames were lost. 0 = not measured for `seconds` yet.
  double SourceFps(double seconds);   // frames that really arrived, over the last seconds, 0 = not known yet
  // What was found out about that, which counts instead of the measurement from then on.
  void SetSourceFps(double fps);
  bool NoSignal();        // no frames, or only the few that cards send without a console
  void SetInputGone(bool gone) { m_inputGone = gone; } // what the card itself says

  // Called on another thread with every frame that arrives, and how many the card lost before
  // it plus one. Set it before the first start.
  std::function<void(ID3D11Texture2D *texture, UINT subresource, UINT width, UINT height,
                     double arrival, int steps)> onFrame;

  // An error code once Windows reported that the stream broke, otherwise S_OK.
  HRESULT Error() const { return m_error; }
  // False when the last StartDevice() failed because the card is gone or not free.
  bool DeviceOpened() const { return m_deviceOpened; }

  UINT32 ReceivedCount() const { return m_received; }
  UINT32 MissingFromCardCount() const { return m_missingFromCard; } // gaps in the card's timestamps
  UINT32 SkippedCount() const { return m_skipped; }                 // arrived, but never shown

private:
  friend class CaptureCallback;
  void OnFailure(HRESULT error, DWORD flags);
  void OnSample(IMFSample *sample, LONGLONG timestamp);
  int CountSteps(LONGLONG timestamp);
  FramePtr UnusedFrame(D3D11_TEXTURE2D_DESC desc);
  void RequestSample();

  // One frame on screen, four waiting, one being written.
  static constexpr size_t kPoolSize = 6;
  static constexpr size_t kMaxQueued = 4;

  ComPtr<ID3D11Device> m_device;
  ComPtr<ID3D11DeviceContext> m_context;
  ComPtr<IMFDXGIDeviceManager> m_dxgiManager;
  ComPtr<IMFMediaSource> m_source;
  ComPtr<IMFSourceReader> m_sourceReader;
  ComPtr<CaptureCallback> m_callback; // one per opened stream

  std::mutex m_lock;
  std::vector<FramePtr> m_pool;
  std::deque<FramePtr> m_queue;
  UINT m_width = 0;
  UINT m_height = 0;
  LONGLONG m_lastTimestamp = 0;
  SteadyClock m_stamps; // the card's timestamps
  SteadyClock m_clock;  // the arrival of the frames
  struct Gap { double seconds; int missing; };
  std::deque<Gap> m_gaps; // between the last few timestamps
  LateAllowance m_allowance;
  SignalWatch m_watch;
  bool m_wasGone = false;
  std::atomic<bool> m_inputGone{false};
  double m_formatInterval = 1.0 / 60.0; // what the opened format promises
  RateMeter m_rate{30.0};          // of the source, with the lost frames counted
  RateMeter m_arrivals{30.0};      // of the frames that arrived

  std::atomic<HRESULT> m_error{S_OK};
  bool m_deviceOpened = false;
  std::atomic<UINT32> m_received{0};
  std::atomic<UINT32> m_missingFromCard{0};
  std::atomic<UINT32> m_skipped{0};
  double m_qpcFrequency = 1.0;
  std::atomic<double> m_lastArrivalSec{0.0};
  double m_openedSec = 0.0;
  double m_sourceFps = 0.0; // see SetSourceFps, 0 = not known
  double m_firstSec = 0.0; // when the first frame came, or the signal came back
};
