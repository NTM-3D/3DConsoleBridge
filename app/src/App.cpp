#include "App.h"
#include "BandEdge.h"
#include "Edid.h"
#include "Log.h"
#include "UsbSpeed.h"
#include "imgui.h"
#include "resource.h"

#include "backends/imgui_impl_dx11.h"
#include "backends/imgui_impl_win32.h"

#include <algorithm>
#include <avrt.h>
#include <cmath>
#include <cstdio>
#include <dwmapi.h>
#include <iterator>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam,
                                                             LPARAM lParam);

namespace {
App *g_app = nullptr;

constexpr const wchar_t *kTitle = L"3DConsoleBridge";
constexpr const wchar_t *kSection = L"Settings"; // of the settings file
constexpr float kSettingsWidth = 420.0f; // at 96 dpi, like all sizes of the interface
constexpr float kHeaderHeight = 52.0f;
constexpr float kMargin = 16.0f;
constexpr float kLogoSize = 32.0f;
constexpr UINT kOverlayWidth = 1920;
constexpr UINT kOverlayHeight = 1080;
constexpr double kAnalysisIntervalSec = 0.1;
constexpr double kSettingsIntervalSec = 1.0 / 15.0; // while video is running

constexpr ScreenMode kDesktopMode = {0, 0, 1}; // "Same as desktop"
constexpr const wchar_t *kModeKeys[3][2] = {{L"Mode1080pSize", L"Mode1080pMilliHz"},
                                             {L"Mode720pSize", L"Mode720pMilliHz"},
                                             {L"Mode2DSize", L"Mode2DMilliHz"}};

struct InputChoice {
  const char *name;
  StereoLayout layout;
};
constexpr InputChoice kInputChoices[] = {
    {"Automatic", StereoLayout::Mono},
    {"Frame packed 3D", StereoLayout::FramePacking},
    {"Side by side 3D", StereoLayout::SideBySide},
    {"Top and bottom 3D", StereoLayout::TopAndBottom},
    {"2D", StereoLayout::Mono},
};

// What to do with the lines next to the blank band.
constexpr const char *kEdgeChoices[] = {"Automatic", "Show every line", "Hide 3 lines per eye"};
// In the order of the list
constexpr OutputMode kOutputs[] = {
    OutputMode::SideBySide,    OutputMode::HalfSideBySide,   OutputMode::TopAndBottom,
    OutputMode::HalfTopAndBottom, OutputMode::RowInterlaced, OutputMode::ColumnInterlaced,
    OutputMode::Checkerboard,  OutputMode::Anaglyph,         OutputMode::Flat,
    OutputMode::LeiaSR,        OutputMode::DisplayXR};
constexpr const char *kBlendChoices[] = {"Automatic", "Off"};
constexpr const char *kSoundOffsets[] = {"Automatic",    "20 ms earlier", "40 ms earlier",
                                         "20 ms later",  "40 ms later",   "60 ms later",
                                         "80 ms later",  "100 ms later",  "150 ms later",
                                         "200 ms later"};
constexpr double kSoundOffsetSec[] = {0.0, -0.02, -0.04, 0.02, 0.04, 0.06, 0.08, 0.1, 0.15, 0.2};
constexpr const char *kPopOuts[] = {"Smaller", "Small", "Medium", "Large", "Off"};
constexpr float kPopOutShift[] = {0.0015f, 0.003f, 0.006f, 0.010f, 0.0f}; // see OverlayShift in Shaders.h
constexpr const char *kRecordFormats[] = {"Full Side by Side", "Half Side by Side",
                                          "Full Over/Under", "Half Over/Under"};
constexpr const char *kRecordCodecs[] = {"H.265", "H.264"};
constexpr const char *kRecordFiles[] = {"New file (Recommended)", "One file for everything"};
constexpr double kMeasureSeconds = 3.0; // from the first frame, until measured values count
constexpr double kPointerSeconds = 2.0; // without moving, until the pointer is hidden

double NowSec() {
  static const double frequency = [] {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return static_cast<double>(f.QuadPart);
  }();
  LARGE_INTEGER now;
  QueryPerformanceCounter(&now);
  return now.QuadPart / frequency;
}

std::string ToUtf8(const std::wstring &text) {
  const int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                       nullptr, 0, nullptr, nullptr);
  std::string result(size, '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), result.data(),
                      size, nullptr, nullptr);
  return result;
}

// The same two eyes at full size, but with the blank lines already removed.
bool IsFullTopAndBottomSize(UINT width, UINT height) {
  return (width == 1920 && height == 2160) || (width == 1280 && height == 1440);
}

// What a card delivers in this size, before looking at the picture.
StereoLayout LayoutForSize(UINT width, UINT height) {
  if (IsFramePackedSize(width, height))
    return StereoLayout::FramePacking;
  return IsFullTopAndBottomSize(width, height) ? StereoLayout::TopAndBottom : StereoLayout::Mono;
}

// The Windows name of the display at `rect`.
std::wstring DeviceAt(const RECT &rect) {
  MONITORINFOEXW monitor = {};
  monitor.cbSize = sizeof(monitor);
  return GetMonitorInfoW(MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST), &monitor)
             ? monitor.szDevice
             : L"";
}

std::string TimeText(double time) {
  const int seconds = static_cast<int>(time);
  char text[32];
  snprintf(text, sizeof(text), "%d:%02d:%02d", seconds / 3600, seconds / 60 % 60, seconds % 60);
  return text;
}

const std::wstring &SettingsFile() {
  static const std::wstring file = BesideProgram(L"3DConsoleBridge.ini");
  return file;
}

// Returns false if nothing can be saved in the program's folder.
bool PrepareSettingsFile() {
  const HANDLE file = CreateFileW(SettingsFile().c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                  OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE)
    return false;
  // With this mark Windows keeps the file in Unicode, for names of devices in any language.
  const wchar_t mark = 0xFEFF;
  DWORD written = sizeof(mark);
  if (GetLastError() != ERROR_ALREADY_EXISTS)
    WriteFile(file, &mark, sizeof(mark), &written, nullptr);
  CloseHandle(file);
  return written == sizeof(mark);
}

std::wstring ReadText(const wchar_t *name, const std::wstring &section = kSection) {
  wchar_t text[512] = {};
  GetPrivateProfileStringW(section.c_str(), name, L"", text, static_cast<DWORD>(std::size(text)),
                           SettingsFile().c_str());
  return text;
}

void WriteText(const wchar_t *name, const std::wstring &text,
               const std::wstring &section = kSection) {
  WritePrivateProfileStringW(section.c_str(), name, text.c_str(), SettingsFile().c_str());
}

bool ReadDword(const wchar_t *name, DWORD &value, const std::wstring &section = kSection) {
  const std::wstring text = ReadText(name, section);
  wchar_t *end = nullptr;
  value = wcstoul(text.c_str(), &end, 10);
  return !text.empty() && *end == 0;
}

void WriteDword(const wchar_t *name, DWORD value, const std::wstring &section = kSection) {
  WriteText(name, std::to_wstring(value), section);
}

// Output and resolutions are saved for each display, in a section of its own.
constexpr const wchar_t *kDisplaySection = L"Display ";

std::wstring DisplayKey(const DisplayInfo &d) { return d.id.empty() ? d.device : d.id; }

// \\?\DISPLAY#MODEL#port#{class}, so the same display on another port has the same model.
std::wstring DisplayModel(const std::wstring &key) {
  const size_t from = key.find(L'#');
  return from == std::wstring::npos ? key
                                    : key.substr(from, key.find(L'#', from + 1) - from);
}

// Where the settings of `d` are, or those of the same model on another port.
std::wstring SavedSection(const DisplayInfo &d) {
  const std::wstring own = kDisplaySection + DisplayKey(d);
  if (!ReadText(L"Output", own).empty())
    return own;
  std::vector<wchar_t> names(32768);
  GetPrivateProfileSectionNamesW(names.data(), static_cast<DWORD>(names.size()),
                                 SettingsFile().c_str());
  for (const wchar_t *name = names.data(); *name; name += wcslen(name) + 1)
    if (wcsncmp(name, kDisplaySection, wcslen(kDisplaySection)) == 0 &&
        DisplayModel(name) == DisplayModel(own))
      return name;
  return own;
}

BOOL CALLBACK CollectDisplay(HMONITOR monitor, HDC, LPRECT, LPARAM param) {
  MONITORINFOEXW info = {};
  info.cbSize = sizeof(info);
  if (GetMonitorInfoW(monitor, &info)) {
    auto &displays = *reinterpret_cast<std::vector<DisplayInfo> *>(param);
    DisplayInfo d;
    d.device = info.szDevice;
    d.rect = info.rcMonitor;
    d.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
    displays.push_back(d);
  }
  return TRUE;
}

// Windows' active connections between desktops and monitors.
struct DisplayPaths {
  std::vector<DISPLAYCONFIG_PATH_INFO> paths;
  std::vector<DISPLAYCONFIG_MODE_INFO> modes;

  DisplayPaths() {
    UINT32 pathCount = 0, modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) !=
        ERROR_SUCCESS)
      return;
    paths.resize(pathCount);
    modes.resize(modeCount);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount,
                           modes.data(), nullptr) != ERROR_SUCCESS)
      pathCount = modeCount = 0;
    paths.resize(pathCount);
    modes.resize(modeCount);
  }

  DISPLAYCONFIG_PATH_INFO *Find(const std::wstring &device) {
    for (DISPLAYCONFIG_PATH_INFO &path : paths) {
      DISPLAYCONFIG_SOURCE_DEVICE_NAME source = {};
      source.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(source),
                       path.sourceInfo.adapterId, path.sourceInfo.id};
      if (DisplayConfigGetDeviceInfo(&source.header) == ERROR_SUCCESS &&
          device == source.viewGdiDeviceName)
        return &path;
    }
    return nullptr;
  }
};

// Far wider than any normal display: made for two pictures side by side.
bool IsDoubleWide(UINT width, UINT height) { return width > 2.5 * height; }
bool IsDoubleWideDisplay(const DisplayInfo &d) {
  return IsDoubleWide(d.rect.right - d.rect.left, d.rect.bottom - d.rect.top);
}

// Gives every display the name that Windows shows for it.
void NameDisplays(std::vector<DisplayInfo> &displays) {
  DisplayPaths paths;
  for (size_t i = 0; i < displays.size(); ++i) {
    std::string name = "Display " + std::to_string(i + 1);
    if (const DISPLAYCONFIG_PATH_INFO *path = paths.Find(displays[i].device)) {
      DISPLAYCONFIG_TARGET_DEVICE_NAME target = {};
      target.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof(target),
                       path->targetInfo.adapterId, path->targetInfo.id};
      if (DisplayConfigGetDeviceInfo(&target.header) == ERROR_SUCCESS &&
          target.monitorFriendlyDeviceName[0])
        name = ToUtf8(target.monitorFriendlyDeviceName);
      displays[i].id = target.monitorDevicePath;
    }
    const RECT &rc = displays[i].rect;
    displays[i].name = name + ", " + std::to_string(rc.right - rc.left) + " x " +
                       std::to_string(rc.bottom - rc.top);
  }
}

// Cards with a MacroSilicon chip, or with a name that only capture cards have. A
// laptop's own camera has neither.
bool IsCaptureCard(const CaptureDeviceInfo &device) {
  std::wstring text = device.symbolicLink + L"|" + device.name;
  CharLowerW(text.data());
  for (const wchar_t *mark : {L"vid_345f", L"vid_534d", L"ms213", L"usb3 plus video",
                              L"usb3.0 uhd", L"capture", L"hdmi"})
    if (text.find(mark) != std::wstring::npos)
      return true;
  return false;
}

// Windows' older functions only count whole Hz and round the video rates down.
UINT MilliHz(UINT hz) {
  const bool video = (hz + 1) % 24 == 0 || (hz + 1) % 30 == 0;
  return video ? static_cast<UINT>(std::lround((hz + 1) * 1e6 / 1001)) : hz * 1000;
}

// What `device` runs at right now, 0 = unknown.
UINT CurrentMilliHz(const std::wstring &device) {
  DisplayPaths paths;
  if (const DISPLAYCONFIG_PATH_INFO *path = paths.Find(device)) {
    const DISPLAYCONFIG_RATIONAL &rate = path->targetInfo.refreshRate;
    if (rate.Numerator != 0 && rate.Denominator != 0)
      return static_cast<UINT>(std::lround(1000.0 * rate.Numerator / rate.Denominator));
  }
  DEVMODEW mode = {};
  mode.dmSize = sizeof(mode);
  if (EnumDisplaySettingsExW(device.c_str(), ENUM_CURRENT_SETTINGS, &mode, 0) &&
      mode.dmDisplayFrequency > 1)
    return MilliHz(mode.dmDisplayFrequency);
  return 0;
}

// What the monitor behind `device` says about itself.
std::vector<EdidTiming> MonitorTimings(const std::wstring &device) {
  DisplayPaths paths;
  const DISPLAYCONFIG_PATH_INFO *path = paths.Find(device);
  if (!path)
    return {};
  DISPLAYCONFIG_TARGET_DEVICE_NAME target = {};
  target.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof(target),
                   path->targetInfo.adapterId, path->targetInfo.id};
  if (DisplayConfigGetDeviceInfo(&target.header) != ERROR_SUCCESS)
    return {};
  // \\?\DISPLAY#MODEL#instance#{class} is kept under Enum\DISPLAY\MODEL\instance.
  std::wstring name = target.monitorDevicePath;
  if (name.compare(0, 4, L"\\\\?\\") != 0 || name.find(L"#{") == std::wstring::npos)
    return {};
  name = name.substr(4, name.find(L"#{") - 4);
  std::replace(name.begin(), name.end(), L'#', L'\\');
  const std::wstring key =
      L"SYSTEM\\CurrentControlSet\\Enum\\" + name + L"\\Device Parameters";
  BYTE edid[4096];
  DWORD size = sizeof(edid);
  if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"EDID", RRF_RT_REG_BINARY, nullptr, edid,
                   &size) != ERROR_SUCCESS)
    return {};
  return ReadEdid(edid, size);
}

// Asks for the exact rate, where whole Hz picked a neighbour of it. `timing` is the
// monitor's own description of the mode, or null to let Windows work it out.
void SetExactRate(const std::wstring &device, UINT milliHz, const EdidTiming *timing) {
  DisplayPaths paths;
  DISPLAYCONFIG_PATH_INFO *path = paths.Find(device);
  if (!path)
    return;
  path->targetInfo.refreshRate = {milliHz, 1000};
  if (timing) // has to agree with the other numbers of the timing to the last digit
    path->targetInfo.refreshRate = {static_cast<UINT32>(timing->pixelRate),
                                    timing->totalWidth * timing->totalHeight};
  const UINT32 index = path->targetInfo.modeInfoIdx;
  if (timing && index < paths.modes.size()) {
    DISPLAYCONFIG_VIDEO_SIGNAL_INFO &signal =
        paths.modes[index].targetMode.targetVideoSignalInfo;
    signal.pixelRate = timing->pixelRate;
    signal.hSyncFreq = {static_cast<UINT32>(timing->pixelRate), timing->totalWidth};
    signal.vSyncFreq = path->targetInfo.refreshRate;
    signal.activeSize = {timing->width, timing->height};
    signal.totalSize = {timing->totalWidth, timing->totalHeight};
  } else {
    path->targetInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
  }
  // Not saved, so Windows forgets it again.
  const LONG result = SetDisplayConfig(
      static_cast<UINT32>(paths.paths.size()), paths.paths.data(),
      static_cast<UINT32>(paths.modes.size()), paths.modes.data(),
      SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | (timing ? 0 : SDC_ALLOW_CHANGES));
  Log("Asked for exactly %.3f Hz%s: result %ld, now %.3f Hz", milliHz / 1000.0,
      timing ? " with the monitor's timing" : "", result, CurrentMilliHz(device) / 1000.0);
}

// The graphics card that `device` is connected to.
ComPtr<IDXGIAdapter1> CardOf(const std::wstring &device) {
  ComPtr<IDXGIFactory1> factory;
  ComPtr<IDXGIAdapter1> adapter;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
    return nullptr;
  for (UINT a = 0; factory->EnumAdapters1(a, adapter.ReleaseAndGetAddressOf()) == S_OK; ++a) {
    ComPtr<IDXGIOutput> output;
    for (UINT o = 0; adapter->EnumOutputs(o, output.ReleaseAndGetAddressOf()) == S_OK; ++o) {
      DXGI_OUTPUT_DESC desc = {};
      if (SUCCEEDED(output->GetDesc(&desc)) && device == desc.DeviceName)
        return adapter;
    }
  }
  return nullptr;
}

// The exact modes, which tell 23.976 and 24 Hz apart.
void AddExactModes(const std::wstring &device, std::vector<ScreenMode> &modes) {
  ComPtr<IDXGIFactory1> factory;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
    return;
  ComPtr<IDXGIAdapter1> adapter;
  for (UINT a = 0; factory->EnumAdapters1(a, adapter.ReleaseAndGetAddressOf()) == S_OK; ++a) {
    ComPtr<IDXGIOutput> output;
    for (UINT o = 0; adapter->EnumOutputs(o, output.ReleaseAndGetAddressOf()) == S_OK; ++o) {
      DXGI_OUTPUT_DESC desc = {};
      UINT count = 0;
      if (FAILED(output->GetDesc(&desc)) || device != desc.DeviceName ||
          FAILED(output->GetDisplayModeList(DXGI_FORMAT_R8G8B8A8_UNORM, 0, &count, nullptr)))
        continue;
      std::vector<DXGI_MODE_DESC> found(count);
      if (FAILED(output->GetDisplayModeList(DXGI_FORMAT_R8G8B8A8_UNORM, 0, &count, found.data())))
        continue;
      for (const DXGI_MODE_DESC &m : found)
        if (m.RefreshRate.Numerator != 0 && m.RefreshRate.Denominator != 0)
          modes.push_back({m.Width, m.Height,
                           static_cast<UINT>(std::lround(1000.0 * m.RefreshRate.Numerator /
                                                         m.RefreshRate.Denominator))});
    }
  }
}

std::string ModeText(const ScreenMode &mode) {
  if (mode.width == 0)
    return "Same as desktop";
  char rate[32];
  snprintf(rate, sizeof(rate), "%.3f", mode.milliHz / 1000.0);
  std::string text = rate;
  text.erase(text.find_last_not_of('0') + 1);
  if (text.back() == '.')
    text.pop_back();
  return std::to_string(mode.width) + " x " + std::to_string(mode.height) + ", " + text + " Hz";
}

// The same for a mode that turned out to run at another rate, 0 = it didn't.
std::string RealModeText(const ScreenMode &mode, UINT otherMilliHz) {
  char text[48] = "";
  if (otherMilliHz != 0)
    snprintf(text, sizeof(text), " (really %.3f)", otherMilliHz / 1000.0);
  return ModeText(mode) + text;
}

// The display finds itself: there is nothing to pick, and it only works at its own
// resolution.
bool FindsOwnDisplay(OutputMode mode) {
  return mode == OutputMode::LeiaSR || mode == OutputMode::DisplayXR;
}

constexpr ImU32 kText = IM_COL32(236, 239, 245, 255);
constexpr ImU32 kMuted = IM_COL32(139, 147, 165, 255);
constexpr ImU32 kCard = IM_COL32(24, 28, 37, 255);
constexpr ImU32 kOutline = IM_COL32(38, 44, 58, 255);
constexpr ImU32 kAccent = IM_COL32(64, 132, 255, 255);
constexpr ImU32 kAccentHover = IM_COL32(92, 151, 255, 255);
constexpr ImU32 kWarning = IM_COL32(240, 178, 76, 255);
constexpr ImU32 kStop = IM_COL32(214, 69, 80, 255);
constexpr ImU32 kStopHover = IM_COL32(230, 92, 102, 255);
} // namespace

// Setup ---------------------------------------------------------------------

App::App() {
  g_app = this;
  m_renderer = std::make_unique<Renderer>();
  m_capture = std::make_unique<Capture>();
  m_capture->onFrame = [this](ID3D11Texture2D *texture, UINT subresource, UINT width, UINT height,
                              double arrival, int steps) {
    m_recorder.OnFrame(texture, subresource, width, height, arrival, steps);
  };
  m_sound.onSound = [this](const float *samples, size_t frames, double firstAt) {
    m_recorder.OnSound(samples, frames, firstAt);
  };
}

App::~App() {
  Stop();
  for (ImGuiContext *context : {m_overlayContext, m_settingsContext}) {
    if (!context)
      continue;
    ImGui::SetCurrentContext(context);
    ImGui_ImplDX11_Shutdown();
    if (context == m_settingsContext)
      ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext(context);
  }
  m_settingsContext = nullptr;
  if (m_hwndSettings)
    DestroyWindow(m_hwndSettings);
  if (m_timer)
    CloseHandle(m_timer);
}

bool App::Initialize(HINSTANCE hInstance, int nCmdShow) {
  Log("3DConsoleBridge " APP_VERSION);
  m_canSave = PrepareSettingsFile();
  m_hInstance = hInstance;
  m_timer = CreateWaitableTimerExW(nullptr, nullptr, 0x2 /* high resolution, Windows 10 1803 */,
                                   TIMER_ALL_ACCESS);

  WNDCLASSEXW wc = {};
  wc.cbSize = sizeof(wc);
  wc.style = CS_CLASSDC;
  wc.lpfnWndProc = SettingsWndProc;
  wc.hInstance = hInstance;
  wc.hIcon = wc.hIconSm = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
  wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // arrow
  wc.lpszClassName = L"3DConsoleBridgeSettings";
  RegisterClassExW(&wc);
  wc.lpfnWndProc = OutputWndProc;
  wc.hCursor = nullptr; // see UpdatePointer()
  wc.lpszClassName = L"3DConsoleBridgeOutput";
  RegisterClassExW(&wc);
  wc.lpfnWndProc = DefWindowProcW;
  wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
  wc.lpszClassName = L"3DConsoleBridgeCover";
  RegisterClassExW(&wc);

  m_displayId = ReadText(L"DisplayId");
  RefreshDisplayList();
  POINT position = {100, 100};
  DWORD x, y;
  if (ReadDword(L"SettingsWindowX", x) && ReadDword(L"SettingsWindowY", y)) {
    const POINT saved = {static_cast<LONG>(x), static_cast<LONG>(y)};
    if (MonitorFromPoint(saved, MONITOR_DEFAULTTONULL))
      position = saved;
  }
  // The height follows the content, see RenderSettingsUI().
  m_settingsHeight = 400;
  m_hwndSettings = CreateWindowExW(0, L"3DConsoleBridgeSettings", kTitle,
                                   WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX, position.x,
                                   position.y, static_cast<int>(kSettingsWidth),
                                   m_settingsHeight, nullptr, nullptr, hInstance, nullptr);
  const int rounded = 2; // DWMWA_WINDOW_CORNER_PREFERENCE, Windows 11
  DwmSetWindowAttribute(m_hwndSettings, 33, &rounded, sizeof(rounded));
  if (!m_hwndSettings || !m_renderer->Initialize(m_hwndSettings) ||
      !m_capture->Initialize(m_renderer->Device()))
    return false;

  RefreshDeviceList();
  LoadSettings();
  RefreshScreenModes();
  InitializeImGui();

  ShowWindow(m_hwndSettings, nCmdShow);
  UpdateWindow(m_hwndSettings);
  return true;
}

void App::InitializeImGui() {
  m_settingsContext = ImGui::CreateContext();
  ImGui::SetCurrentContext(m_settingsContext);
  ImGuiIO &io = ImGui::GetIO();
  io.IniFilename = nullptr;
  // Windows' own interface font.
  const auto addFont = [&](const wchar_t *path, const char *name) -> ImFont * {
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES
               ? io.Fonts->AddFontFromFileTTF(name)
               : nullptr;
  };
  if (!addFont(L"C:\\Windows\\Fonts\\segoeui.ttf", "C:\\Windows\\Fonts\\segoeui.ttf"))
    io.Fonts->AddFontDefault();
  m_boldFont = addFont(L"C:\\Windows\\Fonts\\seguisb.ttf", "C:\\Windows\\Fonts\\seguisb.ttf");
  ImGui_ImplWin32_Init(m_hwndSettings);

  m_overlayContext = ImGui::CreateContext();
  ImGui::SetCurrentContext(m_overlayContext);
  ImGui::GetIO().IniFilename = nullptr;
  ImGui::GetIO().Fonts->AddFontDefault();
  ConnectImGui();
}

// Everything of the user interface that belongs to the graphics card.
void App::ConnectImGui() {
  ImGui::SetCurrentContext(m_settingsContext);
  ImGui_ImplDX11_Init(m_renderer->Device(), m_renderer->Context());
  m_scale = GetDpiForWindow(m_hwndSettings) / 96.0f;
  ApplyStyle();
  ImGui::SetCurrentContext(m_overlayContext);
  ImGui_ImplDX11_Init(m_renderer->Device(), m_renderer->Context());

  D3D11_TEXTURE2D_DESC desc = {};
  desc.Width = kOverlayWidth;
  desc.Height = kOverlayHeight;
  desc.MipLevels = desc.ArraySize = 1;
  desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  desc.SampleDesc.Count = 1;
  desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
  ComPtr<ID3D11Texture2D> texture;
  if (SUCCEEDED(m_renderer->Device()->CreateTexture2D(&desc, nullptr, &texture))) {
    m_renderer->Device()->CreateRenderTargetView(texture.Get(), nullptr, &m_overlayRTV);
    m_renderer->Device()->CreateShaderResourceView(texture.Get(), nullptr, &m_overlaySRV);
  }
}

bool App::OnCardOfDisplay() const {
  const ComPtr<IDXGIAdapter1> card = CardOf(OutputDevice());
  return !card || m_renderer->DrawsOn(card.Get());
}

// Draws on the graphics card that the output display is connected to. Many laptops have two,
// and frames drawn on the wrong one have to be copied to the other for every refresh.
void App::UseCardOfDisplay() {
  if (OnCardOfDisplay())
    return;
  const std::wstring device = OutputDevice();
  const ComPtr<IDXGIAdapter1> card = CardOf(device);
  DXGI_ADAPTER_DESC desc = {};
  card->GetDesc(&desc);
  Log("Changing to %ls, which %s is connected to", desc.Description, ToUtf8(device).c_str());
  for (ImGuiContext *context : {m_overlayContext, m_settingsContext}) {
    ImGui::SetCurrentContext(context);
    ImGui_ImplDX11_Shutdown();
  }
  m_logo.Reset();
  m_overlayRTV.Reset();
  m_overlaySRV.Reset();
  m_frame.reset();
  m_renderer = std::make_unique<Renderer>();
  if (!m_renderer->Initialize(m_hwndSettings, card.Get()) ||
      !m_capture->Initialize(m_renderer->Device())) {
    Log("That failed, going back");
    m_renderer = std::make_unique<Renderer>();
    if (!m_renderer->Initialize(m_hwndSettings) || !m_capture->Initialize(m_renderer->Device())) {
      MessageBoxW(nullptr, L"The graphics card can't be used any more.", kTitle,
                  MB_OK | MB_ICONERROR);
      ExitProcess(1);
    }
  }
  ConnectImGui();
}

void App::ApplyStyle() {
  ImGuiStyle &style = ImGui::GetStyle();
  style = ImGuiStyle();
  ImGui::StyleColorsDark();
  style.WindowPadding = ImVec2(0.0f, 0.0f);
  style.WindowRounding = style.WindowBorderSize = 0.0f;
  style.FrameRounding = 8.0f;
  style.PopupRounding = 10.0f;
  style.ScrollbarRounding = 6.0f;
  style.ScrollbarSize = 10.0f;
  style.PopupBorderSize = 1.0f;
  style.FramePadding = ImVec2(12.0f, 8.0f);
  style.ItemSpacing = ImVec2(8.0f, 8.0f);
  style.FontSizeBase = 15.0f;
  const auto color = [&](ImGuiCol index, ImU32 value) {
    style.Colors[index] = ImGui::ColorConvertU32ToFloat4(value);
  };
  color(ImGuiCol_WindowBg, IM_COL32(14, 16, 21, 255));
  color(ImGuiCol_PopupBg, IM_COL32(30, 35, 46, 255));
  color(ImGuiCol_Border, IM_COL32(52, 60, 78, 255));
  color(ImGuiCol_Text, kText);
  color(ImGuiCol_TextDisabled, kMuted);
  color(ImGuiCol_FrameBg, IM_COL32(36, 42, 55, 255));
  color(ImGuiCol_FrameBgHovered, IM_COL32(45, 52, 68, 255));
  color(ImGuiCol_FrameBgActive, IM_COL32(45, 52, 68, 255));
  color(ImGuiCol_Header, IM_COL32(64, 132, 255, 70));
  color(ImGuiCol_HeaderHovered, IM_COL32(64, 132, 255, 110));
  color(ImGuiCol_HeaderActive, IM_COL32(64, 132, 255, 140));
  color(ImGuiCol_ScrollbarBg, IM_COL32(0, 0, 0, 0));
  style.ScaleAllSizes(m_scale);
  style.FontScaleDpi = m_scale;
  CreateLogo();
}

// The program's icon, for the header.
void App::CreateLogo() {
  const int size = static_cast<int>(std::round(kLogoSize * m_scale));
  std::vector<uint32_t> pixels(size * size);
  HICON icon = static_cast<HICON>(LoadImageW(m_hInstance, MAKEINTRESOURCEW(IDI_APP_ICON),
                                             IMAGE_ICON, size, size, LR_DEFAULTCOLOR));
  ICONINFO info = {};
  if (icon && GetIconInfo(icon, &info)) {
    BITMAPINFO format = {};
    format.bmiHeader = {sizeof(BITMAPINFOHEADER), size, -size, 1, 32, BI_RGB};
    HDC dc = GetDC(nullptr);
    GetDIBits(dc, info.hbmColor, 0, size, pixels.data(), &format, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    DeleteObject(info.hbmColor);
    DeleteObject(info.hbmMask);
  }
  if (icon)
    DestroyIcon(icon);
  const CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_B8G8R8A8_UNORM, size, size, 1, 1);
  const D3D11_SUBRESOURCE_DATA data = {pixels.data(), static_cast<UINT>(size * 4), 0};
  ComPtr<ID3D11Texture2D> texture;
  m_logo.Reset();
  if (SUCCEEDED(m_renderer->Device()->CreateTexture2D(&desc, &data, &texture)))
    m_renderer->Device()->CreateShaderResourceView(texture.Get(), nullptr, &m_logo);
}

// Keeps the picked device while it is there. Otherwise takes the one picked last
// time, or a capture card, but never a camera on its own accord.
void App::RefreshDeviceList() {
  const std::wstring picked = m_deviceIdx >= 0 ? m_devices[m_deviceIdx].symbolicLink : L"";
  m_devices = m_capture->EnumerateDevices();
  const auto find = [&](auto &&matches) {
    const auto it = std::find_if(m_devices.begin(), m_devices.end(), matches);
    m_deviceIdx = it == m_devices.end() ? -1 : static_cast<int>(it - m_devices.begin());
    return m_deviceIdx >= 0;
  };
  if (find([&](const auto &d) { return d.symbolicLink == picked; })) {
    // Replugged, it can offer other formats than before.
    if (UsbGeneration(picked) != m_usb || m_formats.empty())
      RefreshFormatList();
    return;
  }
  const std::wstring saved = ReadText(L"CaptureDevice");
  if (!find([&](const auto &d) { return d.name == saved; }))
    find(IsCaptureCard);
  RefreshFormatList();
}

void App::RefreshFormatList() {
  m_formats.clear();
  m_formatIdx = -1;
  m_usb = 0;
  if (m_deviceIdx < 0)
    return;
  m_formats = m_capture->GetSupportedFormats(m_devices[m_deviceIdx].symbolicLink);
  m_usb = UsbGeneration(m_devices[m_deviceIdx].symbolicLink);
  Log("Device: %s, USB speed: %s", ToUtf8(m_devices[m_deviceIdx].name).c_str(),
      m_usb == 0 ? "not known" : m_usb == 2 ? "USB 2.0" : "USB 3");
  for (const CaptureFormat &f : m_formats)
    Log("  format %lu: %s", static_cast<unsigned long>(f.nativeIndex), f.name.c_str());
  // Largest first, then fastest, then uncompressed before MJPG.
  std::stable_sort(m_formats.begin(), m_formats.end(),
                   [](const CaptureFormat &a, const CaptureFormat &b) {
                     const uint64_t areaA = uint64_t(a.width) * a.height;
                     const uint64_t areaB = uint64_t(b.width) * b.height;
                     if (areaA != areaB)
                       return areaA > areaB;
                     const uint64_t fpsA = uint64_t(a.fpsNumerator) * b.fpsDenominator;
                     const uint64_t fpsB = uint64_t(b.fpsNumerator) * a.fpsDenominator;
                     if (fpsA != fpsB)
                       return fpsA > fpsB;
                     return a.compressed < b.compressed;
                   });
}

void App::RefreshDisplayList() {
  const DisplayInfo picked = m_displays.empty() ? DisplayInfo() : m_displays[m_displayIdx];
  m_displays.clear();
  EnumDisplayMonitors(nullptr, nullptr, CollectDisplay, reinterpret_cast<LPARAM>(&m_displays));
  NameDisplays(m_displays);
  m_displayIdx = 0;
  // While playing the one in use, otherwise the user's own choice, also after it was away.
  const std::wstring wanted = m_active ? DisplayKey(picked) : m_displayId;
  FindDisplay(wanted);
  // Another display has settings of its own.
  if (!m_active && !picked.device.empty() && !m_displays.empty() &&
      DisplayKey(m_displays[m_displayIdx]) != DisplayKey(picked))
    LoadDisplaySettings();
}

void App::FindDisplay(const std::wstring &wanted) {
  const auto find = [&](auto &&matches) {
    const auto it = std::find_if(m_displays.begin(), m_displays.end(), matches);
    if (it == m_displays.end())
      return false;
    m_displayIdx = static_cast<int>(it - m_displays.begin());
    return true;
  };
  if (!wanted.empty() &&
      (find([&](const DisplayInfo &d) { return DisplayKey(d) == wanted; }) ||
       find([&](const DisplayInfo &d) {
         return DisplayModel(DisplayKey(d)) == DisplayModel(wanted);
       })))
    return;
  // Otherwise one that is made for two pictures side by side, or any second screen.
  if (!find(IsDoubleWideDisplay))
    find([](const DisplayInfo &d) { return !d.primary; });
}

// While playing: glasses can restart in another size, such as when they are set to 3D.
void App::FollowDisplayChange() {
  std::vector<DisplayInfo> displays;
  EnumDisplayMonitors(nullptr, nullptr, CollectDisplay, reinterpret_cast<LPARAM>(&displays));
  NameDisplays(displays);
  if (FindsOwnDisplay(m_outputMode) || m_displays.empty())
    return;
  const std::wstring key = DisplayKey(m_displays[m_displayIdx]);
  for (const DisplayInfo &d : displays)
    if (DisplayKey(d) == key && !EqualRect(&d.rect, &m_outputRect)) {
      Log("The display changed to %s", d.name.c_str());
      // Its own mode is gone with that. A display that refuses it isn't asked again and again.
      if (NowSec() - m_modeSetSec > 5.0)
        m_activeMode = {};
      RestartOutput();
      if (m_active)
        RefreshScreenModes();
      return;
    }
}

// Which display LeiaSR or DisplayXR would use, without starting any output.
bool App::FindOwnDisplay() {
  RECT rect = {};
  bool found = false;
  if (m_outputMode == OutputMode::LeiaSR) {
    found = LeiaWeaver::RuntimeInstalled() && m_renderer->Weaver().Initialize(3.0) &&
            m_renderer->Weaver().GetDisplayRect(rect);
    m_renderer->Weaver().Shutdown();
  } else {
    found = m_renderer->Xr().Initialize();
    rect = m_renderer->Xr().DisplayRect();
    m_renderer->Xr().Shutdown();
  }
  m_outputDevice = found ? DeviceAt(rect) : L"";
  Log("The display of this output: %s", found ? ToUtf8(m_outputDevice).c_str() : "not found");
  PickOwnDisplay();
  return !m_outputDevice.empty();
}

// LeiaSR and DisplayXR choose the display, so the choice in the window follows.
void App::PickOwnDisplay() {
  for (size_t i = 0; i < m_displays.size(); ++i)
    if (m_displays[i].device == m_outputDevice) {
      if (static_cast<int>(i) != m_displayIdx) {
        m_displayIdx = static_cast<int>(i);
        LoadDisplayModes();
      }
      m_displayId = DisplayKey(m_displays[i]);
      SaveSettings();
    }
}

// The Windows name of the display that will show the output, empty = not known yet.
std::wstring App::OutputDevice() const {
  if (FindsOwnDisplay(m_outputMode))
    return m_outputDevice;
  return m_displays.empty() ? L"" : m_displays[m_displayIdx].device;
}

bool App::Installed(OutputMode mode) const {
  return mode == OutputMode::LeiaSR      ? m_leiaInstalled
         : mode == OutputMode::DisplayXR ? m_xrInstalled
                                         : true;
}

// What the output display can be switched to.
void App::RefreshScreenModes() {
  const std::wstring device = OutputDevice();
  const bool ownSizeOnly = FindsOwnDisplay(m_outputMode);
  m_screenModesDevice = device;
  m_screenModes.clear();
  for (int i = 0; i < 3; ++i)
    m_suggestedMode[i] = {};
  DEVMODEW now = {};
  now.dmSize = sizeof(now);
  if (device.empty() || !EnumDisplaySettingsExW(device.c_str(), ENUM_CURRENT_SETTINGS, &now, 0))
    return;
  // Each source leaves out some of the rates, so all of them are asked.
  std::vector<ScreenMode> found;
  auto logRates = [&, logged = size_t(0)](const char *source) mutable {
    std::string rates;
    for (; logged < found.size(); ++logged)
      if (found[logged].width == now.dmPelsWidth && found[logged].height == now.dmPelsHeight)
        rates += " " + std::to_string(found[logged].milliHz);
    Log("Rates in %s, in mHz:%s", source, rates.c_str());
  };
  AddExactModes(device, found);
  logRates("DXGI");
  std::vector<ScreenMode> own; // what the monitor lists itself
  for (const EdidTiming &t : MonitorTimings(device))
    own.push_back({t.width, t.height, t.MilliHz()});
  found.insert(found.end(), own.begin(), own.end());
  logRates("the monitor's EDID");
  DEVMODEW mode = {};
  mode.dmSize = sizeof(mode);
  for (DWORD i = 0; EnumDisplaySettingsExW(device.c_str(), i, &mode, 0); ++i)
    if (mode.dmBitsPerPel == 32 && !(mode.dmDisplayFlags & DM_INTERLACED))
      found.push_back({mode.dmPelsWidth, mode.dmPelsHeight, MilliHz(mode.dmDisplayFrequency)});
  logRates("Windows' list");
  // The sources round differently, so 71.928 and 71.929 are the same rate.
  const auto listed = [&](const ScreenMode &m) {
    return std::any_of(m_screenModes.begin(), m_screenModes.end(), [&](const ScreenMode &o) {
      return o.width == m.width && o.height == m.height &&
             std::abs(static_cast<int>(o.milliHz) - static_cast<int>(m.milliHz)) <= 10;
    });
  };
  for (const ScreenMode &m : found)
    if ((ownSizeOnly ? m.width == now.dmPelsWidth && m.height == now.dmPelsHeight
                     : m.width >= 1280 && m.height >= 720) &&
        !listed(m))
      m_screenModes.push_back(m);
  std::sort(m_screenModes.begin(), m_screenModes.end(),
            [](const ScreenMode &a, const ScreenMode &b) {
              if (a.width * a.height != b.width * b.height)
                return a.width * a.height > b.width * b.height;
              return a.width != b.width ? a.width > b.width : a.milliHz > b.milliHz;
            });

  ScreenMode size = {now.dmPelsWidth, now.dmPelsHeight, 0};
  if (!ownSizeOnly)
    size = SuggestSize(size, own, m_screenModes, m_outputMode == OutputMode::SideBySide ? 2 : 1,
                       m_outputMode == OutputMode::TopAndBottom ? 2 : 1);
  m_suggestedSize = size;
  m_desktopMode = {now.dmPelsWidth, now.dmPelsHeight,
                   m_activeMode.milliHz == 0 ? CurrentMilliHz(device) : 0};
  std::string sizes;
  for (size_t i = 0; i < m_screenModes.size(); ++i)
    if (i == 0 || m_screenModes[i].width != m_screenModes[i - 1].width ||
        m_screenModes[i].height != m_screenModes[i - 1].height)
      sizes += " " + std::to_string(m_screenModes[i].width) + "x" +
               std::to_string(m_screenModes[i].height);
  Log("Sizes:%s", sizes.c_str());
  SuggestModes();
}

void App::SuggestModes() {
  // Judged by the rates that were measured, where they are known.
  std::vector<ScreenMode> real = m_screenModes;
  for (ScreenMode &m : real)
    if (const UINT other = OtherRate(m))
      m.milliHz = other;
  for (int i = 0; i < 3; ++i) {
    const ScreenMode best =
        SuggestMode(real, m_suggestedSize.width, m_suggestedSize.height, m_matchFps[i]);
    for (size_t m = 0; m < real.size(); ++m)
      if (real[m] == best)
        m_suggestedMode[i] = m_screenModes[m];
    m_suggestedIsDesktop[i] =
        m_desktopMode.milliHz != 0 && m_suggestedMode[i].width == m_desktopMode.width &&
        m_suggestedMode[i].height == m_desktopMode.height &&
        std::abs(static_cast<int>(m_suggestedMode[i].milliHz) -
                 static_cast<int>(m_desktopMode.milliHz)) <= 10;
    Log("Matches %.3f fps: %s", m_matchFps[i], ModeText(m_suggestedMode[i]).c_str());
  }
}

bool App::Offered(const ScreenMode &mode) const {
  return std::find(m_screenModes.begin(), m_screenModes.end(), mode) != m_screenModes.end();
}

// What to switch the display to for one InputKind, all 0 = nothing. A choice
// that was made for another display waits until that one is back.
ScreenMode App::ModeFor(int i) const {
  if (m_chosenMode[i] == kDesktopMode)
    return {};
  if (Offered(m_chosenMode[i]))
    return m_chosenMode[i];
  return m_suggestedIsDesktop[i] ? ScreenMode{} : m_suggestedMode[i];
}

void App::LoadSettings() {
  m_leiaInstalled = LeiaWeaver::RuntimeInstalled();
  m_xrInstalled = DisplayXr::RuntimeInstalled();
  LoadDisplaySettings();
  if (m_displayId.empty() && m_leiaInstalled && m_outputMode == OutputMode::HalfSideBySide)
    m_outputMode = OutputMode::LeiaSR; // the first start

  DWORD blend;
  if (ReadDword(L"Blend", blend) && blend < std::size(kBlendChoices))
    m_blendChoice = static_cast<int>(blend);
  DWORD sound, offset;
  if (ReadDword(L"Sound", sound))
    m_playSound = sound != 0;
  if (ReadDword(L"SoundOffset", offset) && offset < std::size(kSoundOffsets))
    m_soundOffset = static_cast<int>(offset);
  DWORD log;
  if (ReadDword(L"DebugLog", log) && log != 0)
    m_debugLog = SetLogging(true);
  DWORD popOut;
  if (ReadDword(L"OverlayPopOut", popOut) && popOut < std::size(kPopOuts))
    m_popOut = static_cast<int>(popOut);
  DWORD record;
  if (ReadDword(L"RecordFormat", record) && record < static_cast<DWORD>(RecordFormat::Count))
    m_record.format = static_cast<RecordFormat>(record);
  if (ReadDword(L"RecordH264", record))
    m_record.hevc = record == 0;
  if (ReadDword(L"RecordOneFile", record))
    m_record.oneFile = record != 0;
  if (ReadDword(L"RecordOnly3D", record))
    m_record.only3D = record != 0;
}

// The output and resolutions that were chosen for this display, or what suits it.
void App::LoadDisplaySettings() {
  if (m_displays.empty())
    return;
  const DisplayInfo &display = m_displays[m_displayIdx];
  m_outputMode =
      IsDoubleWideDisplay(display) ? OutputMode::SideBySide : OutputMode::HalfSideBySide;
  DWORD mode;
  if (ReadDword(L"Output", mode, SavedSection(display)) &&
      mode < static_cast<DWORD>(OutputMode::Count) && Installed(static_cast<OutputMode>(mode)))
    m_outputMode = static_cast<OutputMode>(mode);
  LoadDisplayModes();
}

void App::LoadDisplayModes() {
  const std::wstring section = SavedSection(m_displays[m_displayIdx]);
  for (int i = 0; i < 3; ++i) {
    DWORD pixels, milliHz;
    m_chosenMode[i] = {};
    if (ReadDword(kModeKeys[i][0], pixels, section) && ReadDword(kModeKeys[i][1], milliHz, section))
      m_chosenMode[i] = {pixels >> 16, pixels & 0xFFFF, milliHz};
  }
}

void App::SaveSettings() {
  WriteText(L"DisplayId", m_displayId);
  WriteDword(L"Blend", m_blendChoice);
  WriteDword(L"Sound", m_playSound);
  WriteDword(L"SoundOffset", m_soundOffset);
  WriteDword(L"OverlayPopOut", m_popOut);
  WriteDword(L"DebugLog", m_debugLog);
  WriteDword(L"RecordFormat", static_cast<DWORD>(m_record.format));
  WriteDword(L"RecordH264", !m_record.hevc);
  WriteDword(L"RecordOneFile", m_record.oneFile);
  WriteDword(L"RecordOnly3D", m_record.only3D);
  // Not before LeiaSR or DisplayXR have found their display, or it goes to the wrong one.
  if (m_displays.empty() || OutputDevice() != m_displays[m_displayIdx].device)
    return;
  const std::wstring section = kDisplaySection + DisplayKey(m_displays[m_displayIdx]);
  WriteDword(L"Output", static_cast<DWORD>(m_outputMode), section);
  for (int i = 0; i < 3; ++i) {
    WriteDword(kModeKeys[i][0], m_chosenMode[i].width << 16 | m_chosenMode[i].height, section);
    WriteDword(kModeKeys[i][1], m_chosenMode[i].milliHz, section);
  }
}

// Start and stop --------------------------------------------------------------

const CaptureFormat *App::WantedFormat() const {
  if (m_formatIdx >= 0)
    return &m_formats[m_formatIdx];

  // The list is sorted, so the first match is the fastest one, uncompressed if possible.
  const auto find = [&](auto &&matches) -> const CaptureFormat * {
    for (const CaptureFormat &f : m_formats)
      if (f.fpsNumerator <= 60 * f.fpsDenominator && matches(f) &&
          std::find(m_unusable.begin(), m_unusable.end(), f.nativeIndex) == m_unusable.end())
        return &f;
    return nullptr;
  };
  UINT width = 0, height = 0;
  if (m_signal.Get(width, height) && IsFramePackedSize(width, height)) {
    if (const CaptureFormat *f = find([&](const CaptureFormat &c) {
          return c.width == width && IsFramePackedSize(c.width, c.height);
        }))
      return f;
    if (const CaptureFormat *f = find([&](const CaptureFormat &c) {
          return c.width == width && IsFullTopAndBottomSize(c.width, c.height);
        }))
      return f;
  }
  if (const CaptureFormat *f =
          find([](const CaptureFormat &c) { return c.width == 1920 && c.height == 1080; }))
    return f;
  return m_formats.empty() ? nullptr : &m_formats.front();
}

bool App::OpenStream(const CaptureFormat &format) {
  ++m_attempts;
  m_retrySec = 0.0;
  m_openFormat = format;
  m_openedSec = NowSec();
  if (!m_capture->StartDevice(m_devices[m_deviceIdx].symbolicLink, format))
    return false;
  m_detected = LayoutForSize(format.width, format.height);
  m_detector.Reset(m_detected);
  m_override = false;
  m_settledSec = m_steadySinceSec = m_openedSec + kMeasureSeconds;
  m_drawAhead.Settle(m_openedSec + kMeasureSeconds / 2);
  m_uneven = m_missedRefreshes = m_skipped = m_lastSkipped = m_lost = m_lastLost = 0;
  std::fill(std::begin(m_loggedCounters), std::end(m_loggedCounters), 0);
  m_blendDecision.Reset();
  m_blend = false;
  m_rateMatched = false;
  m_matchFromSec = m_openedSec;
  m_edgeTimes = m_edgeTrim[0] = m_edgeTrim[1] = 0;
  m_firstLook = 2;
  m_firstLookEndSec = 0.0;
  return true;
}

// Whether the card gave nothing yet since it was opened, or has to be opened again.
bool App::WaitingForCard() const {
  return m_retrySec != 0.0 || m_capture->LastArrival() < m_openedSec;
}

// Whether it has been failing for long enough to say so. Changing the format can take a moment.
bool App::CardAway() const {
  return m_troubleSec != 0.0 && NowSec() - m_troubleSec > 1.0;
}

// What is shown large on the output.
std::string App::OverlayMessage() const {
  if (CardAway())
    return m_cardGone ? "Card disconnected, waiting" : "Waiting for the card";
  // The card mostly answers before the first frame, and then there is nothing to say.
  if (Matching() && !WaitingForCard() && !m_capture->NoSignal() && NowSec() - m_matchFromSec > 1.0)
    return "Auto matching...";
  return "";
}

// Keeps the last picture on screen while a broken stream is opened again. Consoles
// drop the signal when they switch modes, and Windows can refuse a size only once
// it is streaming, so an error doesn't mean that the card is gone. Without an error the card
// is only silent, and that can last as long as the console is off.
void App::RecoverStream() {
  const double now = NowSec();
  if (m_retrySec != 0.0) {
    if (now < m_retrySec)
      return;
    // Back in another port it can have other formats.
    const int usb = m_troubleSec != 0.0 ? UsbGeneration(m_devices[m_deviceIdx].symbolicLink) : 0;
    const bool otherSpeed = usb != 0 && usb != m_usb;
    if (otherSpeed) {
      m_unusable.clear();
      RefreshFormatList();
    }
    // While the card can't say what the console sends, that is probably the same as before.
    const CaptureFormat *format =
        m_troubleSec != 0.0 && m_frame && !m_signal.Answers() && !otherSpeed ? &m_openFormat
                                                                            : WantedFormat();
    if (format && OpenStream(*format)) {
      if (m_troubleSec != 0.0 && !m_signal.Answers()) { // it stopped asking a card that was away
        m_signal.Stop();
        m_signal.Start(m_devices[m_deviceIdx].symbolicLink);
      }
      return;
    }
  } else {
    if (m_capture->ReceivedCount() > 0) {
      m_attempts = 0;
      m_troubleSec = 0.0;
      m_cardGone = false;
    }
    UINT width = 0, height = 0;
    if (m_signal.Answers() && !m_signal.Get(width, height))
      m_silentSinceSec = now; // there is nothing to send
    const double silent = now - std::max(m_openedSec, m_silentSinceSec);
    if (m_capture->Error() == S_OK &&
        (m_capture->ReceivedCount() > 0 || silent < (m_attempts < 5 ? 4.0 : 10.0)))
      return;
  }

  // Broken, silent, or it couldn't be opened.
  const HRESULT error = m_capture->Error();
  const bool neverWorked = m_capture->ReceivedCount() == 0;
  m_capture->StopDevice();
  if (m_formatIdx < 0 && neverWorked && m_capture->DeviceOpened() && m_attempts >= 2 &&
      LayoutForSize(m_openFormat.width, m_openFormat.height) != StereoLayout::Mono) {
    Log("Giving up on %s, using another size", m_openFormat.name.c_str());
    m_unusable.push_back(m_openFormat.nativeIndex);
    m_attempts = 0;
  }
  if (error != S_OK && m_troubleSec == 0.0)
    m_troubleSec = now;
  if (error != S_OK) {
    const std::vector<CaptureDeviceInfo> devices = m_capture->EnumerateDevices();
    m_cardGone = std::none_of(devices.begin(), devices.end(), [&](const auto &d) {
      return d.symbolicLink == m_devices[m_deviceIdx].symbolicLink;
    });
  }
  // A card that was unplugged while it worked can come back at any time. One that is there but
  // fails is probably used by another program.
  if (error != S_OK && now - m_troubleSec > (m_frame ? 30.0 : 5.0) && !(m_cardGone && m_frame)) {
    wchar_t text[512];
    if (!m_cardGone)
      swprintf(text, std::size(text),
               L"The capture card can't be used in this format:\n%hs\n\nError code: 0x%08lX\n\n"
               L"Close other programs that use the card, such as the Windows Camera app, OBS or "
               L"ShaderGlass, and press Start again.",
               m_openFormat.name.c_str(), static_cast<unsigned long>(error));
    else
      swprintf(text, std::size(text),
               L"The capture card is no longer connected.\n\nPlug it in and press Start again.");
    Log("Stopped: the card is %s, error 0x%08lX", m_cardGone ? "gone" : "not usable",
        static_cast<unsigned long>(error));
    StopWithMessage(text);
    return;
  }
  m_retrySec = now + (m_attempts < 5 ? 0.5 : 2.0);
}

bool App::OpenOutput(std::wstring &error) {
  RefreshDisplayList();
  if (m_outputMode == OutputMode::LeiaSR) {
    if (!LeiaWeaver::RuntimeInstalled()) {
      error = L"The LeiaSR runtime is not installed on this PC.\n\nInstall the one from the maker "
              L"of the display or from https://github.com/LeiaInc/LeiaSR-Runtime/releases, or "
              L"choose another output.";
      return false;
    }
    if (!m_renderer->Weaver().Initialize() ||
        !m_renderer->Weaver().GetDisplayRect(m_outputRect)) {
      error = L"No LeiaSR display was found.\n\nCheck that the display is connected and that the "
              L"SR service is running.";
      return false;
    }
    m_outputVersion = m_renderer->Weaver().Version();
  } else if (m_outputMode == OutputMode::DisplayXR) {
    if (!m_renderer->Xr().Initialize()) {
      error = m_renderer->Xr().Error();
      return false;
    }
    m_outputRect = m_renderer->Xr().DisplayRect();
    m_outputVersion = m_renderer->Xr().Version();
  } else if (m_displays.empty()) {
    error = L"No display was found.";
    return false;
  } else {
    m_outputRect = m_displays[m_displayIdx].rect;
    m_outputVersion.clear();
  }

  m_outputDevice = DeviceAt(m_outputRect);
  if (FindsOwnDisplay(m_outputMode))
    PickOwnDisplay();

  m_hwndOutput = CreateWindowExW(WS_EX_TOPMOST, L"3DConsoleBridgeOutput", kTitle,
                                 WS_POPUP | WS_VISIBLE, m_outputRect.left, m_outputRect.top,
                                 m_outputRect.right - m_outputRect.left,
                                 m_outputRect.bottom - m_outputRect.top, nullptr, nullptr,
                                 m_hInstance, nullptr);
  if (!m_hwndOutput || !m_renderer->CreateOutput(m_hwndOutput, m_outputMode)) {
    CloseOutput();
    error = m_outputMode == OutputMode::DisplayXR ? m_renderer->Xr().Error()
                                                  : L"The output window could not be created.";
    return false;
  }
  const UINT milliHz = CurrentMilliHz(m_outputDevice);
  Log("Output: %s %s", OutputModeName(m_outputMode), m_outputVersion.c_str());
  Log("Output on %s, %ld x %ld, Windows says %.3f Hz", ToUtf8(m_outputDevice).c_str(),
      m_outputRect.right - m_outputRect.left, m_outputRect.bottom - m_outputRect.top,
      milliHz / 1000.0);
  m_refresh.Reset(1000.0 / (milliHz ? milliHz : 60000), 0);
  m_refreshRate.Reset(m_refresh.Interval());
  m_vblank.Start(m_outputDevice);
  m_drawAhead.Settle(NowSec() + kMeasureSeconds / 2); // done with trying before it counts
  m_queue = 1;
  m_blendDecision.Reset();
  m_blend = false;
  m_settledSec = m_steadySinceSec = NowSec() + kMeasureSeconds;
  return true;
}

void App::CloseOutput() {
  m_vblank.Stop();
  m_renderer->DestroyOutput();
  if (m_hwndOutput) {
    HWND hwnd = m_hwndOutput;
    m_hwndOutput = nullptr;
    DestroyWindow(hwnd);
  }
}

void App::RestartOutput() {
  CloseOutput();
  std::wstring error;
  if (!OpenOutput(error))
    StopWithMessage(error);
}

// LeiaSR weaves the whole display on every refresh, and now and then that takes longer than
// one. So it gets the time of two from the start. The others only if they turn out to need it.
void App::ResetDrawAhead() {
  const bool two = m_outputMode == OutputMode::LeiaSR || m_needsTwoAhead.count(OutputDevice());
  m_drawAhead.Reset(two ? 2 : 1,
                    m_noLateDrawing.count(OutputDevice()) == 0);
}

void App::Start() {
  if (m_active || m_deviceIdx < 0)
    return;
  RefreshDisplayList();
  UseCardOfDisplay();
  ResetDrawAhead();
  std::wstring error;
  if (!OpenOutput(error)) {
    CloseOutput();
    MessageBoxW(m_hwndSettings, error.c_str(), kTitle, MB_OK | MB_ICONWARNING);
    return;
  }
  RefreshScreenModes();
  m_signal.Start(m_devices[m_deviceIdx].symbolicLink);
  m_sound.SetDelay(0.0);
  m_active = true;
  FollowSoundSwitch();
  m_displaysChangedSec = m_reopenSoundSec = 0.0;
  m_latencyMs = 0.0;
  // The pictures have to be ready in time, whatever else the PC is doing.
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
  DWORD task = 0;
  m_priority = AvSetMmThreadCharacteristicsW(L"Playback", &task);
  // Laptops may otherwise run it slowly to save power.
  PROCESS_POWER_THROTTLING_STATE power = {PROCESS_POWER_THROTTLING_CURRENT_VERSION,
                                          PROCESS_POWER_THROTTLING_EXECUTION_SPEED, 0};
  SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &power, sizeof(power));
  m_lastInputHeight = 0;
  m_unusable.clear();
  m_attempts = 0;
  m_troubleSec = m_silentSinceSec = 0.0;
  m_cardGone = false;
  const CaptureFormat *format = WantedFormat();
  if (!format)
    StopWithMessage(L"The capture card offers no video formats.");
  else if (!OpenStream(*format))
    m_retrySec = NowSec() + 0.5;
}

void App::Stop() {
  if (!m_active)
    return;
  m_active = false;
  if (m_priority)
    AvRevertMmThreadCharacteristics(m_priority);
  m_priority = nullptr;
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
  m_recorder.Stop();
  m_signal.Stop();
  m_sound.Stop();
  m_capture->StopDevice();
  m_frame.reset();
  m_detected = StereoLayout::Mono;
  m_override = false;
  CloseOutput();
  SetScreenMode({});
  HideCover();
  RefreshDisplayList();
}

void App::ToggleRecording() {
  if (m_recorder.Recording())
    m_recorder.Stop();
  else if (m_active)
    m_recorder.Start(m_renderer->Device(), m_record);
}

// The sound of the card is also needed for a recording, even if it isn't played.
void App::FollowSoundSwitch() {
  const bool wanted = m_active && (m_playSound || m_recorder.Recording());
  if (wanted && !m_sound.Running())
    m_sound.Start(m_devices[m_deviceIdx].symbolicLink);
  else if (!wanted && m_sound.Running())
    m_sound.Stop();
}

std::string App::RecordingText() const {
  const Recorder::Status status = m_recorder.GetStatus();
  if (!m_recorder.Recording())
    return m_recorder.Saving() ? "Saving the recording" : status.text;
  std::string all = "Recording ";
  if (status.part > 1)
    all += "part " + std::to_string(status.part) + ", ";
  all += TimeText(status.seconds);
  if (status.lost > 0)
    all += ", " + std::to_string(status.lost) + " frames lost";
  if (status.waiting)
    all += m_capture->NoSignal()                                          ? ", paused: no signal"
           : m_record.only3D && CurrentLayout() == StereoLayout::Mono ? ", paused: 2D"
                                                                          : ", paused: signal changes";
  return status.text.empty() ? all : all + "\n" + status.text;
}

void App::StopWithMessage(const std::wstring &message) {
  Stop();
  MessageBoxW(m_hwndSettings, message.c_str(), kTitle, MB_OK | MB_ICONWARNING);
}

// 0 = 1080p 3D, 1 = 720p 3D, 2 = 2D.
int KindForSize(UINT width, UINT height) {
  return LayoutForSize(width, height) == StereoLayout::Mono ? 2 : width == 1920 ? 0 : 1;
}

// The same for what is captured now.
int App::InputKind() const {
  UINT width = m_openFormat.width, height = m_openFormat.height;
  if (KindForSize(width, height) == 2 && NowSec() - m_inputHeightSinceSec > 0.5)
    m_signal.Get(width, height); // captured in another size, but what counts is the console
  return KindForSize(width, height);
}

// Whether the console went to 3D and the card is about to be opened that way.
bool App::InputChanging() const {
  UINT width = 0, height = 0;
  return InputKind() == 2 && m_signal.Get(width, height) && KindForSize(width, height) != 2;
}

// "Auto match" goes by the rate that the console really sends, such as 60.000 or 59.940.
// The card knows it at once. If it can't be asked, the frames have to be timed first.
void App::MatchFrameRate() {
  const bool noSignal = m_capture->NoSignal();
  if (noSignal || WaitingForCard())
    m_matchFromSec = NowSec();
  if (noSignal)
    m_rateMatched = false; // it may be another console afterwards
  if (noSignal || InputChanging())
    return;
  const int kind = InputKind();
  UINT width = 0, height = 0;
  const bool same = m_signal.Get(width, height) && KindForSize(width, height) == kind;
  const double card = same ? m_signal.Fps() : 0.0;
  if (card != 0.0 && card != m_cardFps)
    m_rateMatched = false;
  if (m_rateMatched)
    return;
  double fps = card;
  while (fps > 61.0) // the card passes on every second frame
    fps /= 2.0;
  if (fps == 0.0)
    fps = StandardRate(m_capture->SourceFps(4.0));
  if (fps != 0.0)
    m_capture->SetSourceFps(fps);
  else
    fps = m_capture->SourceFps(10.0); // no usual rate, but that long can't be a mistake
  if (fps == 0.0)
    return;
  m_rateMatched = true;
  m_cardFps = card;
  if (m_matchFps[kind] == fps)
    return;
  m_matchFps[kind] = fps;
  SuggestModes();
}

// Whether the display waits for that, so that it switches only once. Not for longer than
// timing the frames takes.
bool App::Matching() const {
  const ScreenMode &chosen = m_chosenMode[InputKind()];
  return m_active && !m_rateMatched && NowSec() - m_matchFromSec < 15.0 &&
         !(chosen == kDesktopMode) && !Offered(chosen);
}

// Switches the output display to the mode picked for what the console sends now.
void App::ApplyScreenMode() {
  if (Matching() || InputChanging())
    return;
  const ScreenMode wanted = ModeFor(InputKind());
  if (wanted == m_activeMode && (wanted.milliHz == 0 || m_activeModeDevice == m_outputDevice))
    return;
  // Taken off the screen first, so that it never shows in the wrong size.
  ShowCover();
  CloseOutput();
  SetScreenMode(wanted);
  ShowCover(); // in the new size
  RestartOutput();
}

void App::SetScreenMode(const ScreenMode &mode) {
  if (m_activeMode.milliHz != 0)
    ChangeDisplaySettingsExW(m_activeModeDevice.c_str(), nullptr, nullptr, 0, nullptr);
  m_activeMode = mode;
  m_activeModeDevice = m_outputDevice;
  m_modeSetSec = NowSec();
  if (mode.milliHz == 0)
    return;
  DEVMODEW settings = {};
  settings.dmSize = sizeof(settings);
  settings.dmPelsWidth = mode.width;
  settings.dmPelsHeight = mode.height;
  settings.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY;
  // CDS_FULLSCREEN: temporary, so Windows undoes it even if this program crashes.
  // 59.94 Hz is called 59 there, and 59.99 may be called 59 or 60.
  LONG result = DISP_CHANGE_BADMODE;
  for (UINT hz : {mode.milliHz / 1000, mode.milliHz / 1000 + 1})
    if (result != DISP_CHANGE_SUCCESSFUL) {
      settings.dmDisplayFrequency = hz;
      result = ChangeDisplaySettingsExW(m_activeModeDevice.c_str(), &settings, nullptr,
                                        CDS_FULLSCREEN, nullptr);
    }
  const auto wrongRate = [&] {
    return std::abs(static_cast<int>(CurrentMilliHz(m_activeModeDevice)) -
                    static_cast<int>(mode.milliHz)) > 10;
  };
  if (result == DISP_CHANGE_SUCCESSFUL && wrongRate()) {
    for (const EdidTiming &t : MonitorTimings(m_activeModeDevice))
      if (t.width == mode.width && t.height == mode.height &&
          std::abs(static_cast<int>(t.MilliHz()) - static_cast<int>(mode.milliHz)) <= 10) {
        SetExactRate(m_activeModeDevice, mode.milliHz, &t);
        break;
      }
    if (wrongRate())
      SetExactRate(m_activeModeDevice, mode.milliHz, nullptr);
  }
  Log("Display %s to %s: %s, Windows says %.3f Hz", ToUtf8(m_activeModeDevice).c_str(),
      ModeText(mode).c_str(), result == DISP_CHANGE_SUCCESSFUL ? "ok" : "refused",
      CurrentMilliHz(m_activeModeDevice) / 1000.0);
}

// The measured length of a refresh in seconds, 0 = not known yet.
double App::RefreshLength() const {
  return m_vblank.Failed() ? m_refreshRate.Interval() : m_vblank.Interval();
}

// Notes what the display really runs at, once that is measured. What Windows reports is
// only what it was asked for.
void App::NoteRefreshRate() {
  if (m_measuredDevice != m_outputDevice)
    m_measured.clear();
  m_measuredDevice = m_outputDevice;
  const UINT milliHz = static_cast<UINT>(std::lround(1000.0 / RefreshLength()));
  const auto it = std::find_if(m_measured.begin(), m_measured.end(),
                               [&](const MeasuredMode &m) { return m.mode == m_activeMode; });
  if (it != m_measured.end()) {
    it->milliHz = milliHz;
    return;
  }
  m_measured.push_back({m_activeMode, milliHz});
  Log("The display really runs at %.3f Hz", milliHz / 1000.0);
}

UINT App::OtherRate(const ScreenMode &mode) const {
  if (m_measuredDevice == m_screenModesDevice)
    for (const MeasuredMode &m : m_measured)
      if (m.mode == mode && std::abs(static_cast<int>(m.milliHz - mode.milliHz)) > 20)
        return m.milliHz;
  return 0;
}

// A black window over the output display. It stays until the next picture is shown.
void App::ShowCover() {
  MONITORINFOEXW monitor = {};
  monitor.cbSize = sizeof(monitor);
  const HWND at = m_hwndCover ? m_hwndCover : m_hwndOutput;
  if (!at || !GetMonitorInfoW(MonitorFromWindow(at, MONITOR_DEFAULTTONEAREST), &monitor))
    return;
  const RECT &rc = monitor.rcMonitor;
  if (!m_hwndCover)
    m_hwndCover = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                                  L"3DConsoleBridgeCover", kTitle, WS_POPUP, rc.left, rc.top,
                                  rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr,
                                  m_hInstance, nullptr);
  SetWindowPos(m_hwndCover, HWND_TOPMOST, rc.left, rc.top, rc.right - rc.left,
               rc.bottom - rc.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
  UpdateWindow(m_hwndCover);
  DwmFlush(); // on screen before the output window goes
}

void App::HideCover() {
  if (m_hwndCover)
    DestroyWindow(m_hwndCover);
  m_hwndCover = nullptr;
}

// Following the console ---------------------------------------------------------

// With firmware that reports its input, switch the card to the size the console
// sends. A new size has to hold for half a second, because consoles flicker
// through modes when they switch.
void App::FollowInputSize() {
  if (m_formatIdx >= 0 || m_retrySec != 0.0)
    return;
  UINT width = 0, height = 0;
  if (!m_signal.Get(width, height))
    return;
  const double now = NowSec();
  if (height != m_lastInputHeight) {
    m_lastInputHeight = height;
    m_inputHeightSinceSec = now;
  }
  if (now - m_inputHeightSinceSec < 0.5)
    return;
  const CaptureFormat *wanted = WantedFormat();
  if (wanted && wanted->nativeIndex != m_openFormat.nativeIndex) {
    m_attempts = 0;
    if (!OpenStream(*wanted))
      m_retrySec = now + 0.5;
  }
}

// Where the console's picture is inside the captured frame.
void App::SetSourceRect(RenderSettings &settings) const {
  if (!m_frame)
    return;
  settings.bt601 = m_signal.Bt601();
  const float frameWidth = float(m_frame->width), frameHeight = float(m_frame->height);
  settings.sourceWidth = frameWidth;
  settings.sourceHeight = frameHeight;
  if (settings.layout == StereoLayout::FramePacking && m_edgeChoice != 1) {
    settings.trimAbove = m_edgeChoice == 2 ? 3.0f : m_edgeTrim[0];
    settings.trimBelow = m_edgeChoice == 2 ? 3.0f : m_edgeTrim[1];
    // For the few refreshes that the first look takes, everything it could find is covered.
    if (m_edgeChoice == 0 && m_firstLook != 0 && IsFramePackedSize(m_frame->width, m_frame->height))
      settings.trimAbove = settings.trimBelow = float(kEdgeLines);
  }
  if (IsFramePackedSize(m_frame->width, m_frame->height)) {
    settings.sourceHeight = m_frame->width == 1920 ? 2205.0f : 1470.0f;
    // 2205 lines from 2046 come out 0.07 % too high, which adds up to nearly a line at the
    // second eye.
    settings.lowerShift = m_frame->width == 1920 && m_signal.Stretches() ? 1.0f : 0.0f;
    return;
  }
  // A frame-packed picture is nearly square, so a card that keeps its shape puts
  // wide borders next to it in a 16:9 frame.
  UINT width = 0, height = 0;
  if (settings.layout == StereoLayout::FramePacking && m_signal.Get(width, height) &&
      IsFramePackedSize(width, height) && m_signal.KeepsShape()) {
    settings.sourceWidth = frameHeight * width / height;
    settings.sourceX = (frameWidth - settings.sourceWidth) * 0.5f;
  }
}

void App::UpdateDetection() {
  static uint8_t luma[StereoDetector::kWidth * StereoDetector::kHeight];
  StereoLayout layout = m_detected;
  if (m_renderer->FetchAnalysis(luma))
    layout = m_detector.Update(luma);

  // The card knows for certain whether the signal is frame packed.
  UINT width = 0, height = 0;
  if (m_signal.Get(width, height)) {
    if (IsFramePackedSize(width, height))
      layout = IsFullTopAndBottomSize(m_openFormat.width, m_openFormat.height)
                   ? StereoLayout::TopAndBottom
                   : StereoLayout::FramePacking;
    else if (layout == StereoLayout::FramePacking)
      layout = StereoLayout::Mono;
  }

  if (layout != m_detected) {
    m_detected = layout;
    m_override = false;
  }

  const double now = NowSec();
  if (m_frame && now - m_lastAnalysisSec >= kAnalysisIntervalSec) {
    m_lastAnalysisSec = now;
    m_renderer->StartAnalysis(m_frame->srv.Get());
  }
}

// Looks how many lines the card has mixed with the blank band, see BandEdge.h.
void App::CheckBandEdge(const RenderSettings &settings) {
  std::vector<uint8_t> pixels;
  UINT width = 0;
  if (m_renderer->FetchLines(pixels, width) && m_firstLook != 2) { // or it is from before
    const auto line = [&](UINT y) { // as they were read, see below
      BandLine colors;
      const uint8_t *row = &pixels[size_t(y) * width * 4];
      const UINT left = static_cast<UINT>(settings.sourceX),
                 right = std::min(width, static_cast<UINT>(settings.sourceX + settings.sourceWidth));
      for (UINT x = left + 4; x < right; x += 8)
        colors.push_back({float(row[x * 4]), float(row[x * 4 + 1]), float(row[x * 4 + 2])});
      return colors;
    };
    std::array<float, 3> band = {};
    constexpr UINT kPart = kEdgeLines + 1;
    const BandLine middle = line(kPart * 2);
    for (const auto &color : middle)
      for (int c = 0; c < 3; ++c)
        band[c] += color[c] / middle.size();
    std::vector<BandLine> top, above, below, bottom;
    for (UINT i = 0; i < kPart; ++i) {
      top.push_back(line(i));
      above.push_back(line(kPart * 2 - 1 - i));
      below.push_back(line(kPart * 3 + i));
      bottom.push_back(line(kPart * 5 - 1 - i));
    }
    if (m_firstLook == 1) {
      const bool colored = ColoredBand(middle, band);
      const int found[2] = {LinesOfColor(above, band), LinesOfColor(below, band)};
      const bool empty = colored && (found[0] < 0 || found[1] < 0); // there is no picture yet
      // The colour can be missing in the first frames after a switch.
      m_firstLook = empty || (!colored && NowSec() < m_firstLookEndSec) ? 2 : 0;
      if (colored && !empty) {
        m_edgeTrim[0] = found[0];
        m_edgeTrim[1] = found[1];
        Log("First look at the band (colour %.0f %.0f %.0f): it touches %d lines above and %d below",
            band[2], band[1], band[0], found[0], found[1]);
      }
      return;
    }
    // Both eyes have the same border, so each edge at the band is compared to the other eye's.
    const int seen[2] = {MixedLines(TouchedLines(above, band), TouchedLines(bottom, band)),
                         MixedLines(TouchedLines(below, band), TouchedLines(top, band))};
    // Only what shows up in several pictures in a row is the card's doing.
    if (seen[0] >= 0 && seen[1] >= 0) {
      m_edgeTimes = seen[0] == m_edgeSeen[0] && seen[1] == m_edgeSeen[1] ? m_edgeTimes + 1 : 1;
      m_edgeSeen[0] = seen[0];
      m_edgeSeen[1] = seen[1];
      // A dark scene can hide some of them, so this only ever finds more.
      if (m_edgeTimes == 3 && (seen[0] > m_edgeTrim[0] || seen[1] > m_edgeTrim[1])) {
        Log("The band between the eyes (colour %.0f %.0f %.0f) touches %d lines above and %d below",
            band[2], band[1], band[0], seen[0], seen[1]);
        m_edgeTrim[0] = std::max(m_edgeTrim[0], seen[0]);
        m_edgeTrim[1] = std::max(m_edgeTrim[1], seen[1]);
      }
    }
  }

  const double now = NowSec();
  if (!m_frame || settings.layout != StereoLayout::FramePacking)
    return;
  // Only at full size, because squeezed 3D can start in the middle of a stream.
  const bool first = m_firstLook == 2 && !WaitingForCard() &&
                     IsFramePackedSize(m_frame->width, m_frame->height);
  if (!first && now - m_lastEdgeSec < 0.5)
    return;
  m_lastEdgeSec = now;
  // A line that is only partly in the eye counts as next to the band.
  const double top = settings.sourceY + settings.sourceHeight * 24.0 / 49.0,
               bottom = settings.sourceY + settings.sourceHeight * 25.0 / 49.0;
  const UINT shift = static_cast<UINT>(settings.lowerShift),
             above = static_cast<UINT>(std::ceil(top - 0.01)) - 1, // the last line of the upper eye
             below = static_cast<UINT>(std::floor(bottom + 0.01)) + shift,
             last = static_cast<UINT>(settings.sourceY + settings.sourceHeight) - 1 - shift;
  const std::vector<UINT> firsts = {static_cast<UINT>(settings.sourceY), above - kEdgeLines,
                                    (above + below) / 2, below, last - kEdgeLines};
  const bool reading =
      m_renderer->StartReadingLines(m_frame->texture.Get(), firsts, kEdgeLines + 1);
  if (first && reading) {
    m_firstLook = 1;
    if (m_firstLookEndSec == 0.0)
      m_firstLookEndSec = now + 2.0;
  }
}

StereoLayout App::CurrentLayout() const {
  const StereoLayout layout =
      m_inputChoice == 0 ? m_detected : kInputChoices[m_inputChoice].layout;
  if (!m_override)
    return layout;
  return layout == StereoLayout::Mono ? m_last3D : StereoLayout::Mono;
}

// Main loop -----------------------------------------------------------------------

int App::Run() {
  m_running = true;
  MSG msg = {};
  while (m_running) {
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
      if (msg.message == WM_QUIT)
        return static_cast<int>(msg.wParam);
    }

    // The settings window must never make the video wait, so while video is
    // running it is drawn rarely and without waiting for its display.
    const double now = NowSec();
    if (!m_active && IsIconic(m_hwndSettings)) {
      WaitMessage();
      continue;
    }
    if (m_devicesChangedSec != 0.0 && now - m_devicesChangedSec > 1.0 && !m_active) {
      m_devicesChangedSec = 0.0;
      RefreshDeviceList();
    }
    // Such as glasses that change to their 3D mode. Windows needs a moment to settle.
    if (m_displaysChangedSec != 0.0 && now - m_displaysChangedSec > 0.5 && !m_active) {
      m_displaysChangedSec = 0.0;
      RefreshDisplayList();
      if (std::none_of(m_displays.begin(), m_displays.end(),
                       [&](const DisplayInfo &d) { return d.device == m_outputDevice; }))
        m_outputDevice.clear();
      m_lookForDisplay = true;
      RefreshScreenModes();
    }
    if (!m_active || now - m_lastSettingsDrawSec >= kSettingsIntervalSec) {
      m_lastSettingsDrawSec = now;
      RenderSettingsWindow();
    }
    if (m_start) { // not while the window is being drawn, because it can change the renderer
      m_start = false;
      Start();
    }
    if (m_active && m_displaysChangedSec != 0.0 && now - m_displaysChangedSec > 0.5) {
      m_displaysChangedSec = 0.0;
      FollowDisplayChange();
    }
    if (m_active && m_reopenSoundSec != 0.0 && now > m_reopenSoundSec) {
      m_reopenSoundSec = 0.0;
      m_sound.Reopen();
    }
    // After drawing, because it can take a few seconds.
    if (m_lookForDisplay && !m_active) {
      m_lookForDisplay = false;
      if (FindsOwnDisplay(m_outputMode) && m_outputDevice.empty() && FindOwnDisplay())
        RefreshScreenModes();
    }

    if (m_active)
      RecoverStream();
    if (m_active)
      FollowInputSize();
    if (m_active)
      MatchFrameRate();
    if (m_active)
      ApplyScreenMode();
    if (m_active)
      RenderOutput(); // paced by the output display
  }
  return 0;
}

// Waits until it is time to choose and draw the next picture, and returns that time. It
// moves on by whole refreshes.
double App::NextRefresh() {
  const double waitedSince = NowSec();
  m_renderer->WaitForOutput();
  const double seen = NowSec();
  const double start = m_refresh.Tick(seen);
  if (m_vblank.Failed())
    m_refreshRate.Add(seen);
  if (const double length = RefreshLength()) {
    m_refresh.SetInterval(length);
    NoteRefreshRate();
  }
  // DisplayXR does its own waiting.
  if (m_outputMode == OutputMode::DisplayXR)
    return start;
  if (m_refresh.Steps() > 1 && seen > m_steadySinceSec && m_missedRefreshes < 300) {
    const Renderer::Timing t = m_renderer->LastTiming();
    Log("Missed %d: the frame took %.1f ms on the CPU (LeiaSR %.1f) and %.1f ms on the GPU, "
        "last frame from the card %.1f ms ago. Since the last refresh: %.1f ms drawing, of that "
        "%.1f in Present, %.1f ms on the window, %.1f ms waiting. Shown %s", m_refresh.Steps() - 1, t.cpu,
        t.weave, t.gpu, (seen - m_capture->LastArrival()) * 1000.0,
        (m_drawnSec - m_refreshSec) * 1000.0, m_renderer->PresentMs(),
        (waitedSince - m_drawnSec) * 1000.0, (seen - waitedSince) * 1000.0,
        m_renderer->Presentation());
  }
  m_refreshSec = seen;
  if (m_drawAhead.Late(seen) || seen > m_steadySinceSec)
    m_drawAhead.Note(m_refresh.Steps(), seen);
  if (m_drawAhead.LateFailed() && m_noLateDrawing.insert(OutputDevice()).second)
    Log("Drawing late in the refresh doesn't work here");
  if (m_drawAhead.Queue() != m_queue) {
    m_queue = m_drawAhead.Queue();
    if (m_outputMode != OutputMode::LeiaSR)
      m_needsTwoAhead.insert(OutputDevice());
    m_renderer->SetQueue(m_queue);
    m_steadySinceSec = std::max(m_steadySinceSec, NowSec() + 0.5);
    Log("Drawing %d refreshes ahead", m_queue);
  }
  // A frame drawn now is shown at the next refresh. Waiting for half of the time until
  // then lets newer frames in.
  if (!m_timer || !m_drawAhead.Late(seen))
    return start;
  const double until = start + 0.5 * m_refresh.Interval();
  LARGE_INTEGER wait;
  wait.QuadPart = static_cast<LONGLONG>((seen - until) * 1e7); // negative = from now on
  if (wait.QuadPart < 0 && SetWaitableTimer(m_timer, &wait, 0, nullptr, nullptr, FALSE))
    WaitForSingleObject(m_timer, 100);
  return until;
}

void App::RenderOutput() {
  // How long every picture stays on screen decides whether motion looks smooth.
  const double now = NextRefresh();
  const int missed = m_refresh.Steps() - 1; // -1 takes back one that was none
  UINT inputWidth = 0, inputHeight = 0;
  m_capture->SetInputGone(m_signal.Answers() && !m_signal.Get(inputWidth, inputHeight));
  // Nothing counts until shortly after the first frame, or after the signal is back.
  if (m_capture->NoSignal() || WaitingForCard()) {
    m_latencyMs = 0.0;
    m_settledSec = std::max(m_settledSec, now + kMeasureSeconds);
    m_steadySinceSec = std::max(m_steadySinceSec, now + kMeasureSeconds);
  }
  m_held += m_refresh.Steps();
  m_missedInHold += missed;
  m_onScreen += m_refresh.Steps() - m_nextShare;
  m_nextOnScreen += m_nextShare;
  if (NowSec() > m_steadySinceSec)
    m_missedRefreshes = std::max(0, static_cast<int>(m_missedRefreshes) + missed);

  const double interval = m_capture->FrameInterval(), refresh = m_refresh.Interval();
  if (m_capture->RateKnown() && RefreshLength() != 0.0) {
    const bool blend = m_blendDecision.Update(interval, RefreshLength()) && m_blendChoice == 0;
    if (blend != m_blend) {
      m_blend = blend;
      m_steadySinceSec = NowSec() + 0.5; // the change itself takes a refresh
      Log("Blending %s: %.3f fps on %.3f Hz", blend ? "on" : "off", 1.0 / interval,
          1.0 / RefreshLength());
    }
  }
  FramePtr next;
  m_nextShare = 0.0f;
  if (FramePtr frame = m_blend ? m_capture->NextFrameBlended(now, refresh, next, m_nextShare)
                               : m_capture->NextFrame(now, m_held, refresh)) {
    CheckPacing(frame);
    m_frame = frame;
    m_held = m_missedInHold = 0;
    m_onScreen = m_nextOnScreen;
    m_nextOnScreen = 0.0f;
    // On screen from the next refresh on.
    const double shownAt = std::ceil((now - m_refresh.Time()) / refresh + 0.01) * refresh +
                           (m_queue - 1) * refresh + m_refresh.Time();
    const double latency = (shownAt - frame->arrivalSec) * 1000.0;
    m_latencyMs = m_latencyMs == 0.0 ? latency : m_latencyMs * 0.95 + latency * 0.05;
    // The card sends a picture only once it has all of it, but the sound at once.
    m_sound.SetDelay(m_playSound ? m_latencyMs / 1000.0 + interval + kSoundOffsetSec[m_soundOffset]
                                 : 0.0);
  }
  if (m_soundSettledSec != m_settledSec && NowSec() > m_settledSec) {
    m_soundSettledSec = m_settledSec;
    m_sound.Settle();
  }
  LogCounters();
  UpdatePointer();

  UpdateDetection();

  RenderSettings settings;
  settings.layout = CurrentLayout();
  settings.output = m_outputMode;
  settings.swapEyes = m_swapEyes;
  settings.overlayShift = kPopOutShift[m_popOut];
  if (next && m_frame && next->width == m_frame->width && next->height == m_frame->height) {
    settings.next = next->srv.Get();
    settings.nextShare = m_nextShare;
  }
  SetSourceRect(settings);
  CheckBandEdge(settings);
  if (settings.layout != StereoLayout::Mono)
    m_last3D = settings.layout;
  FollowSoundSwitch();
  if (m_recorder.Recording() && m_frame)
    m_recorder.SetView({settings.layout, settings.swapEyes, settings.trimAbove, settings.trimBelow,
                        settings.lowerShift, settings.bt601,
                        {settings.sourceX, settings.sourceY, settings.sourceWidth,
                         settings.sourceHeight},
                        interval, !m_capture->NoSignal() && !WaitingForCard()});

  const bool overlay = m_showOverlay || !OverlayMessage().empty();
  if (overlay)
    RenderOverlay();
  const bool shown = m_renderer->RenderOutputFrame(
      m_frame ? m_frame->srv.Get() : nullptr, overlay ? m_overlaySRV.Get() : nullptr,
      settings);
  m_drawnSec = NowSec();

  if (shown && m_frame && m_hwndCover) {
    DwmFlush();
    HideCover();
  }
  if (FindsOwnDisplay(m_outputMode) && (!shown || m_renderer->Weaver().ContextLost()))
    RestartOutput(); // its service restarted
}

// Every change of a counter in the overlay is in the log as well.
void App::LogCounters() {
  const UINT32 skipped = m_capture->SkippedCount();
  if (NowSec() > m_settledSec) // nothing can be shown while the display switches
    m_skipped += skipped - m_lastSkipped;
  m_lastSkipped = skipped;
  const UINT32 lost = m_capture->MissingFromCardCount();
  const int more = static_cast<int>(lost - m_lastLost); // less than 0 takes back some that weren't
  if (more < 0 || NowSec() > m_settledSec)
    m_lost = std::max(0, static_cast<int>(m_lost) + more);
  m_lastLost = lost;
  const UINT32 now[4] = {m_lost, m_skipped, m_missedRefreshes,
                         m_uneven};
  if (NowSec() < m_steadySinceSec ||
      std::equal(std::begin(now), std::end(now), m_loggedCounters))
    return;
  if (now[0] > m_loggedCounters[0] && now[0] < 1000)
    Log("The card lost a frame, %llu ms after it was asked for its status",
        static_cast<unsigned long long>(m_signal.SinceAsked()));
  std::copy(std::begin(now), std::end(now), m_loggedCounters);
  if (now[0] + now[1] + now[2] + now[3] < 1000) // enough in the log
    Log("Counters: %u lost by the card, %u skipped, %u missed refreshes, %u uneven", now[0],
        now[1], now[2], now[3]);
}

// Shows the mouse pointer over the picture only while it moves.
void App::UpdatePointer() {
  POINT at = {};
  if (!m_hwndOutput || !GetCursorPos(&at))
    return;
  if (std::abs(at.x - m_pointer.x) + std::abs(at.y - m_pointer.y) > 2) {
    m_pointer = at;
    m_pointerMovedSec = NowSec();
  }
  const bool shown = NowSec() - m_pointerMovedSec < kPointerSeconds;
  const HWND under = WindowFromPoint(at);
  if (shown == m_pointerShown || (under != m_hwndOutput && !IsChild(m_hwndOutput, under)))
    return;
  m_pointerShown = shown;
  SetCursor(shown ? LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)) : nullptr); // arrow
}

// Counts pictures that were on screen for longer or shorter than they should, and
// notes why. `next` is about to replace the current one.
void App::CheckPacing(const FramePtr &next) {
  if (!m_frame || NowSec() < m_steadySinceSec)
    return;
  const double ideal = m_capture->FrameInterval() / m_refresh.Interval();
  const bool even = m_blend ? std::abs(m_onScreen - ideal) < 0.5
                            : m_held >= std::floor(ideal + 0.02) && m_held <= std::ceil(ideal - 0.02);
  if (even)
    return;
  if (++m_uneven > 500)
    return; // enough in the log
  char cause[96] = "display and card run at slightly different rates";
  if (std::abs(ideal - std::round(ideal)) < 0.005)
    snprintf(cause, sizeof(cause), "back in step with the card");
  if (next->missingBefore > 0)
    snprintf(cause, sizeof(cause), "the card lost %u", next->missingBefore);
  else if (m_missedInHold > 0)
    snprintf(cause, sizeof(cause), "this PC missed %d refreshes", m_missedInHold);
  else if (next->lateSec > 0.003)
    snprintf(cause, sizeof(cause), "the next one came %.1f ms late", next->lateSec * 1000.0);
  if (next->missingBefore > 0)
    m_signal.LogLostFrame();
  Log("Uneven: frame shown for %.1f refreshes instead of %.2f, %s", m_onScreen, ideal, cause);
}

// User interface --------------------------------------------------------------------

void App::RenderSettingsWindow() {
  if (!IsWindowVisible(m_hwndSettings) || IsIconic(m_hwndSettings))
    return;
  const bool wasActive = m_active;
  const auto layOut = [&] {
    ImGui::SetCurrentContext(m_settingsContext);
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    const int width = static_cast<int>(std::round(kSettingsWidth * m_scale));
    ImGui::GetIO().DisplaySize = ImVec2(float(width), float(m_settingsHeight));
    ImGui::NewFrame();
    const int height = RenderSettingsUI();
    // Starting or stopping can show a message box, which runs our window procedure.
    ImGui::SetCurrentContext(m_settingsContext);
    ImGui::Render();
    if (height == m_settingsHeight)
      return false;
    m_settingsHeight = height;
    m_renderer->ResizeSettings(static_cast<UINT>(width), static_cast<UINT>(height));
    return true;
  };
  // In a new size everything is laid out again before it is shown, so that no frame in
  // between is seen with parts of it missing.
  const bool resized = layOut();
  if (resized)
    layOut();
  m_renderer->BeginSettingsFrame();
  ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
  m_renderer->EndSettingsFrame(!wasActive && !m_active);
  if (resized)
    SetWindowPos(m_hwndSettings, nullptr, 0, 0,
                 static_cast<int>(std::round(kSettingsWidth * m_scale)), m_settingsHeight,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// Returns the height that the window needs.
int App::RenderSettingsUI() {
  const auto px = [this](float size) { return std::round(size * m_scale); };
  const float width = px(kSettingsWidth);
  ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
  ImGui::SetNextWindowSize(ImGui::GetMainViewport()->Size);
  ImGui::Begin("Settings", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
  ImDrawList *draw = ImGui::GetWindowDrawList();
  RenderHeader();
  RenderStatus();

  // A card is as high as its rows, so its background is drawn once they are known.
  float cardTop = 0.0f;
  const auto beginCard = [&] {
    draw->ChannelsSplit(2);
    draw->ChannelsSetCurrent(1);
    cardTop = ImGui::GetCursorPosY();
    ImGui::SetCursorPosY(cardTop + px(6.0f));
  };
  const auto endCard = [&] {
    const float bottom = ImGui::GetCursorPosY() + px(6.0f);
    const ImVec2 from(px(kMargin), cardTop), to(width - px(kMargin), bottom);
    draw->ChannelsSetCurrent(0);
    draw->AddRectFilled(from, to, kCard, px(12.0f));
    draw->AddRect(from, to, kOutline, px(12.0f));
    draw->ChannelsMerge();
    ImGui::SetCursorPosY(bottom + px(12.0f));
  };
  // A row is a name on the left and something to set on the right.
  const float rowHeight = px(46.0f), rowLeft = px(kMargin + 16.0f),
              rowRight = width - px(kMargin + 10.0f), comboWidth = px(218.0f);
  const auto rowLabel = [&](const char *label, float controlWidth, float controlHeight) {
    const float top = ImGui::GetCursorPosY();
    ImGui::SetCursorPos(ImVec2(rowLeft, top + (rowHeight - ImGui::GetTextLineHeight()) * 0.5f));
    ImGui::TextUnformatted(label);
    ImGui::SetCursorPos(ImVec2(rowRight - controlWidth, top + (rowHeight - controlHeight) * 0.5f));
    return top + rowHeight;
  };
  const auto comboRow = [&](const char *label, const std::string &value, bool enabled,
                            auto &&items) {
    ImGui::BeginDisabled(!enabled);
    const float next = rowLabel(label, comboWidth, ImGui::GetFrameHeight());
    ImGui::PushID(label);
    ImGui::SetNextItemWidth(comboWidth);
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(10.0f), px(10.0f)));
    const bool open = ImGui::BeginCombo(
        "##Combo", "", ImGuiComboFlags_NoArrowButton | ImGuiComboFlags_HeightLargest);
    ImGui::PopStyleVar();
    if (open) {
      items();
      ImGui::EndCombo();
    }
    const float height = ImGui::GetFrameHeight(), arrow = px(4.0f);
    const ImVec2 textAt(corner.x + px(12.0f), corner.y + px(8.0f));
    draw->PushClipRect(corner, ImVec2(corner.x + comboWidth - px(28.0f), corner.y + height), true);
    draw->AddText(textAt, ImGui::GetColorU32(ImGuiCol_Text), value.c_str());
    draw->PopClipRect();
    const ImVec2 tip(corner.x + comboWidth - px(16.0f), corner.y + height * 0.5f + arrow * 0.5f);
    const ImVec2 chevron[3] = {ImVec2(tip.x - arrow, tip.y - arrow), tip,
                               ImVec2(tip.x + arrow, tip.y - arrow)};
    draw->AddPolyline(chevron, 3, ImGui::GetColorU32(ImGuiCol_TextDisabled), 0, px(1.5f));
    ImGui::PopID();
    ImGui::EndDisabled();
    ImGui::SetCursorPosY(next);
  };

  bool outputChanged = false;
  beginCard();
  comboRow("Capture card",
           m_deviceIdx < 0 ? "No card found" : ToUtf8(m_devices[m_deviceIdx].name), !m_active,
           [&] {
             if (ImGui::IsWindowAppearing())
               RefreshDeviceList();
             for (int i = 0; i < static_cast<int>(m_devices.size()); ++i) {
               ImGui::PushID(i);
               if (ImGui::Selectable(ToUtf8(m_devices[i].name).c_str(), i == m_deviceIdx)) {
                 m_deviceIdx = i;
                 WriteText(L"CaptureDevice", m_devices[i].name);
                 RefreshFormatList();
               }
               ImGui::PopID();
             }
             if (m_devices.empty())
               ImGui::TextDisabled("Nothing is plugged in");
           });
  if (m_usb == 2) {
    ImGui::SetCursorPosX(rowLeft);
    ImGui::PushTextWrapPos(rowRight);
    ImGui::PushStyleColor(ImGuiCol_Text, kWarning);
    ImGui::TextUnformatted("This card runs at USB 2.0 speed, too slow for 3D in full resolution.");
    ImGui::PopStyleColor();
    ImGui::PopTextWrapPos();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + px(4.0f));
  }
  comboRow("Output", OutputModeName(m_outputMode), true, [&] {
    if (ImGui::IsWindowAppearing()) {
      m_leiaInstalled = LeiaWeaver::RuntimeInstalled();
      m_xrInstalled = DisplayXr::RuntimeInstalled();
    }
    for (const OutputMode mode : kOutputs) {
      if (mode == OutputMode::SideBySide)
        ImGui::TextDisabled("Glasses, 3D TVs and monitors");
      if (mode == OutputMode::LeiaSR)
        ImGui::TextDisabled("Glasses-free displays");
      const std::string name =
          std::string(OutputModeName(mode)) + (Installed(mode) ? "" : " (not installed)");
      if (ImGui::Selectable(name.c_str(), mode == m_outputMode,
                            Installed(mode) ? 0 : ImGuiSelectableFlags_Disabled) &&
          mode != m_outputMode) {
        m_outputMode = mode;
        if (!m_active)
          m_outputDevice.clear(); // of the output before
        outputChanged = true;
      }
    }
  });
  comboRow("Display", m_displays.empty() ? "None" : m_displays[m_displayIdx].name, true, [&] {
    if (ImGui::IsWindowAppearing())
      RefreshDisplayList();
    for (int i = 0; i < static_cast<int>(m_displays.size()); ++i) {
      ImGui::PushID(i);
      if (ImGui::Selectable(m_displays[i].name.c_str(), i == m_displayIdx) && i != m_displayIdx) {
        m_displayIdx = i;
        m_displayId = DisplayKey(m_displays[i]);
        LoadDisplaySettings();
        if (!m_active)
          m_outputDevice.clear();
        outputChanged = true;
      }
      ImGui::PopID();
    }
  });
  const auto toggleRow = [&](const char *label, bool &on) {
    const ImVec2 size(px(40.0f), px(22.0f));
    const float next = rowLabel(label, size.x, size.y);
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    ImGui::PushID(label);
    const bool clicked = ImGui::InvisibleButton("##Toggle", size);
    ImGui::PopID();
    if (clicked)
      on = !on;
    const float radius = size.y * 0.5f;
    draw->AddRectFilled(corner, ImVec2(corner.x + size.x, corner.y + size.y),
                        on ? kAccent
                           : ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_Border
                                                                       : ImGuiCol_FrameBgHovered),
                        radius);
    draw->AddCircleFilled(
        ImVec2(on ? corner.x + size.x - radius : corner.x + radius, corner.y + radius),
        radius - px(3.0f), kText);
    ImGui::SetCursorPosY(next);
    return clicked;
  };
  toggleRow("Swap eyes", m_swapEyes);
  if (toggleRow("Sound", m_playSound)) {
    SaveSettings();
    FollowSoundSwitch();
  }
  if (const std::string problem = m_sound.Problem(); !problem.empty()) {
    ImGui::SetCursorPosX(rowLeft);
    ImGui::PushTextWrapPos(rowRight);
    ImGui::TextDisabled("%s", problem.c_str());
    ImGui::PopTextWrapPos();
  }
  endCard();

  beginCard();
  ImGui::SetCursorPos(ImVec2(rowLeft, ImGui::GetCursorPosY() + px(8.0f)));
  ImGui::TextDisabled("Switch the display while playing");
  for (const int i : {2, 0, 1}) {
    const bool desktop = m_chosenMode[i] == kDesktopMode;
    const bool match = !desktop && !Offered(m_chosenMode[i]);
    comboRow(i == 0   ? "3D 1080p, 24 fps"
             : i == 1 ? "3D 720p, 60 fps"
                      : "2D",
             !match                  ? ModeText(m_chosenMode[i])
             : !m_screenModes.empty() ? "Auto match"
             : m_lookForDisplay && !m_active ? "Looking for the display"
                                             : "Display not found",
             true,
             [&] {
               // Asking Windows takes long enough to disturb the video.
               if (ImGui::IsWindowAppearing() && !m_active) {
                 if (FindsOwnDisplay(m_outputMode) && m_outputDevice.empty())
                   FindOwnDisplay();
                 RefreshScreenModes();
               }
               if (m_screenModes.empty())
                 ImGui::TextDisabled("The display was not found");
               const auto entry = [&](const std::string &text, bool selected,
                                      const ScreenMode &choice) {
                 if (ImGui::Selectable(text.c_str(), selected)) {
                   m_chosenMode[i] = choice;
                   SaveSettings();
                 }
               };
               entry("Auto match", match, {});
               entry("Same as desktop", desktop, kDesktopMode);
               for (const ScreenMode &mode : m_screenModes)
                 entry(RealModeText(mode, OtherRate(mode)), mode == m_chosenMode[i], mode);
             });
  }
  if (const UINT other = m_active && m_activeMode.milliHz != 0 ? OtherRate(m_activeMode) : 0) {
    ImGui::SetCursorPosX(rowLeft);
    ImGui::TextDisabled("This display runs at %.3f Hz instead of %.3f", other / 1000.0,
                        m_activeMode.milliHz / 1000.0);
  }
  endCard();

  // Opens and closes a card with settings. One at a time, or the window gets too high.
  const auto fold = [&](const char *closed, const char *open, bool &shown, bool &other) {
    ImGui::SetCursorPosX(px(kMargin + 4.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 0.0f));
    ImGui::TextUnformatted(shown ? open : closed);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (ImGui::IsItemHovered())
      ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (ImGui::IsItemClicked()) {
      shown = !shown;
      other = false;
    }
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + px(4.0f));
  };
  const auto choiceRow = [&](const char *label, const auto &names, int &choice) {
    bool changed = false;
    comboRow(label, names[choice], true, [&] {
      for (int i = 0; i < static_cast<int>(std::size(names)); ++i)
        if (ImGui::Selectable(names[i], i == choice)) {
          choice = i;
          changed = true;
        }
    });
    return changed;
  };
  fold("Recording", "Hide recording", m_showRecording, m_showAdvanced);
  if (m_showRecording) {
    beginCard();
    int format = static_cast<int>(m_record.format), codec = !m_record.hevc, files = m_record.oneFile;
    bool changed = choiceRow("3D format", kRecordFormats, format);
    changed = choiceRow("Video", kRecordCodecs, codec) || changed;
    changed = choiceRow("Signal changes", kRecordFiles, files) || changed;
    changed = toggleRow("Only record 3D", m_record.only3D) || changed;
    if (changed) {
      m_record.format = static_cast<RecordFormat>(format);
      m_record.hevc = codec == 0;
      m_record.oneFile = files == 1;
      SaveSettings();
    }
    endCard();
  }
  fold("Advanced", "Hide advanced", m_showAdvanced, m_showRecording);
  if (m_showAdvanced) {
    beginCard();
    comboRow("Capture format",
             m_formatIdx < 0 ? "Automatic" : m_formats[m_formatIdx].name, !m_active, [&] {
               if (ImGui::Selectable("Automatic", m_formatIdx < 0))
                 m_formatIdx = -1;
               for (int i = 0; i < static_cast<int>(m_formats.size()); ++i) {
                 ImGui::PushID(i);
                 if (ImGui::Selectable(m_formats[i].name.c_str(), i == m_formatIdx))
                   m_formatIdx = i;
                 ImGui::PopID();
               }
             });
    comboRow("Input type", kInputChoices[m_inputChoice].name, true, [&] {
      for (int i = 0; i < static_cast<int>(std::size(kInputChoices)); ++i)
        if (ImGui::Selectable(kInputChoices[i].name, i == m_inputChoice)) {
          m_inputChoice = i;
          m_override = false;
        }
    });
    comboRow("Edge at the band", kEdgeChoices[m_edgeChoice], true, [&] {
      for (int i = 0; i < static_cast<int>(std::size(kEdgeChoices)); ++i)
        if (ImGui::Selectable(kEdgeChoices[i], i == m_edgeChoice))
          m_edgeChoice = i;
    });
    if (choiceRow("Blend for even motion", kBlendChoices, m_blendChoice))
      SaveSettings();
    if (choiceRow("Sound offset", kSoundOffsets, m_soundOffset))
      SaveSettings();
    if (choiceRow("Overlay pop-out", kPopOuts, m_popOut))
      SaveSettings();
    if (toggleRow("Debug log", m_debugLog)) {
      if (!SetLogging(m_debugLog))
        m_debugLog = false;
      SaveSettings();
    }
    endCard();
  }

  if (!m_canSave) {
    ImGui::SetCursorPosX(px(kMargin + 4.0f));
    ImGui::PushTextWrapPos(px(kSettingsWidth - kMargin));
    ImGui::TextUnformatted("Nothing can be saved in this folder. Move the program to one that "
                           "you can write to.");
    ImGui::PopTextWrapPos();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + px(6.0f));
  }
  ImGui::SetCursorPosX(px(kMargin));
  const float gap = px(10.0f), wide = width - 2.0f * px(kMargin);
  const auto button = [&](const char *label, ImU32 color, ImU32 hovered, bool enabled) {
    ImGui::BeginDisabled(!enabled);
    ImGui::PushStyleColor(ImGuiCol_Button, color);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hovered);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, hovered);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, px(12.0f));
    ImGui::PushFont(m_boldFont, 17.0f);
    const bool pressed =
        ImGui::Button(label, ImVec2(m_active ? (wide - gap) * 0.5f : wide, px(46.0f)));
    ImGui::PopFont();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
    ImGui::EndDisabled();
    return pressed;
  };
  const bool clicked = button(m_active ? "Stop" : "Start", m_active ? kStop : kAccent,
                              m_active ? kStopHover : kAccentHover, m_active || m_deviceIdx >= 0);
  if (m_active) {
    ImGui::SameLine(0.0f, gap);
    if (button(m_recorder.Recording() ? "Stop recording" : "Record", kAccent, kAccentHover,
               !m_recorder.Saving()))
      ToggleRecording();
  }

  const char *keys = "1   2D / 3D       2   Overlay       3   Record       Esc   Stop";
  ImGui::PushFont(nullptr, 13.0f);
  ImGui::SetCursorPosX((width - ImGui::CalcTextSize(keys).x) * 0.5f);
  ImGui::TextDisabled("%s", keys);
  ImGui::PopFont();
  const int height = static_cast<int>(ImGui::GetCursorPosY() + px(6.0f));
  ImGui::End();

  if (outputChanged) {
    SaveSettings();
    ResetDrawAhead();
    if (m_active && !FindsOwnDisplay(m_outputMode) && !OnCardOfDisplay()) {
      Stop();
      m_start = true;
    } else if (m_active) {
      RestartOutput();
    }
    RefreshScreenModes();
    m_lookForDisplay = true;
  }
  if (clicked && m_active)
    Stop();
  else if (clicked)
    m_start = true;
  return height;
}

// The name, and the buttons that a normal title bar would have.
void App::RenderHeader() {
  const auto px = [this](float size) { return std::round(size * m_scale); };
  ImDrawList *draw = ImGui::GetWindowDrawList();
  const float height = px(kHeaderHeight), middle = height * 0.5f;

  const float left = px(kMargin), logo = px(kLogoSize), logoTop = std::round(middle - logo * 0.5f);
  if (m_logo)
    draw->AddImage(reinterpret_cast<ImTextureID>(m_logo.Get()), ImVec2(left, logoTop),
                   ImVec2(left + logo, logoTop + logo));
  ImGui::PushFont(m_boldFont, 16.0f);
  ImGui::SetCursorPos(ImVec2(left + logo + px(10.0f), middle - ImGui::GetTextLineHeight() * 0.5f));
  ImGui::TextUnformatted("3DConsoleBridge");
  ImGui::PopFont();
  ImGui::SameLine(0.0f, px(8.0f));
  ImGui::PushFont(nullptr, 13.0f);
  ImGui::SetCursorPosY(middle - ImGui::GetTextLineHeight() * 0.5f + px(1.0f));
  ImGui::TextDisabled("NTM-3D (v" APP_VERSION ")");
  ImGui::PopFont();

  const float size = px(32.0f);
  for (int i = 0; i < 2; ++i) {
    const bool close = i == 1;
    const ImVec2 corner(px(kSettingsWidth) - px(10.0f) - size * (2 - i), middle - size * 0.5f);
    ImGui::SetCursorPos(corner);
    if (ImGui::InvisibleButton(close ? "##Close" : "##Minimize", ImVec2(size, size))) {
      if (close)
        m_running = false;
      else
        ShowWindow(m_hwndSettings, SW_MINIMIZE);
    }
    const bool hovered = ImGui::IsItemHovered();
    if (hovered)
      draw->AddRectFilled(corner, ImVec2(corner.x + size, corner.y + size),
                          close ? kStop : ImGui::GetColorU32(ImGuiCol_FrameBg), px(8.0f));
    const ImVec2 center(corner.x + size * 0.5f, middle);
    const float arm = px(5.0f);
    const ImU32 color = hovered ? kText : kMuted;
    if (close)
      draw->AddLine(ImVec2(center.x - arm, center.y - arm), ImVec2(center.x + arm, center.y + arm),
                    color, px(1.5f));
    draw->AddLine(ImVec2(center.x - arm, center.y + (close ? arm : 0.0f)),
                  ImVec2(center.x + arm, center.y - (close ? arm : 0.0f)), color, px(1.5f));
  }
  ImGui::SetCursorPosY(height);
}

// What is being received right now.
void App::RenderStatus() {
  const auto px = [this](float size) { return std::round(size * m_scale); };
  ImDrawList *draw = ImGui::GetWindowDrawList();
  const std::string recording = RecordingText();
  const float line = px(22.0f), top = ImGui::GetCursorPosY(),
              height = px(m_active ? 98.0f : 76.0f) +
                       (recording.empty()                              ? 0.0f
                        : recording.find('\n') == std::string::npos ? line
                                                                       : line * 2.0f);
  const ImVec2 from(px(kMargin), top), to(px(kSettingsWidth - kMargin), top + height);
  const StereoLayout layout = CurrentLayout();
  const bool stereo = m_active && m_frame && layout != StereoLayout::Mono;
  draw->AddRectFilled(from, to, stereo ? IM_COL32(20, 44, 58, 255) : kCard, px(12.0f));
  draw->AddRect(from, to, stereo ? IM_COL32(38, 110, 134, 255) : kOutline, px(12.0f));

  std::string title, detail;
  if (!m_active) {
    title = m_deviceIdx < 0 ? "No capture card" : "Ready";
    detail = m_deviceIdx < 0 ? "Plug it in" : "2D and 3D switch by themselves";
  } else if (WaitingForCard()) {
    title = "Waiting for the card";
    detail = m_cardGone            ? "It is disconnected"
             : m_troubleSec != 0.0 ? "Another program may be using it"
                                   : m_openFormat.name;
  } else if (m_capture->NoSignal()) {
    title = "No signal";
    detail = "Waiting for the console";
  } else {
    title = (stereo ? "3D" : "2D") + ResolutionText();
    char text[96];
    char rate[32] = "measuring the frame rate";
    if (Matching())
      snprintf(rate, sizeof(rate), "auto matching...");
    else if (const double fps = m_capture->MeasuredFps())
      snprintf(rate, sizeof(rate), "%.3f fps", fps);
    snprintf(text, sizeof(text), "%s%s%s",
             layout == StereoLayout::FramePacking   ? "Frame packing, "
             : layout == StereoLayout::SideBySide   ? "Side by side, "
             : layout == StereoLayout::TopAndBottom ? "Top and bottom, "
                                                    : "",
             rate, m_override ? " (key 1)" : "");
    detail = text;
  }
  const float left = px(kMargin + 16.0f);
  ImGui::PushFont(m_boldFont, 21.0f);
  ImGui::SetCursorPos(ImVec2(left, top + px(13.0f)));
  ImGui::TextUnformatted(title.c_str());
  ImGui::PopFont();
  ImGui::SetCursorPos(ImVec2(left, top + px(43.0f)));
  ImGui::TextDisabled("%s", detail.c_str());
  if (m_active) {
    ImGui::SetCursorPos(ImVec2(left, top + px(65.0f)));
    ImGui::TextDisabled("%s %s", OutputModeName(m_outputMode), m_outputVersion.c_str());
  }
  if (!recording.empty()) {
    ImGui::SetCursorPos(ImVec2(left, top + px(m_active ? 87.0f : 65.0f)));
    ImGui::TextUnformatted(recording.c_str());
  }
  ImGui::SetCursorPosY(top + height + px(12.0f));
}

// The lines of one eye, which is what people call the resolution: " 720p". Empty until the
// card is sure about it.
std::string App::ResolutionText() const {
  if (!m_frame)
    return "";
  UINT width = m_frame->width, lines = m_frame->height;
  if (IsFramePackedSize(width, lines) || IsFullTopAndBottomSize(width, lines))
    return width == 1280 ? " 720p" : " 1080p";
  // The card may capture it in another size.
  if (m_signal.Answers() && !m_signal.GetSettled(width, lines))
    return "";
  if (IsFramePackedSize(width, lines))
    return width == 1280 ? " 720p" : " 1080p";
  return " " + std::to_string(lines) + "p";
}

// What the console sends and how it is read.
std::string App::FormatText() const {
  switch (CurrentLayout()) {
  case StereoLayout::FramePacking: return "3D" + ResolutionText() + " (FP)";
  case StereoLayout::SideBySide:   return "3D" + ResolutionText() + " (SBS)";
  case StereoLayout::TopAndBottom: return "3D" + ResolutionText() + " (TAB)";
  default:                         return "2D" + ResolutionText();
  }
}

void App::RenderOverlay() {
  if (!m_overlayRTV)
    return;
  ImGui::SetCurrentContext(m_overlayContext);
  ImGui::GetIO().DisplaySize = ImVec2(float(kOverlayWidth), float(kOverlayHeight));
  ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
  ImGui_ImplDX11_NewFrame();
  ImGui::NewFrame();

  std::string text;
  const auto line = [&](const char *name, const char *format, auto... values) {
    char value[64];
    snprintf(value, sizeof(value), format, values...);
    char full[96];
    snprintf(full, sizeof(full), "%s%-18s%.14s", text.empty() ? "" : "\n", name, value);
    text += full;
  };
  // "-" without a signal, and "measuring" until a value can be relied on.
  const bool waiting = WaitingForCard(), noSignal = waiting || m_capture->NoSignal();
  const bool measuring = NowSec() < m_settledSec;
  const auto measured = [&](const char *name, const char *format, double value) {
    if (noSignal)
      line(name, "-");
    else if (value > 0.0 && !measuring)
      line(name, format, value);
    else
      line(name, "measuring");
  };
  line("Capture", "%s", waiting    ? "waiting"
                        : noSignal ? "no signal"
                                   : FormatText().c_str());
  // What the console sends. The card may capture it in another size.
  UINT width = m_frame ? m_frame->width : 0, height = m_frame ? m_frame->height : 0;
  const bool known = m_signal.Answers() ? m_signal.GetSettled(width, height) : width != 0;
  if (known && !noSignal)
    line("Frame size", "%u x %u", width, height);
  else
    measured("Frame size", "", 0.0);
  measured("Frame rate", "%.3f fps", m_capture->MeasuredFps());
  line("Display", "%ld x %ld", m_outputRect.right - m_outputRect.left,
       m_outputRect.bottom - m_outputRect.top);
  if (const double length = RefreshLength())
    line("Refresh rate", "%.3f Hz", 1.0 / length);
  else
    line("Refresh rate", "measuring");
  line("Output", "%s", m_outputMode == OutputMode::SideBySide         ? "Full SBS"
                       : m_outputMode == OutputMode::HalfSideBySide   ? "Half SBS"
                       : m_outputMode == OutputMode::TopAndBottom     ? "Full TAB"
                       : m_outputMode == OutputMode::HalfTopAndBottom ? "Half TAB"
                       : m_outputMode == OutputMode::ColumnInterlaced ? "Col Interlaced"
                       : m_outputMode == OutputMode::Anaglyph         ? "Anaglyph"
                                                                      : OutputModeName(m_outputMode));
  if (!m_outputVersion.empty())
    line("Runtime", "%s", m_outputVersion.c_str());
  line("Blending", m_blend ? "on" : "off");
  measured("Latency", "%.1f ms", m_latencyMs);
  if (noSignal && m_playSound)
    line("Sound latency", "-");
  else if (m_playSound && m_sound.Delay() > 0.0)
    measured("Sound latency", "%.1f ms", m_sound.Delay() * 1000.0);
  else
    line("Sound latency", m_playSound ? "no sound" : "off");
  const auto count = [&](const char *name, UINT32 value) {
    if (measuring && !noSignal && value == 0)
      line(name, "measuring");
    else
      line(name, "%u", value);
  };
  count("Lost frames", m_lost);
  count("Skipped frames", m_skipped);
  count("Uneven frames", m_uneven);
  count("Missed refreshes", m_missedRefreshes);
  if (m_recorder.Recording()) {
    const Recorder::Status status = m_recorder.GetStatus();
    line("Recording", "%s", status.waiting ? "paused" : TimeText(status.seconds).c_str());
    line("Lost in recording", "%u", status.lost);
  }

  ImDrawList *list = ImGui::GetForegroundDrawList();
  if (const std::string message = OverlayMessage(); !message.empty()) {
    const float textSize = ImGui::GetFontSize() * 2.0f;
    const ImVec2 extent = ImGui::GetFont()->CalcTextSizeA(textSize, FLT_MAX, 0.0f, message.c_str());
    const ImVec2 at((kOverlayWidth - extent.x) * 0.5f, (kOverlayHeight - extent.y) * 0.5f);
    list->AddRectFilled(ImVec2(at.x - 36.0f, at.y - 24.0f),
                        ImVec2(at.x + extent.x + 36.0f, at.y + extent.y + 24.0f),
                        IM_COL32(0, 0, 0, 190), 12.0f);
    list->AddText(ImGui::GetFont(), textSize, at, IM_COL32_WHITE, message.c_str());
  }
  // Always as wide as the longest line can get, see line().
  const ImVec2 size(ImGui::CalcTextSize("0").x * (18 + 14), ImGui::CalcTextSize(text.c_str()).y);
  const ImVec2 corner(float(kOverlayWidth) - size.x - 64.0f, 40.0f);
  if (m_showOverlay) {
    list->AddRectFilled(corner, ImVec2(corner.x + size.x + 24.0f, corner.y + size.y + 24.0f),
                        IM_COL32(0, 0, 0, 150), 6.0f);
    list->AddText(ImVec2(corner.x + 12.0f, corner.y + 12.0f), IM_COL32_WHITE, text.c_str());
  }
  ImGui::Render();

  const float clear[4] = {};
  ID3D11DeviceContext *context = m_renderer->Context();
  context->ClearRenderTargetView(m_overlayRTV.Get(), clear);
  context->OMSetRenderTargets(1, m_overlayRTV.GetAddressOf(), nullptr);
  ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
  context->OMSetRenderTargets(0, nullptr, nullptr);
}

// Windows -----------------------------------------------------------------------------

bool App::HandleKey(WPARAM key) {
  switch (key) {
  case '1':
    m_override = !m_override;
    return true;
  case '2':
    m_showOverlay = !m_showOverlay;
    return true;
  case '3':
    ToggleRecording();
    return true;
  case VK_ESCAPE:
    Stop();
    return true;
  }
  return false;
}

LRESULT CALLBACK App::SettingsWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  if (g_app && msg == WM_KEYDOWN && g_app->HandleKey(wParam))
    return 0;
  if (g_app && g_app->m_settingsContext) {
    ImGui::SetCurrentContext(g_app->m_settingsContext);
    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam))
      return TRUE;
  }

  switch (msg) {
  case WM_EXITSIZEMOVE: {
    RECT rc;
    if (GetWindowRect(hWnd, &rc)) {
      WriteDword(L"SettingsWindowX", static_cast<DWORD>(rc.left));
      WriteDword(L"SettingsWindowY", static_cast<DWORD>(rc.top));
    }
    return 0;
  }
  case WM_NCHITTEST: {
    const LRESULT hit = DefWindowProcW(hWnd, msg, wParam, lParam);
    if (hit == HTCLIENT) {
      POINT pt;
      RECT rc;
      GetCursorPos(&pt);
      ScreenToClient(hWnd, &pt);
      GetClientRect(hWnd, &rc);
      const float scale = g_app ? g_app->m_scale : 1.0f; // the header, without its buttons
      if (pt.y < kHeaderHeight * scale && pt.x < rc.right - 88.0f * scale)
        return HTCAPTION;
    }
    return hit;
  }
  case WM_DISPLAYCHANGE:
    if (g_app) {
      g_app->m_displaysChangedSec = NowSec();
      g_app->m_reopenSoundSec = NowSec() + 2.0; // when the display's speaker is ready again
    }
    return 0;
  case WM_DPICHANGED:
    if (g_app && g_app->m_settingsContext) {
      const RECT &rc = *reinterpret_cast<const RECT *>(lParam);
      SetWindowPos(hWnd, nullptr, rc.left, rc.top, 0, 0,
                   SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
      g_app->m_scale = LOWORD(wParam) / 96.0f;
      g_app->ApplyStyle();
      g_app->m_settingsHeight = 0; // sizes the window again
    }
    return 0;
  case WM_DEVICECHANGE:
    if (g_app)
      g_app->m_devicesChangedSec = NowSec();
    break;
  case WM_CLOSE:
    if (g_app)
      g_app->m_running = false;
    return 0;
  }
  return DefWindowProcW(hWnd, msg, wParam, lParam);
}

LRESULT CALLBACK App::OutputWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
  case WM_KEYDOWN:
    if (g_app && g_app->HandleKey(wParam))
      return 0;
    break;
  case WM_CLOSE:
    if (g_app)
      g_app->Stop();
    return 0;
  case WM_SETCURSOR:
    if (g_app && !g_app->m_pointerShown) {
      SetCursor(nullptr);
      return TRUE;
    }
    break;
  case WM_WINDOWPOSCHANGING:
    // On scaled displays the SR service resizes this window to a wrong size
    // shortly after it starts. The picture has to stay on physical pixels.
    if (g_app) {
      auto *pos = reinterpret_cast<WINDOWPOS *>(lParam);
      const RECT &rc = g_app->m_outputRect;
      pos->x = rc.left;
      pos->y = rc.top;
      pos->cx = rc.right - rc.left;
      pos->cy = rc.bottom - rc.top;
      return 0;
    }
    break;
  }
  return DefWindowProcW(hWnd, msg, wParam, lParam);
}
