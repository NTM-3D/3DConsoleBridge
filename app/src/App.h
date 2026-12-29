#pragma once

#include "Capture.h"
#include "Renderer.h"
#include "SignalMonitor.h"
#include "Sound.h"
#include "StereoDetector.h"
#include "VBlankTimer.h"
#include <memory>
#include <string>
#include <vector>
#include <windows.h>

struct ImFont;
struct ImGuiContext;

struct DisplayInfo {
  std::wstring device; // \\.\DISPLAY1, which Windows gives to another display at times
  std::wstring id;     // the monitor and the port it is on
  std::string name;    // "XREAL One, 3840 x 1080"
  RECT rect = {};
  bool primary = false;
};

// A display resolution and refresh rate. All zero = leave the display as it is.
struct ScreenMode {
  UINT width = 0, height = 0;
  UINT milliHz = 0; // 23976 and 24000 are different modes
  bool operator==(const ScreenMode &o) const {
    return width == o.width && height == o.height && milliHz == o.milliHz;
  }
};

class App {
public:
  App();
  ~App();

  bool Initialize(HINSTANCE hInstance, int nCmdShow);
  int Run();

private:
  static LRESULT CALLBACK SettingsWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
  static LRESULT CALLBACK OutputWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
  bool HandleKey(WPARAM key);

  void InitializeImGui();
  void ApplyStyle();
  void RefreshDeviceList();
  void RefreshFormatList();
  void RefreshDisplayList();
  void RefreshScreenModes();
  bool FindOwnDisplay();
  std::string FormatText() const;
  void LoadSettings();
  void SaveSettings();

  void Start();
  void Stop();
  bool OpenStream(const CaptureFormat &format);
  void RecoverStream();
  bool OpenOutput(std::wstring &error);
  void CloseOutput();
  void RestartOutput();
  void StopWithMessage(const std::wstring &message);
  void ApplyScreenMode();
  void SetScreenMode(const ScreenMode &mode);
  void ShowCover();
  void HideCover();
  void CreateLogo();
  void CheckPacing(const FramePtr &next);

  // The format to open: the one picked by hand, or in automatic mode the one
  // that fits what the console is sending.
  const CaptureFormat *WantedFormat() const;
  void FollowInputSize();
  void UpdateDetection();
  void SetSourceRect(RenderSettings &settings) const;
  void CheckBandEdge(const RenderSettings &settings);
  double NextRefresh();
  double RefreshLength() const;
  void NoteRefreshRate();
  void LogCounters();
  void UpdatePointer();
  // What the display really ran at when `mode` was asked for, if that was another rate.
  UINT OtherRate(const ScreenMode &mode) const;
  StereoLayout CurrentLayout() const;

  void RenderSettingsWindow();
  void RenderSettingsUI();
  void RenderHeader();
  void RenderStatus();
  void RenderOverlay();
  void RenderOutput();

  HINSTANCE m_hInstance = nullptr;
  HWND m_hwndSettings = nullptr;
  HWND m_hwndOutput = nullptr;
  HWND m_hwndCover = nullptr; // hides the desktop while the output window is replaced
  RECT m_outputRect = {};
  bool m_running = false;
  bool m_active = false;

  std::unique_ptr<Renderer> m_renderer;
  std::unique_ptr<Capture> m_capture;
  SignalMonitor m_signal;
  Sound m_sound;

  ImGuiContext *m_settingsContext = nullptr;
  ImGuiContext *m_overlayContext = nullptr;
  ImFont *m_boldFont = nullptr;
  ComPtr<ID3D11ShaderResourceView> m_logo;
  ComPtr<ID3D11RenderTargetView> m_overlayRTV;
  ComPtr<ID3D11ShaderResourceView> m_overlaySRV;

  // Choices in the settings window
  std::vector<CaptureDeviceInfo> m_devices;
  std::vector<CaptureFormat> m_formats;
  std::vector<DisplayInfo> m_displays;
  int m_deviceIdx = -1; // -1 = no capture card found
  int m_formatIdx = -1; // -1 = automatic
  int m_displayIdx = 0;
  double m_displaysChangedSec = 0.0; // when Windows said so, 0 = the list is up to date
  int m_edgeChoice = 0;  // see kEdgeChoices
  int m_eyeShape = 0;    // EyeShape
  int m_blendChoice = 0; // see kBlendChoices
  int m_inputChoice = 0; // 0 = detect, otherwise see kInputChoices
  OutputMode m_outputMode = OutputMode::SideBySide;
  bool m_swapEyes = false;
  std::vector<ScreenMode> m_screenModes; // what m_screenModesDevice offers
  std::wstring m_screenModesDevice;
  ScreenMode m_chosenMode[2]; // for 1080p 3D and 720p 3D
  struct MeasuredMode {
    ScreenMode mode;
    UINT milliHz;
  };
  std::vector<MeasuredMode> m_measured; // on m_measuredDevice
  std::wstring m_measuredDevice;
  bool m_playSound = true;
  int m_soundOffset = 0; // see kSoundOffsets
  int m_popOut = 0;      // see kPopOuts
  bool m_showAdvanced = false;
  float m_scale = 1.0f; // of the settings window, 1 = 96 dpi
  int m_settingsHeight = 0;
  bool m_showOverlay = false;

  // 3D detection
  StereoDetector m_detector;
  StereoLayout m_detected = StereoLayout::Mono;
  StereoLayout m_last3D = StereoLayout::FramePacking;
  bool m_override = false; // key 1: show the opposite of what was decided
  double m_lastAnalysisSec = 0.0;

  // Lines that are mixed with the blank band, above and below it
  UINT m_edgeFirst[2] = {}; // the last line above it and the first below, as read
  int m_edgeSeen[2] = {-1, -1};
  int m_edgeTimes = 0; // how often in a row that was seen
  int m_edgeTrim[2] = {};
  double m_lastEdgeSec = 0.0;

  // Running state
  std::wstring m_outputDevice; // \\.\DISPLAY1
  ScreenMode m_activeMode;     // what was asked of m_activeModeDevice
  std::wstring m_activeModeDevice;
  std::string m_outputVersion; // of the runtime that draws the output, if there is one
  CaptureFormat m_openFormat;
  FramePtr m_frame;
  std::vector<DWORD> m_unusable; // native indices of formats that never gave a frame
  int m_attempts = 0;            // opens since the last frame
  double m_openedSec = 0.0;
  double m_retrySec = 0.0;       // when to open again, 0 = not waiting
  HRESULT m_lastError = S_OK;
  UINT m_lastInputHeight = 0;
  double m_inputHeightSinceSec = 0.0;
  double m_lastSettingsDrawSec = 0.0;

  // Statistics
  SteadyClock m_refresh;
  VBlankTimer m_vblank;
  RefreshMeter m_refreshRate; // the same from the pictures shown, if m_vblank can't tell
  HANDLE m_timer = nullptr; // wakes up on the tenth of a millisecond, null = Windows has none
  DrawAhead m_drawAhead;
  int m_queue = 1; // what the output was told, see DrawAhead
  BlendDecision m_blendDecision;
  bool m_blend = false;
  int m_held = 0;            // refreshes that m_frame has been on screen
  float m_onScreen = 0.0f;   // the same, less what blending gave to its neighbours
  float m_nextShare = 0.0f;  // of this refresh that shows the picture after it
  float m_nextOnScreen = 0.0f;
  int m_missedInHold = 0;    // of those, the ones that this program was too late for
  double m_steadySinceSec = 0.0; // pacing counts from shortly after the last change
  UINT32 m_missedRefreshes = 0;
  UINT32 m_uneven = 0;
  int m_overlayChars = 0;   // width of the overlay
  double m_latencyMs = 0.0; // from the card to the screen
  UINT32 m_loggedCounters[4] = {};
  double m_settledSec = 0.0; // skipped pictures count from then on
  UINT32 m_skipped = 0;
  UINT32 m_lastSkipped = 0;

  // The mouse pointer over the picture
  POINT m_pointer = {};
  double m_pointerMovedSec = 0.0;
  bool m_pointerShown = false;
};
