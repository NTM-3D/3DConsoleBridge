#include "Renderer.h"
#include "Log.h"
#include "Shaders.h"

#include <algorithm>
#include <cstring>
#include <d3d10.h>
#include <d3dcompiler.h>
#include <iterator>

namespace {
struct ShaderConfig {
  int inputLayout;
  int outputMode;
  int swapEyes;
  int showOverlay;
  float trimAbove;
  float trimBelow;
  float pictureScale[2];
  float sourceRect[4];
  float nextShare;
  float overlayShift;
  float overlayScale[2];
};
static_assert(sizeof(ShaderConfig) % 16 == 0);

// Width / height of one eye's picture as the console meant it.
float PictureAspect(StereoLayout layout, float width, float height) {
  const float aspect = width / height;
  switch (layout) {
  case StereoLayout::FramePacking: return 16.0f / 9.0f; // the only shape these modes have
  case StereoLayout::SideBySide:   return aspect > 2.5f ? aspect / 2.0f : aspect; // full or half
  case StereoLayout::TopAndBottom: return aspect < 1.2f ? aspect * 2.0f : aspect;
  default:                         return aspect;
  }
}

// Width / height of the area in which the viewer sees one eye's picture.
float EyeAspect(OutputMode mode, float width, float height) {
  const float aspect = width / height;
  return mode == OutputMode::SideBySide     ? aspect / 2.0f
         : mode == OutputMode::TopAndBottom ? aspect * 2.0f
                                            : aspect;
}

double NowSec() {
  LARGE_INTEGER now, frequency;
  QueryPerformanceCounter(&now);
  QueryPerformanceFrequency(&frequency);
  return static_cast<double>(now.QuadPart) / frequency.QuadPart;
}

ComPtr<ID3DBlob> Compile(const char *entry, const char *target) {
  ComPtr<ID3DBlob> code, errors;
  D3DCompile(kShaderCode, strlen(kShaderCode), nullptr, nullptr, nullptr, entry, target, 0, 0,
             &code, &errors);
  if (errors)
    OutputDebugStringA(static_cast<const char *>(errors->GetBufferPointer()));
  return code;
}
} // namespace

const char *OutputModeName(OutputMode mode) {
  switch (mode) {
  case OutputMode::SideBySide:       return "Full Side by Side";
  case OutputMode::TopAndBottom:     return "Full Over/Under";
  case OutputMode::RowInterlaced:    return "Row Interlaced";
  case OutputMode::ColumnInterlaced: return "Column Interlaced";
  case OutputMode::Checkerboard:     return "Checkerboard";
  case OutputMode::Anaglyph:         return "Anaglyph Red/Cyan";
  case OutputMode::Flat:             return "2D (left eye)";
  case OutputMode::LeiaSR:           return "LeiaSR";
  case OutputMode::DisplayXR:        return "DisplayXR";
  case OutputMode::HalfSideBySide:   return "Half Side by Side";
  case OutputMode::HalfTopAndBottom: return "Half Over/Under";
  default:                           return "";
  }
}

Renderer::~Renderer() {
  m_settingsRTV.Reset();
  m_settingsSwapChain.Reset();
  DestroyOutput(); // lets go of the settings window, too
}

bool Renderer::DrawsOn(IDXGIAdapter *card) const {
  ComPtr<IDXGIDevice> device;
  ComPtr<IDXGIAdapter> own;
  DXGI_ADAPTER_DESC a = {}, b = {};
  return SUCCEEDED(m_device.As(&device)) && SUCCEEDED(device->GetAdapter(&own)) &&
         SUCCEEDED(own->GetDesc(&a)) && SUCCEEDED(card->GetDesc(&b)) &&
         a.AdapterLuid.LowPart == b.AdapterLuid.LowPart &&
         a.AdapterLuid.HighPart == b.AdapterLuid.HighPart;
}

bool Renderer::Initialize(HWND hwndSettings, IDXGIAdapter *card) {
  // VIDEO_SUPPORT lets Media Foundation convert the video on this device.
  const UINT flags = D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT;
  const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(card, card ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE,
                               nullptr, flags, &level, 1, D3D11_SDK_VERSION, &m_device, nullptr, &m_context)))
    return false;

  // Captured frames arrive on Media Foundation's threads.
  ComPtr<ID3D10Multithread> multithread;
  if (SUCCEEDED(m_device.As(&multithread)))
    multithread->SetMultithreadProtected(TRUE);

  ComPtr<IDXGIDevice1> dxgiDevice;
  ComPtr<IDXGIAdapter> adapter;
  ComPtr<IDXGIFactory2> factory;
  if (FAILED(m_device.As(&dxgiDevice)) || FAILED(dxgiDevice->GetAdapter(&adapter)) ||
      FAILED(adapter->GetParent(IID_PPV_ARGS(&factory))))
    return false;
  dxgiDevice->SetMaximumFrameLatency(1);

  DXGI_SWAP_CHAIN_DESC1 desc = {};
  desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  desc.SampleDesc.Count = 1;
  desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  desc.BufferCount = 2;
  desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
  desc.Scaling = DXGI_SCALING_NONE; // or Windows stretches the text while the size changes
  ComPtr<IDXGISwapChain1> swapChain;
  ComPtr<ID3D11Texture2D> backBuffer;
  if (FAILED(factory->CreateSwapChainForHwnd(m_device.Get(), hwndSettings, &desc, nullptr,
                                             nullptr, &swapChain)) ||
      FAILED(swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer))) ||
      FAILED(m_device->CreateRenderTargetView(backBuffer.Get(), nullptr, &m_settingsRTV)))
    return false;
  m_settingsSwapChain = swapChain;
  return CreatePipeline();
}

bool Renderer::CreatePipeline() {
  ComPtr<ID3DBlob> vs = Compile("VSMain", "vs_5_0");
  ComPtr<ID3DBlob> stereo = Compile("PSMain", "ps_5_0");
  ComPtr<ID3DBlob> analysis = Compile("PSAnalysis", "ps_5_0");
  if (!vs || !stereo || !analysis)
    return false;

  D3D11_BUFFER_DESC buffer = {};
  buffer.ByteWidth = sizeof(ShaderConfig);
  buffer.Usage = D3D11_USAGE_DEFAULT;
  buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

  D3D11_SAMPLER_DESC sampler = {};
  sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
  sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;

  D3D11_TEXTURE2D_DESC target = {};
  target.Width = StereoDetector::kWidth;
  target.Height = StereoDetector::kHeight;
  target.MipLevels = target.ArraySize = 1;
  target.Format = DXGI_FORMAT_R8_UNORM;
  target.SampleDesc.Count = 1;
  target.Usage = D3D11_USAGE_DEFAULT;
  target.BindFlags = D3D11_BIND_RENDER_TARGET;
  D3D11_TEXTURE2D_DESC staging = target;
  staging.Usage = D3D11_USAGE_STAGING;
  staging.BindFlags = 0;
  staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

  return SUCCEEDED(m_device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(),
                                                nullptr, &m_vertexShader)) &&
         SUCCEEDED(m_device->CreatePixelShader(stereo->GetBufferPointer(),
                                               stereo->GetBufferSize(), nullptr,
                                               &m_stereoShader)) &&
         SUCCEEDED(m_device->CreatePixelShader(analysis->GetBufferPointer(),
                                               analysis->GetBufferSize(), nullptr,
                                               &m_analysisShader)) &&
         SUCCEEDED(m_device->CreateBuffer(&buffer, nullptr, &m_config)) &&
         SUCCEEDED(m_device->CreateSamplerState(&sampler, &m_sampler)) &&
         SUCCEEDED(m_device->CreateTexture2D(&target, nullptr, &m_analysisTexture)) &&
         SUCCEEDED(m_device->CreateRenderTargetView(m_analysisTexture.Get(), nullptr,
                                                    &m_analysisRTV)) &&
         SUCCEEDED(m_device->CreateTexture2D(&staging, nullptr, &m_analysisStaging));
}

bool Renderer::CreateViewTexture(UINT width, UINT height) {
  D3D11_TEXTURE2D_DESC desc = {};
  desc.Width = width;
  desc.Height = height;
  desc.MipLevels = desc.ArraySize = 1;
  desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  desc.SampleDesc.Count = 1;
  desc.Usage = D3D11_USAGE_DEFAULT;
  desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
  return SUCCEEDED(m_device->CreateTexture2D(&desc, nullptr,
                                             m_viewTexture.ReleaseAndGetAddressOf())) &&
         SUCCEEDED(m_device->CreateShaderResourceView(m_viewTexture.Get(), nullptr,
                                                      m_viewSRV.ReleaseAndGetAddressOf())) &&
         SUCCEEDED(m_device->CreateRenderTargetView(m_viewTexture.Get(), nullptr,
                                                    m_viewRTV.ReleaseAndGetAddressOf()));
}

bool Renderer::CreateOutput(HWND hwndOutput, OutputMode mode) {
  RECT client = {};
  GetClientRect(hwndOutput, &client);
  m_outputWidth = client.right;
  m_outputHeight = client.bottom;
  if (m_outputWidth == 0 || m_outputHeight == 0)
    return false;

  if (mode == OutputMode::DisplayXR)
    return m_xr.CreateForWindow(hwndOutput, m_device.Get());

  ComPtr<IDXGIDevice> dxgiDevice;
  ComPtr<IDXGIAdapter> adapter;
  ComPtr<IDXGIFactory2> factory;
  if (FAILED(m_device.As(&dxgiDevice)) || FAILED(dxgiDevice->GetAdapter(&adapter)) ||
      FAILED(adapter->GetParent(IID_PPV_ARGS(&factory))))
    return false;

  // The older model without flipping, which LeiaSR's D3D11 sample uses, blocks in Present()
  // and keeps the device locked meanwhile. The frames of the card then come in late.
  DXGI_SWAP_CHAIN_DESC1 desc = {};
  desc.Width = m_outputWidth;
  desc.Height = m_outputHeight;
  desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  desc.SampleDesc.Count = 1;
  desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  desc.BufferCount = 3;
  desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
  desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
  ComPtr<IDXGISwapChain1> swapChain;
  if (FAILED(factory->CreateSwapChainForHwnd(m_device.Get(), hwndOutput, &desc, nullptr,
                                             nullptr, &swapChain)))
    return false;
  m_outputSwapChain = swapChain;
  // Laptops can have a second graphics card, and pictures for its displays take a detour.
  ComPtr<IDXGIAdapter1> other;
  const HMONITOR monitor = MonitorFromWindow(hwndOutput, MONITOR_DEFAULTTONEAREST);
  DXGI_ADAPTER_DESC own = {};
  adapter->GetDesc(&own);
  Log("Drawing on %ls", own.Description);
  ComPtr<IDXGIFactory1> all;
  CreateDXGIFactory1(IID_PPV_ARGS(&all));
  for (UINT a = 0; all && all->EnumAdapters1(a, other.ReleaseAndGetAddressOf()) == S_OK; ++a) {
    ComPtr<IDXGIOutput> output;
    for (UINT o = 0; other->EnumOutputs(o, output.ReleaseAndGetAddressOf()) == S_OK; ++o) {
      DXGI_OUTPUT_DESC display = {};
      DXGI_ADAPTER_DESC owner = {};
      if (SUCCEEDED(output->GetDesc(&display)) && display.Monitor == monitor &&
          SUCCEEDED(other->GetDesc(&owner)))
        Log("The display belongs to %ls", owner.Description);
    }
  }
  ComPtr<IDXGISwapChain2> swapChain2;
  if (SUCCEEDED(swapChain.As(&swapChain2))) {
    swapChain2->SetMaximumFrameLatency(1);
    m_outputReady = swapChain2->GetFrameLatencyWaitableObject();
  }
  factory->MakeWindowAssociation(hwndOutput, DXGI_MWA_NO_WINDOW_CHANGES);

  ComPtr<ID3D11Texture2D> backBuffer;
  if (FAILED(m_outputSwapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer))) ||
      FAILED(m_device->CreateRenderTargetView(backBuffer.Get(), nullptr, &m_outputRTV)))
    return false;

  if (mode == OutputMode::LeiaSR)
    return CreateViewTexture(m_weaver.ViewWidth() * 2, m_weaver.ViewHeight()) &&
           m_weaver.CreateForWindow(hwndOutput, m_context.Get(), m_viewSRV.Get());
  return true;
}

void Renderer::DestroyOutput() {
  m_xr.Shutdown();
  m_weaver.Shutdown();
  if (m_outputReady) {
    CloseHandle(m_outputReady);
    m_outputReady = nullptr;
  }
  if (m_context)
    m_context->ClearState();
  m_outputRTV.Reset();
  m_outputSwapChain.Reset();
  // A flip-model swap chain only lets go of its window once the context is flushed.
  if (m_context)
    m_context->Flush();
}

void Renderer::ResizeSettings(UINT width, UINT height) {
  ComPtr<ID3D11Texture2D> backBuffer;
  m_context->OMSetRenderTargets(0, nullptr, nullptr);
  m_settingsRTV.Reset();
  if (SUCCEEDED(m_settingsSwapChain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0)) &&
      SUCCEEDED(m_settingsSwapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer))))
    m_device->CreateRenderTargetView(backBuffer.Get(), nullptr, &m_settingsRTV);
}

void Renderer::BeginSettingsFrame() {
  if (!m_settingsRTV)
    return;
  const float clear[4] = {0.055f, 0.063f, 0.082f, 1.0f};
  m_context->ClearRenderTargetView(m_settingsRTV.Get(), clear);
  m_context->OMSetRenderTargets(1, m_settingsRTV.GetAddressOf(), nullptr);
}

void Renderer::EndSettingsFrame(bool waitForVSync) {
  m_settingsSwapChain->Present(waitForVSync ? 1 : 0, 0);
}

void Renderer::DrawFullscreen(ID3D11RenderTargetView *target, UINT width, UINT height,
                              ID3D11PixelShader *shader, ID3D11ShaderResourceView *input,
                              ID3D11ShaderResourceView *overlay,
                              ID3D11ShaderResourceView *next) {
  // Dear ImGui and the weaver leave their own state behind.
  m_context->ClearState();
  const D3D11_VIEWPORT viewport = {0.0f, 0.0f, float(width), float(height), 0.0f, 1.0f};
  m_context->RSSetViewports(1, &viewport);
  m_context->OMSetRenderTargets(1, &target, nullptr);
  m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  m_context->VSSetShader(m_vertexShader.Get(), nullptr, 0);
  m_context->PSSetShader(shader, nullptr, 0);
  m_context->PSSetConstantBuffers(0, 1, m_config.GetAddressOf());
  m_context->PSSetSamplers(0, 1, m_sampler.GetAddressOf());
  ID3D11ShaderResourceView *views[3] = {input, overlay, next};
  m_context->PSSetShaderResources(0, 3, views);
  m_context->Draw(3, 0);

  // Leave nothing bound that a following pass wants to use the other way round.
  ID3D11ShaderResourceView *noViews[3] = {};
  m_context->PSSetShaderResources(0, 3, noViews);
  m_context->OMSetRenderTargets(0, nullptr, nullptr);
}

void Renderer::Draw(ID3D11RenderTargetView *target, UINT width, UINT height,
                    ID3D11ShaderResourceView *input, ID3D11ShaderResourceView *overlay,
                    const RenderSettings &settings, float displayAspect) {
  ShaderConfig config = {};
  config.inputLayout = static_cast<int>(settings.layout);
  config.outputMode = static_cast<int>(
      settings.output == OutputMode::HalfSideBySide     ? OutputMode::SideBySide
      : settings.output == OutputMode::HalfTopAndBottom ? OutputMode::TopAndBottom
                                                        : settings.output);
  config.swapEyes = settings.swapEyes;
  config.showOverlay = overlay != nullptr;
  config.trimAbove = settings.trimAbove;
  config.trimBelow = settings.trimBelow;
  config.nextShare = settings.next ? settings.nextShare : 0.0f;
  config.sourceRect[0] = settings.sourceX;
  config.sourceRect[1] = settings.sourceY;
  config.sourceRect[2] = settings.sourceWidth;
  config.sourceRect[3] = settings.sourceHeight;
  if (settings.sourceWidth == 0.0f) {
    ComPtr<ID3D11Resource> resource;
    ComPtr<ID3D11Texture2D> texture;
    D3D11_TEXTURE2D_DESC desc = {};
    input->GetResource(&resource);
    if (SUCCEEDED(resource.As(&texture)))
      texture->GetDesc(&desc);
    config.sourceRect[2] = float(desc.Width);
    config.sourceRect[3] = float(desc.Height);
  }
  const float eye = displayAspect != 0.0f
                        ? displayAspect
                        : EyeAspect(settings.output, float(width), float(height));
  const float picture =
      PictureAspect(settings.layout, config.sourceRect[2], config.sourceRect[3]);
  config.pictureScale[0] = std::min(1.0f, picture / eye);
  config.pictureScale[1] = std::min(1.0f, eye / picture);
  config.overlayScale[0] = std::min(1.0f, 16.0f / 9.0f / eye);
  config.overlayScale[1] = std::min(1.0f, eye / (16.0f / 9.0f));
  const bool stereo = settings.output != OutputMode::Flat &&
                      (settings.output != OutputMode::Anaglyph || settings.layout != StereoLayout::Mono);
  config.overlayShift = stereo ? settings.overlayShift : 0.0f;
  m_context->UpdateSubresource(m_config.Get(), 0, nullptr, &config, 0, 0);
  DrawFullscreen(target, width, height, m_stereoShader.Get(), input, overlay,
                 settings.next);
}

void Renderer::WaitForOutput() {
  if (m_outputWidth != 0 && !m_outputSwapChain)
    m_xr.WaitFrame();
  else if (m_outputReady)
    WaitForSingleObjectEx(m_outputReady, 100, TRUE);
}

const char *Renderer::Presentation() const {
  ComPtr<IDXGISwapChainMedia> media;
  DXGI_FRAME_STATISTICS_MEDIA stats = {};
  if (!m_outputSwapChain || FAILED(m_outputSwapChain.As(&media)) ||
      FAILED(media->GetFrameStatisticsMedia(&stats)))
    return "unknown";
  return stats.CompositionMode == DXGI_FRAME_PRESENTATION_MODE_COMPOSED  ? "through the desktop"
         : stats.CompositionMode == DXGI_FRAME_PRESENTATION_MODE_OVERLAY ? "as an overlay"
         : stats.CompositionMode == DXGI_FRAME_PRESENTATION_MODE_NONE    ? "directly"
                                                                         : "unknown";
}

void Renderer::SetQueue(int frames) {
  ComPtr<IDXGISwapChain2> swapChain;
  if (m_outputSwapChain && SUCCEEDED(m_outputSwapChain.As(&swapChain)))
    swapChain->SetMaximumFrameLatency(frames);
}

void Renderer::StartTiming() {
  m_drawStartSec = NowSec();
  m_weaveMs = 0.0;
  TimedFrame &f = m_timed[m_timedNext];
  if (!f.clock) {
    D3D11_QUERY_DESC desc = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    m_device->CreateQuery(&desc, &f.clock);
    desc.Query = D3D11_QUERY_TIMESTAMP;
    m_device->CreateQuery(&desc, &f.start);
    m_device->CreateQuery(&desc, &f.end);
  }
  if (!f.clock || !f.start || !f.end)
    return;
  m_context->Begin(f.clock.Get());
  m_context->End(f.start.Get());
}

void Renderer::EndTiming() {
  TimedFrame &f = m_timed[m_timedNext];
  if (!f.clock || !f.start || !f.end)
    return;
  m_context->End(f.end.Get());
  m_context->End(f.clock.Get());
  f.timing = {(NowSec() - m_drawStartSec) * 1000.0, m_weaveMs, 0.0};
  f.pending = true;
  m_timedNext = (m_timedNext + 1) % std::size(m_timed);
}

Renderer::Timing Renderer::LastTiming() {
  for (size_t i = 0; i < std::size(m_timed); ++i) { // the oldest first
    TimedFrame &f = m_timed[(m_timedNext + i) % std::size(m_timed)];
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock = {};
    UINT64 start = 0, end = 0;
    if (!f.pending ||
        m_context->GetData(f.clock.Get(), &clock, sizeof(clock), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
        m_context->GetData(f.start.Get(), &start, sizeof(start), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
        m_context->GetData(f.end.Get(), &end, sizeof(end), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
      continue;
    f.pending = false;
    if (!clock.Disjoint && clock.Frequency != 0)
      f.timing.gpu = 1000.0 * (end - start) / clock.Frequency;
    m_lastTiming = f.timing;
  }
  return m_lastTiming;
}

bool Renderer::RenderOutputFrame(ID3D11ShaderResourceView *input,
                                 ID3D11ShaderResourceView *overlay,
                                 const RenderSettings &settings) {
  const float displayAspect = float(m_outputWidth) / float(m_outputHeight);
  if (settings.output == OutputMode::DisplayXR) {
    ID3D11RenderTargetView *target = m_xr.BeginFrame();
    if (target) {
      const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
      m_context->ClearRenderTargetView(target, black);
      if (input) {
        RenderSettings pass = settings;
        pass.output = OutputMode::SideBySide;
        Draw(target, m_xr.ViewWidth() * 2, m_xr.ViewHeight(), input, overlay, pass,
             displayAspect);
      }
    }
    m_xr.EndFrame();
    return !m_xr.Lost();
  }
  if (!m_outputRTV)
    return false;

  StartTiming();
  const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
  m_context->ClearRenderTargetView(m_outputRTV.Get(), black);
  if (input) {
    RenderSettings pass = settings;
    if (settings.output != OutputMode::LeiaSR) {
      Draw(m_outputRTV.Get(), m_outputWidth, m_outputHeight, input, overlay, pass);
    } else if (settings.layout == StereoLayout::Mono) {
      // Nothing to weave, and 2D is sharper without it.
      pass.output = OutputMode::Flat;
      Draw(m_outputRTV.Get(), m_outputWidth, m_outputHeight, input, overlay, pass);
    } else {
      pass.output = OutputMode::SideBySide;
      Draw(m_viewRTV.Get(), m_weaver.ViewWidth() * 2, m_weaver.ViewHeight(), input, overlay,
           pass, displayAspect);
      const D3D11_VIEWPORT viewport = {0.0f, 0.0f, float(m_outputWidth), float(m_outputHeight),
                                       0.0f, 1.0f};
      m_context->RSSetViewports(1, &viewport);
      m_context->OMSetRenderTargets(1, m_outputRTV.GetAddressOf(), nullptr);
      const double before = NowSec();
      const bool woven = m_weaver.Weave();
      m_weaveMs = (NowSec() - before) * 1000.0;
      if (!woven) {
        EndTiming();
        return false;
      }
    }
  }
  m_context->OMSetRenderTargets(0, nullptr, nullptr);

  EndTiming();
  const double before = NowSec();
  const HRESULT hr = m_outputSwapChain->Present(1, 0);
  m_presentMs = (NowSec() - before) * 1000.0;
  if (hr == DXGI_STATUS_OCCLUDED)
    Sleep(5); // Present returns at once while the window is hidden
  return SUCCEEDED(hr);
}

void Renderer::StartAnalysis(ID3D11ShaderResourceView *input) {
  if (m_analysisPending)
    return;
  DrawFullscreen(m_analysisRTV.Get(), StereoDetector::kWidth, StereoDetector::kHeight,
                 m_analysisShader.Get(), input, nullptr, nullptr);
  m_context->CopyResource(m_analysisStaging.Get(), m_analysisTexture.Get());
  m_analysisPending = true;
}

bool Renderer::FetchAnalysis(uint8_t *luma) {
  if (!m_analysisPending)
    return false;
  D3D11_MAPPED_SUBRESOURCE mapped;
  const HRESULT hr = m_context->Map(m_analysisStaging.Get(), 0, D3D11_MAP_READ,
                                    D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
  if (hr == DXGI_ERROR_WAS_STILL_DRAWING)
    return false;
  m_analysisPending = false;
  if (FAILED(hr))
    return false;
  for (int y = 0; y < StereoDetector::kHeight; ++y)
    memcpy(luma + y * StereoDetector::kWidth,
           static_cast<const uint8_t *>(mapped.pData) + y * mapped.RowPitch,
           StereoDetector::kWidth);
  m_context->Unmap(m_analysisStaging.Get(), 0);
  return true;
}

void Renderer::StartReadingLines(ID3D11Texture2D *input, UINT first, UINT count) {
  if (m_linesPending)
    return;
  D3D11_TEXTURE2D_DESC desc = {}, old = {};
  input->GetDesc(&desc);
  if (first + count > desc.Height)
    return;
  const D3D11_BOX box = {0, first, 0, desc.Width, first + count, 1};
  desc.Height = count;
  desc.Usage = D3D11_USAGE_STAGING;
  desc.BindFlags = 0;
  desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  if (m_linesStaging)
    m_linesStaging->GetDesc(&old);
  if ((old.Width != desc.Width || old.Height != desc.Height || old.Format != desc.Format) &&
      FAILED(m_device->CreateTexture2D(&desc, nullptr, m_linesStaging.ReleaseAndGetAddressOf())))
    return;
  m_context->CopySubresourceRegion(m_linesStaging.Get(), 0, 0, 0, 0, input, 0, &box);
  m_linesPending = true;
}

bool Renderer::FetchLines(std::vector<uint8_t> &pixels, UINT &width) {
  if (!m_linesPending)
    return false;
  D3D11_MAPPED_SUBRESOURCE mapped;
  const HRESULT hr =
      m_context->Map(m_linesStaging.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
  if (hr == DXGI_ERROR_WAS_STILL_DRAWING)
    return false;
  m_linesPending = false;
  if (FAILED(hr))
    return false;
  D3D11_TEXTURE2D_DESC desc = {};
  m_linesStaging->GetDesc(&desc);
  width = desc.Width;
  pixels.resize(size_t(desc.Width) * desc.Height * 4);
  for (UINT y = 0; y < desc.Height; ++y)
    memcpy(&pixels[size_t(y) * width * 4],
           static_cast<const uint8_t *>(mapped.pData) + y * mapped.RowPitch, width * 4);
  m_context->Unmap(m_linesStaging.Get(), 0);
  return true;
}
