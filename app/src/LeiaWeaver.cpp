#include "LeiaWeaver.h"

#ifdef HAVE_LEIASR

#include "Log.h"

#include "sr/sense/core/inputstream.h"
#include "sr/sense/system/systemsense.h"
#include "sr/utility/exception.h"
#include "sr/weaver/dx11weaver.h"
#include "sr/world/display/display.h"

// The current SDK. It needs the runtime to have LeiaSR_runtime.dll. The runtimes that
// came with displays before that only know the interface above.
#include "sr/sr.h"
#include "sr/sr_dx11.h"

namespace {
void SR_CALL OnSystemEvent(const SrSystemEvent *event, void *contextLost) {
  if (event && event->eventType == SR_EVENT_TYPE_CONTEXT_INVALID)
    *static_cast<std::atomic<bool> *>(contextLost) = true;
}

class EventListener final : public SR::SystemEventListener {
public:
  SR::InputStream<SR::SystemEventStream> stream;
  std::atomic<bool> contextLost{false};

  void accept(const SR::SystemEvent &event) override {
    if (event.eventType == SR_eventType::ContextInvalid)
      contextLost = true;
  }
};
} // namespace

struct LeiaWeaver::Impl {
  // The current interface. `instance` is null while the old one is used.
  SrInstance instance = nullptr;
  SrDisplay display = nullptr;
  SrSystemMonitor monitor = nullptr;
  SrWeaver currentWeaver = nullptr;
  std::unique_ptr<std::atomic<bool>> instanceLost;

  // The old one
  SR::SRContext *context = nullptr;
  SR::IDX11Weaver1 *weaver = nullptr;
  std::unique_ptr<EventListener> listener;
  bool contextInitialized = false;
  UINT viewWidth = 0;
  UINT viewHeight = 0;
  std::string version;

  SrResult CreateInstance() {
    SrInstanceCreateInfo info = {};
    info.lensPreference = SR_TRUE;
    info.applicationName = "3DConsoleBridge";
    const SrResult result = srCreateInstance(&info, &instance);
    if (SR_FAILED(result))
      instance = nullptr;
    return result;
  }

  bool Connect(ULONGLONG deadline) {
    while (!instance && SR_FAILED(CreateInstance())) {
      if (GetTickCount64() > deadline)
        return false; // the service isn't running
      Sleep(100);
    }
    char text[96] = {};
    srGetRuntimeVersion(instance, text, sizeof(text));
    version = text;
    SrDisplayCreateInfo displayInfo = {};
    while (true) {
      SrBool32 valid = SR_FALSE;
      SrRecti area = {};
      int32_t width = 0, height = 0;
      if (!display && SR_FAILED(srCreateDisplay(instance, &displayInfo, &display)))
        display = nullptr;
      if (display && SR_SUCCEEDED(srDisplayIsValid(display, &valid)) && valid &&
          SR_SUCCEEDED(srDisplayGetLocation(display, &area)) && area.right > area.left &&
          SR_SUCCEEDED(srDisplayGetRecommendedTextureSize(display, &width, &height))) {
        viewWidth = width / 2; // it is for both views
        viewHeight = height;
        break;
      }
      if (GetTickCount64() > deadline)
        return false;
      Sleep(100);
    }
    instanceLost = std::make_unique<std::atomic<bool>>(false);
    SrSystemMonitorCreateInfo monitorInfo = {};
    if (SR_SUCCEEDED(srCreateSystemMonitor(instance, &monitorInfo, &monitor)))
      srSystemMonitorAddCallback(monitor, OnSystemEvent, instanceLost.get());
    return true;
  }
};

// The SR DLLs are delay-loaded. Calling into a missing one raises an exception
// that C++ can't catch, so look for them first.
static bool OldRuntimeInstalled() {
  for (const wchar_t *name : {L"SimulatedRealityCore.dll", L"SimulatedRealityDirectX.dll"}) {
    HMODULE module = LoadLibraryW(name);
    if (!module)
      return false;
    FreeLibrary(module);
  }
  return true;
}

static std::string OldRuntimeVersion() {
  std::string version = "unknown";
  if (HMODULE module = LoadLibraryW(L"SimulatedReality.dll")) {
    const auto get = reinterpret_cast<const char *(*)()>(
        reinterpret_cast<void *>(GetProcAddress(module, "getSRPlatformVersion")));
    if (get)
      version = get();
    FreeLibrary(module);
  }
  return version;
}

bool LeiaWeaver::RuntimeInstalled() {
  HKEY key;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Leia\\LeiaSR\\1", 0, KEY_READ, &key) ==
      ERROR_SUCCESS) {
    RegCloseKey(key);
    return true;
  }
  return OldRuntimeInstalled();
}

bool LeiaWeaver::Initialize(double timeoutSeconds) {
  if (m_impl->instance || m_impl->context)
    return true;

  const ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(timeoutSeconds * 1000);
  Log("LeiaSR: connecting");
  if (m_impl->CreateInstance() != SR_ERROR_API_VERSION_UNSUPPORTED &&
      GetModuleHandleW(L"LeiaSR_runtime.dll")) {
    if (m_impl->Connect(deadline))
      return true;
    Shutdown();
    return false;
  }
  if (const char *reason = srGetLastLoaderError())
    Log("LeiaSR: %s Using the interface of 1.34", reason);
  if (!OldRuntimeInstalled())
    return false;
  try {
    while (true) {
      try {
        if (!m_impl->context)
          m_impl->context = SR::SRContext::create();
      } catch (SR::ServerNotAvailableException &) {
        // The service is still starting.
      }
      if (m_impl->context) {
        SR::Display *display = SR::Display::create(*m_impl->context);
        const SR_recti area = display ? display->getLocation() : SR_recti{};
        if (area.right != area.left && area.bottom != area.top) {
          m_impl->viewWidth = display->getRecommendedViewsTextureWidth();
          m_impl->viewHeight = display->getRecommendedViewsTextureHeight();
          break;
        }
      }
      if (GetTickCount64() > deadline) {
        Shutdown();
        return false;
      }
      Sleep(100);
    }
    m_impl->version = OldRuntimeVersion();
    m_impl->listener = std::make_unique<EventListener>();
    m_impl->listener->stream.set(SR::SystemSense::create(*m_impl->context)
                                     ->openSystemEventStream(m_impl->listener.get()));
  } catch (...) {
    Shutdown();
    return false;
  }
  return true;
}

void LeiaWeaver::Shutdown() {
  if (m_impl->instance) {
    srDestroyWeaver(m_impl->currentWeaver);
    srDestroySystemMonitor(m_impl->monitor);
    srDestroyDisplay(m_impl->display);
    srDestroyInstance(m_impl->instance);
  }
  try {
    if (m_impl->weaver)
      m_impl->weaver->destroy();
    m_impl->listener.reset();
    if (m_impl->context)
      SR::SRContext::deleteSRContext(m_impl->context);
  } catch (...) {
  }
  *m_impl = Impl{};
}

bool LeiaWeaver::GetDisplayRect(RECT &rect) {
  if (m_impl->instance) {
    SrRecti area = {};
    if (SR_FAILED(srDisplayGetLocation(m_impl->display, &area)))
      return false;
    rect = {static_cast<LONG>(area.left), static_cast<LONG>(area.top),
            static_cast<LONG>(area.right), static_cast<LONG>(area.bottom)};
    return true;
  }
  if (!m_impl->context)
    return false;
  try {
    SR::Display *display = SR::Display::create(*m_impl->context);
    if (!display)
      return false;
    const SR_recti area = display->getLocation();
    rect = {static_cast<LONG>(area.left), static_cast<LONG>(area.top),
            static_cast<LONG>(area.right), static_cast<LONG>(area.bottom)};
    return true;
  } catch (...) {
    return false;
  }
}

bool LeiaWeaver::CreateForWindow(HWND hwnd, ID3D11DeviceContext *context,
                                 ID3D11ShaderResourceView *sideBySide) {
  if (m_impl->instance) {
    SrWeaverCreateInfoDX11 info = {};
    info.d3d11Context = context;
    info.window = hwnd;
    return SR_SUCCEEDED(srCreateWeaverDX11(m_impl->instance, &info, &m_impl->currentWeaver)) &&
           SR_SUCCEEDED(srWeaverSetInputTextureDX11(m_impl->currentWeaver, sideBySide,
                                                    m_impl->viewWidth * 2, m_impl->viewHeight,
                                                    DXGI_FORMAT_R8G8B8A8_UNORM)) &&
           SR_SUCCEEDED(srInitialize(m_impl->instance));
  }
  if (!m_impl->context)
    return false;
  try {
    if (SR::CreateDX11Weaver(m_impl->context, context, hwnd, &m_impl->weaver) !=
        WeaverErrorCode::WeaverSuccess)
      return false;
    m_impl->weaver->setInputViewTexture(sideBySide, m_impl->viewWidth, m_impl->viewHeight,
                                        DXGI_FORMAT_R8G8B8A8_UNORM);
    // Has to come after the weaver exists, or eye tracking never reaches it.
    if (!m_impl->contextInitialized) {
      m_impl->context->initialize();
      m_impl->contextInitialized = true;
    }
    return true;
  } catch (...) {
    return false;
  }
}

bool LeiaWeaver::Weave() {
  if (m_impl->instance)
    return SR_SUCCEEDED(srWeaverWeave(m_impl->currentWeaver));
  if (!m_impl->weaver)
    return false;
  try {
    m_impl->weaver->weave();
    return true;
  } catch (...) {
    return false;
  }
}

bool LeiaWeaver::ContextLost() const {
  return m_impl->instance ? m_impl->instanceLost && *m_impl->instanceLost
                          : m_impl->listener && m_impl->listener->contextLost;
}

#else // !HAVE_LEIASR

struct LeiaWeaver::Impl {
  UINT viewWidth = 0;
  UINT viewHeight = 0;
  std::string version;
};
bool LeiaWeaver::RuntimeInstalled() { return false; }
bool LeiaWeaver::Initialize(double) { return false; }
void LeiaWeaver::Shutdown() {}
bool LeiaWeaver::GetDisplayRect(RECT &) { return false; }
bool LeiaWeaver::CreateForWindow(HWND, ID3D11DeviceContext *, ID3D11ShaderResourceView *) {
  return false;
}
bool LeiaWeaver::Weave() { return false; }
bool LeiaWeaver::ContextLost() const { return false; }

#endif

LeiaWeaver::LeiaWeaver() : m_impl(std::make_unique<Impl>()) {}
LeiaWeaver::~LeiaWeaver() { Shutdown(); }
UINT LeiaWeaver::ViewWidth() const { return m_impl->viewWidth; }
UINT LeiaWeaver::ViewHeight() const { return m_impl->viewHeight; }
std::string LeiaWeaver::Version() const { return m_impl->version; }
