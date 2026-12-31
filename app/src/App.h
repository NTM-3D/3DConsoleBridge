#pragma once

#include "ScreenMode.h"
#include "Capture.h"
#include "Recorder.h"
#include "Renderer.h"
#include "SignalMonitor.h"
#include "Sound.h"
#include "StereoDetector.h"
#include "VBlankTimer.h"
#include <memory>
#include <set>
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
  void ConnectImGui();
  bool OnCardOfDisplay() const;
  void UseCardOfDisplay();
  void ApplyStyle();
  void RefreshDeviceList();
  void RefreshFormatList();
  void RefreshDisplayList();
  void RefreshScreenModes();
  void FollowDisplayChange();
  void FindDisplay(const std::wstring &wanted);
  bool FindOwnDisplay();
  void PickOwnDisplay();
  std::wstring OutputDevice() const;
  bool Installed(OutputMode mode) const;
  std::string ResolutionText() const;
  std::string FormatText() const;
  void LoadSettings();
  void LoadDisplaySettings();
  void LoadDisplayModes();
  void SaveSettings();

  void ResetDrawAhead();
  void Start();
  void Stop();
  void ToggleRecording();
  void FollowSoundSwitch();
  std::string RecordingText() const;
  bool OpenStream(const CaptureFormat &format);
  bool WaitingForCard() const;
  bool CardAway() const;
  void RecoverStream();
  bool OpenOutput(std::wstring &error);
  void CloseOutput();
  void RestartOutput();
  void StopWithMessage(const std::wstring &message);
  void SuggestModes();
  void MatchFrameRate();
  bool Matching() const;
  int InputKind() const;
  bool InputChanging() const;
  std::string OverlayMessage() const;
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
  ScreenMode ModeFor(int i) const;
  bool Offered(const ScreenMode &mode) const;
  StereoLayout CurrentLayout() const;

  void RenderSettingsWindow();
  int RenderSettingsUI();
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
  bool m_start = false; // as soon as the settings window is drawn

  std::unique_ptr<Renderer> m_renderer;
  std::unique_ptr<Capture> m_capture;
  SignalMonitor m_signal;
  Sound m_sound;
  Recorder m_recorder;

  ImGuiContext *m_settingsContext = nullptr;
  ImGuiContext *m_overlayContext = nullptr;
  ImFont *m_boldFont = nullptr;
  ComPtr<ID3D11ShaderResourceView> m_logo;
  ComPtr<ID3D11RenderTargetView> m_overlayRTV;
  ComPtr<ID3D11ShaderResourceView> m_overlaySRV;

  // Choices in the settings window
  std::vector<CaptureDeviceInfo> m_devices;
  std::vector<CaptureFormat> m_formats;
  int m_usb = 0;                   // which USB the card runs at, see UsbGeneration
  double m_devicesChangedSec = 0.0; // something was plugged in or out
  std::vector<DisplayInfo> m_displays;
  int m_deviceIdx = -1; // -1 = no capture card found
  int m_formatIdx = -1; // -1 = automatic
  int m_displayIdx = 0;
  std::wstring m_displayId; // the one picked by hand, also while it is away
  double m_reopenSoundSec = 0.0;     // after a display changed, 0 = no need
  double m_modeSetSec = 0.0;         // when this program last changed a display's mode
  double m_displaysChangedSec = 0.0; // when Windows said so, 0 = the list is up to date
  int m_edgeChoice = 0;  // see kEdgeChoices
  int m_blendChoice = 0; // see kBlendChoices
  int m_inputChoice = 0; // 0 = detect, otherwise see kInputChoices
  OutputMode m_outputMode = OutputMode::SideBySide;
  bool m_leiaInstalled = false, m_xrInstalled = false;
  bool m_swapEyes = false;
  std::vector<ScreenMode> m_screenModes; // what m_screenModesDevice offers
  std::wstring m_screenModesDevice;
  ScreenMode m_suggestedSize; // milliHz isn't used
  ScreenMode m_desktopMode;   // what the display runs at by itself, milliHz 0 = not known
  // For 1080p 3D and 720p 3D. All 0 = "Auto match", kDesktopMode = no change.
  // For 1080p 3D, 720p 3D and 2D, see InputKind.
  ScreenMode m_chosenMode[3];
  ScreenMode m_suggestedMode[3];
  bool m_suggestedIsDesktop[3] = {}; // the display runs like that already
  double m_matchFps[3] = {24000.0 / 1001, 60000.0 / 1001, 60000.0 / 1001}; // what the console sends, so far
  bool m_rateMatched = false;        // known since the card was opened
  double m_cardFps = 0.0;            // what the card said then, 0 = nothing
  double m_matchFromSec = 0.0;       // when the search for it began
  struct MeasuredMode {
    ScreenMode mode;
    UINT milliHz;
  };
  std::vector<MeasuredMode> m_measured; // on m_measuredDevice
  std::wstring m_measuredDevice;
  bool m_playSound = true;
  bool m_debugLog = false;
  bool m_canSave = true; // whether the program can write to its folder
  int m_soundOffset = 0; // see kSoundOffsets
  int m_popOut = 1;      // see kPopOuts
  bool m_showAdvanced = false;
  RecordOptions m_record;
  bool m_showRecording = false;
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
  int m_edgeSeen[2] = {-1, -1};
  int m_edgeTimes = 0; // how often in a row that was seen
  int m_edgeTrim[2] = {};
  int m_firstLook = 0; // at the band since the card was opened: 2 = to do, 1 = being read, 0 = done
  double m_firstLookEndSec = 0.0; // until when a band without colour is looked at again
  double m_lastEdgeSec = 0.0;

  // Running state
  bool m_lookForDisplay = true; // the one of LeiaSR or DisplayXR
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
  bool m_cardGone = false;       // unplugged, as far as Windows knows
  double m_troubleSec = 0.0;     // since when it only gives errors, 0 = it doesn't
  double m_silentSinceSec = 0.0; // when the console last sent nothing
  UINT m_lastInputHeight = 0;
  double m_inputHeightSinceSec = 0.0;
  double m_lastSettingsDrawSec = 0.0;

  // Statistics
  SteadyClock m_refresh;
  VBlankTimer m_vblank;
  RefreshMeter m_refreshRate; // the same from the pictures shown, if m_vblank can't tell
  HANDLE m_timer = nullptr; // wakes up on the tenth of a millisecond, null = Windows has none
  DrawAhead m_drawAhead;
  // Displays on which something had to be changed to end the misses, until the program closes.
  std::set<std::wstring> m_noLateDrawing, m_needsTwoAhead;
  int m_queue = 1; // what the output was told, see DrawAhead
  BlendDecision m_blendDecision;
  bool m_blend = false;
  int m_held = 0;            // refreshes that m_frame has been on screen
  float m_onScreen = 0.0f;   // the same, less what blending gave to its neighbours
  float m_nextShare = 0.0f;  // of this refresh that shows the picture after it
  float m_nextOnScreen = 0.0f;
  int m_missedInHold = 0;    // of those, the ones that this program was too late for
  double m_refreshSec = 0.0, m_drawnSec = 0.0; // when the last refresh was seen, and drawn
  double m_soundSettledSec = 0.0;
  HANDLE m_priority = nullptr;
  double m_steadySinceSec = 0.0; // pacing counts from shortly after the last change
  UINT32 m_missedRefreshes = 0;
  UINT32 m_uneven = 0;
  int m_overlayChars = 0;   // width of the overlay
  double m_latencyMs = 0.0; // from the card to the screen
  UINT32 m_loggedCounters[4] = {};
  double m_settledSec = 0.0; // skipped pictures count from then on
  UINT32 m_skipped = 0;
  UINT32 m_lost = 0, m_lastLost = 0;
  UINT32 m_lastSkipped = 0;

  // The mouse pointer over the picture
  POINT m_pointer = {};
  double m_pointerMovedSec = 0.0;
  bool m_pointerShown = false;
};
