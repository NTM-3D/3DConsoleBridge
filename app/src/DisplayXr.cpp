#include "DisplayXr.h"

#ifdef HAVE_DISPLAYXR

#include "Log.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>
#include <wrl/client.h>

#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <openxr/XR_DXR_display_info.h>
#include <openxr/XR_DXR_win32_window_binding.h>

using Microsoft::WRL::ComPtr;

namespace {
constexpr XrViewConfigurationType kViews = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;

// The file that leads the OpenXR loader to DisplayXR, empty = not installed.
std::wstring RuntimeFile() {
  wchar_t folder[MAX_PATH] = {};
  DWORD size = sizeof(folder);
  if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\DisplayXR\\Runtime", L"InstallPath",
                   RRF_RT_REG_SZ, nullptr, folder, &size) != ERROR_SUCCESS)
    return {};
  const std::wstring file = std::wstring(folder) + L"\\DisplayXR_win64.json";
  return GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES ? file : L"";
}

bool Ok(XrResult result, const char *what) {
  if (XR_SUCCEEDED(result))
    return true;
  Log("DisplayXR: %s failed (%d)", what, static_cast<int>(result));
  return false;
}
} // namespace

struct DisplayXr::Impl {
  const wchar_t *error = L"";
  std::string runtime;
  XrInstance instance = XR_NULL_HANDLE;
  XrSystemId system = XR_NULL_SYSTEM_ID;
  XrSession session = XR_NULL_HANDLE;
  XrSpace space = XR_NULL_HANDLE;
  XrSwapchain swapchain = XR_NULL_HANDLE;
  std::vector<ComPtr<ID3D11RenderTargetView>> targets;
  RECT rect = {};
  UINT viewWidth = 0;
  UINT viewHeight = 0;

  bool running = false;
  bool lost = false;
  bool inFrame = false; // xrWaitFrame succeeded and xrEndFrame is still to come
  bool drawing = false; // a swapchain image is held
  XrFrameState frame = {XR_TYPE_FRAME_STATE};
  XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};

  void PollEvents() {
    XrEventDataBuffer event = {XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(instance, &event) == XR_SUCCESS) {
      if (event.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
        lost = true;
      } else if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
        const auto &change = *reinterpret_cast<XrEventDataSessionStateChanged *>(&event);
        if (change.state == XR_SESSION_STATE_READY) {
          XrSessionBeginInfo begin = {XR_TYPE_SESSION_BEGIN_INFO};
          begin.primaryViewConfigurationType = kViews;
          running = Ok(xrBeginSession(session, &begin), "xrBeginSession");
        } else if (change.state == XR_SESSION_STATE_STOPPING) {
          xrEndSession(session);
          running = false;
        } else if (change.state == XR_SESSION_STATE_EXITING ||
                   change.state == XR_SESSION_STATE_LOSS_PENDING) {
          running = false;
          lost = true;
        }
      }
      event = {XR_TYPE_EVENT_DATA_BUFFER};
    }
  }

  bool CreateSwapchain(ID3D11Device *device) {
    uint32_t count = 0;
    xrEnumerateSwapchainFormats(session, 0, &count, nullptr);
    std::vector<int64_t> formats(count);
    if (!Ok(xrEnumerateSwapchainFormats(session, count, &count, formats.data()),
            "xrEnumerateSwapchainFormats"))
      return false;
    // Our picture is already sRGB encoded. The runtime decodes an _SRGB image when
    // it reads it, so the bytes are written unconverted, through a UNORM view.
    DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    if (std::find(formats.begin(), formats.end(), format) == formats.end())
      format = DXGI_FORMAT_R8G8B8A8_UNORM;

    XrSwapchainCreateInfo info = {XR_TYPE_SWAPCHAIN_CREATE_INFO};
    info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    info.format = format;
    info.sampleCount = info.faceCount = info.arraySize = info.mipCount = 1;
    info.width = viewWidth * 2;
    info.height = viewHeight;
    if (!Ok(xrCreateSwapchain(session, &info, &swapchain), "xrCreateSwapchain"))
      return false;

    xrEnumerateSwapchainImages(swapchain, 0, &count, nullptr);
    std::vector<XrSwapchainImageD3D11KHR> images(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
    if (!Ok(xrEnumerateSwapchainImages(
                swapchain, count, &count,
                reinterpret_cast<XrSwapchainImageBaseHeader *>(images.data())),
            "xrEnumerateSwapchainImages"))
      return false;
    for (const XrSwapchainImageD3D11KHR &image : images) {
      const CD3D11_RENDER_TARGET_VIEW_DESC desc(D3D11_RTV_DIMENSION_TEXTURE2D,
                                                DXGI_FORMAT_R8G8B8A8_UNORM);
      ComPtr<ID3D11RenderTargetView> target;
      if (FAILED(device->CreateRenderTargetView(image.texture, &desc, &target)))
        return false;
      targets.push_back(target);
    }
    return true;
  }
};

bool DisplayXr::RuntimeInstalled() { return !RuntimeFile().empty(); }

bool DisplayXr::Initialize() {
  if (m_impl->instance)
    return true;
  m_impl->error = L"The DisplayXR runtime is not installed on this PC.\n\nInstall it from "
                  L"https://github.com/DisplayXR/displayxr-runtime/releases, or choose another "
                  L"output.";

  // Otherwise the loader takes the runtime that is active in Windows, which can be the one of a
  // VR headset. Those are not made for this, and one took the whole program down.
  const std::wstring file = RuntimeFile();
  if (file.empty())
    return false;
  char path[MAX_PATH * 3] = {}; // in UTF-8
  WideCharToMultiByte(CP_UTF8, 0, file.c_str(), -1, path, sizeof(path), nullptr, nullptr);
  const XrLoaderInitPropertyValueEXT choice = {"XR_RUNTIME_JSON", path};
  XrLoaderInitInfoPropertiesEXT loader = {XR_TYPE_LOADER_INIT_INFO_PROPERTIES_EXT};
  loader.propertyValueCount = 1;
  loader.propertyValues = &choice;
  PFN_xrInitializeLoaderKHR initialize = nullptr;
  if (!Ok(xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR",
                                reinterpret_cast<PFN_xrVoidFunction *>(&initialize)),
          "xrGetInstanceProcAddr") ||
      !Ok(initialize(reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR *>(&loader)),
          "xrInitializeLoaderKHR"))
    return false;
  Log("DisplayXR: connecting");
  uint32_t count = 0;
  if (!Ok(xrEnumerateInstanceExtensionProperties(nullptr, 0, &count, nullptr),
          "finding the OpenXR runtime"))
    return false;
  std::vector<XrExtensionProperties> available(count, {XR_TYPE_EXTENSION_PROPERTIES});
  xrEnumerateInstanceExtensionProperties(nullptr, count, &count, available.data());
  const char *const wanted[] = {XR_KHR_D3D11_ENABLE_EXTENSION_NAME,
                                XR_DXR_WIN32_WINDOW_BINDING_EXTENSION_NAME,
                                XR_DXR_DISPLAY_INFO_EXTENSION_NAME};
  for (const char *name : wanted)
    if (std::none_of(available.begin(), available.end(), [&](const XrExtensionProperties &e) {
          return strcmp(e.extensionName, name) == 0;
        })) {
      Log("DisplayXR: the runtime has no %s", name);
      m_impl->error = L"The DisplayXR runtime is too old.\n\nInstall the latest one from "
                      L"https://github.com/DisplayXR/displayxr-runtime/releases, or choose another "
                      L"output.";
      return false;
    }

  XrInstanceCreateInfo info = {XR_TYPE_INSTANCE_CREATE_INFO};
  strcpy(info.applicationInfo.applicationName, "3DConsoleBridge");
  info.applicationInfo.applicationVersion = 1;
  info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
  info.enabledExtensionCount = 3;
  info.enabledExtensionNames = wanted;
  if (!Ok(xrCreateInstance(&info, &m_impl->instance), "xrCreateInstance"))
    return false;

  XrInstanceProperties runtime = {XR_TYPE_INSTANCE_PROPERTIES};
  if (XR_SUCCEEDED(xrGetInstanceProperties(m_impl->instance, &runtime)))
    m_impl->runtime = std::to_string(XR_VERSION_MAJOR(runtime.runtimeVersion)) + "." +
                      std::to_string(XR_VERSION_MINOR(runtime.runtimeVersion)) + "." +
                      std::to_string(XR_VERSION_PATCH(runtime.runtimeVersion));

  m_impl->error = L"DisplayXR found no 3D display.";
  XrSystemGetInfo systemInfo = {XR_TYPE_SYSTEM_GET_INFO};
  systemInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY; // what OpenXR calls any viewer
  XrDisplayDesktopInfoDXR desktop = {XR_TYPE_DISPLAY_DESKTOP_INFO_DXR};
  XrDisplayInfoDXR display = {XR_TYPE_DISPLAY_INFO_DXR, &desktop};
  XrSystemProperties properties = {XR_TYPE_SYSTEM_PROPERTIES, &display};
  XrViewConfigurationView views[2] = {{XR_TYPE_VIEW_CONFIGURATION_VIEW},
                                      {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
  if (!Ok(xrGetSystem(m_impl->instance, &systemInfo, &m_impl->system), "xrGetSystem") ||
      !Ok(xrGetSystemProperties(m_impl->instance, m_impl->system, &properties),
          "xrGetSystemProperties") ||
      !Ok(xrEnumerateViewConfigurationViews(m_impl->instance, m_impl->system, kViews, 2, &count,
                                            views),
          "xrEnumerateViewConfigurationViews") ||
      desktop.desktopRect.extent.width <= 0) {
    Shutdown();
    return false;
  }
  const XrRect2Di &area = desktop.desktopRect;
  m_impl->rect = {area.offset.x, area.offset.y, area.offset.x + area.extent.width,
                  area.offset.y + area.extent.height};
  m_impl->viewWidth = views[0].recommendedImageRectWidth;
  m_impl->viewHeight = views[0].recommendedImageRectHeight;
  Log("DisplayXR: %s at %d,%d, %dx%d, views %ux%u", properties.systemName, area.offset.x,
      area.offset.y, area.extent.width, area.extent.height, m_impl->viewWidth,
      m_impl->viewHeight);
  return true;
}

bool DisplayXr::CreateForWindow(HWND hwnd, ID3D11Device *device) {
  m_impl->error = L"DisplayXR could not use the output window.";
  PFN_xrGetD3D11GraphicsRequirementsKHR getRequirements = nullptr;
  XrGraphicsRequirementsD3D11KHR requirements = {XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
  if (!Ok(xrGetInstanceProcAddr(m_impl->instance, "xrGetD3D11GraphicsRequirementsKHR",
                                reinterpret_cast<PFN_xrVoidFunction *>(&getRequirements)),
          "xrGetInstanceProcAddr") ||
      !Ok(getRequirements(m_impl->instance, m_impl->system, &requirements),
          "xrGetD3D11GraphicsRequirementsKHR"))
    return false;

  XrWin32WindowBindingCreateInfoDXR window = {XR_TYPE_WIN32_WINDOW_BINDING_CREATE_INFO_DXR};
  window.windowHandle = hwnd;
  XrGraphicsBindingD3D11KHR graphics = {XR_TYPE_GRAPHICS_BINDING_D3D11_KHR, &window, device};
  XrSessionCreateInfo info = {XR_TYPE_SESSION_CREATE_INFO, &graphics};
  info.systemId = m_impl->system;
  if (!Ok(xrCreateSession(m_impl->instance, &info, &m_impl->session), "xrCreateSession"))
    return false;

  XrReferenceSpaceCreateInfo space = {XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
  space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
  space.poseInReferenceSpace.orientation.w = 1.0f;
  if (!Ok(xrCreateReferenceSpace(m_impl->session, &space, &m_impl->space),
          "xrCreateReferenceSpace") ||
      !m_impl->CreateSwapchain(device))
    return false;

  // Mode 0 is 2D, mode 1 the 3D mode of the display.
  PFN_xrRequestDisplayRenderingModeDXR requestMode = nullptr;
  if (XR_SUCCEEDED(xrGetInstanceProcAddr(m_impl->instance, "xrRequestDisplayRenderingModeDXR",
                                         reinterpret_cast<PFN_xrVoidFunction *>(&requestMode))))
    Ok(requestMode(m_impl->session, 1), "switching the display to 3D");
  return true;
}

void DisplayXr::Shutdown() {
  if (m_impl->inFrame)
    EndFrame();
  m_impl->targets.clear();
  if (m_impl->session)
    xrDestroySession(m_impl->session); // also its space and swapchain
  if (m_impl->instance)
    xrDestroyInstance(m_impl->instance);
  const wchar_t *error = m_impl->error;
  *m_impl = Impl{};
  m_impl->error = error;
}

void DisplayXr::WaitFrame() {
  m_impl->PollEvents();
  if (!m_impl->running || m_impl->inFrame) {
    Sleep(5);
    return;
  }
  XrFrameWaitInfo wait = {XR_TYPE_FRAME_WAIT_INFO};
  m_impl->frame = {XR_TYPE_FRAME_STATE};
  XrFrameBeginInfo begin = {XR_TYPE_FRAME_BEGIN_INFO};
  m_impl->inFrame = Ok(xrWaitFrame(m_impl->session, &wait, &m_impl->frame), "xrWaitFrame") &&
                    Ok(xrBeginFrame(m_impl->session, &begin), "xrBeginFrame");
  if (!m_impl->inFrame)
    m_impl->lost = true;
}

ID3D11RenderTargetView *DisplayXr::BeginFrame() {
  if (!m_impl->inFrame || !m_impl->frame.shouldRender)
    return nullptr;
  XrViewLocateInfo locate = {XR_TYPE_VIEW_LOCATE_INFO};
  locate.viewConfigurationType = kViews;
  locate.displayTime = m_impl->frame.predictedDisplayTime;
  locate.space = m_impl->space;
  XrViewState state = {XR_TYPE_VIEW_STATE};
  uint32_t count = 0, index = 0;
  XrSwapchainImageAcquireInfo acquire = {XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
  XrSwapchainImageWaitInfo wait = {XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
  wait.timeout = XR_INFINITE_DURATION;
  if (XR_FAILED(xrLocateViews(m_impl->session, &locate, &state, 2, &count, m_impl->views)) ||
      count != 2 || XR_FAILED(xrAcquireSwapchainImage(m_impl->swapchain, &acquire, &index)))
    return nullptr;
  m_impl->drawing = true;
  return XR_SUCCEEDED(xrWaitSwapchainImage(m_impl->swapchain, &wait))
             ? m_impl->targets[index].Get()
             : nullptr;
}

void DisplayXr::EndFrame() {
  if (!m_impl->inFrame)
    return;
  m_impl->inFrame = false;

  // The views are flat pictures and not a rendered scene, so they are handed over
  // as exactly what the display's viewer should see.
  XrCompositionLayerProjectionView views[2] = {};
  for (int eye = 0; eye < 2; ++eye) {
    views[eye].type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
    views[eye].pose = m_impl->views[eye].pose;
    views[eye].fov = m_impl->views[eye].fov;
    views[eye].subImage.swapchain = m_impl->swapchain;
    views[eye].subImage.imageRect.offset.x = static_cast<int32_t>(m_impl->viewWidth * eye);
    views[eye].subImage.imageRect.extent = {static_cast<int32_t>(m_impl->viewWidth),
                                            static_cast<int32_t>(m_impl->viewHeight)};
  }
  XrCompositionLayerProjection layer = {XR_TYPE_COMPOSITION_LAYER_PROJECTION};
  layer.space = m_impl->space;
  layer.viewCount = 2;
  layer.views = views;
  const XrCompositionLayerBaseHeader *layers[] = {
      reinterpret_cast<const XrCompositionLayerBaseHeader *>(&layer)};

  XrFrameEndInfo end = {XR_TYPE_FRAME_END_INFO};
  end.displayTime = m_impl->frame.predictedDisplayTime;
  end.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
  if (m_impl->drawing) {
    XrSwapchainImageReleaseInfo release = {XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    xrReleaseSwapchainImage(m_impl->swapchain, &release);
    m_impl->drawing = false;
    end.layerCount = 1;
    end.layers = layers;
  }
  if (!Ok(xrEndFrame(m_impl->session, &end), "xrEndFrame"))
    m_impl->lost = true;
}

const wchar_t *DisplayXr::Error() const { return m_impl->error; }
std::string DisplayXr::Version() const { return m_impl->runtime; }
RECT DisplayXr::DisplayRect() const { return m_impl->rect; }
UINT DisplayXr::ViewWidth() const { return m_impl->viewWidth; }
UINT DisplayXr::ViewHeight() const { return m_impl->viewHeight; }
bool DisplayXr::Lost() const { return m_impl->lost; }

#else // !HAVE_DISPLAYXR

struct DisplayXr::Impl {};
bool DisplayXr::RuntimeInstalled() { return false; }
bool DisplayXr::Initialize() { return false; }
void DisplayXr::Shutdown() {}
const wchar_t *DisplayXr::Error() const { return L"This build has no DisplayXR support."; }
std::string DisplayXr::Version() const { return {}; }
RECT DisplayXr::DisplayRect() const { return {}; }
UINT DisplayXr::ViewWidth() const { return 0; }
UINT DisplayXr::ViewHeight() const { return 0; }
bool DisplayXr::CreateForWindow(HWND, ID3D11Device *) { return false; }
void DisplayXr::WaitFrame() {}
ID3D11RenderTargetView *DisplayXr::BeginFrame() { return nullptr; }
void DisplayXr::EndFrame() {}
bool DisplayXr::Lost() const { return false; }

#endif

DisplayXr::DisplayXr() : m_impl(std::make_unique<Impl>()) {}
DisplayXr::~DisplayXr() { Shutdown(); }
