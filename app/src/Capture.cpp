#include "Capture.h"
#include "Log.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <mferror.h>

class CaptureCallback : public IMFSourceReaderCallback {
public:
  explicit CaptureCallback(Capture *parent) : m_parent(parent) {}
  virtual ~CaptureCallback() = default;

  STDMETHODIMP QueryInterface(REFIID iid, void **ppv) override {
    if (!ppv)
      return E_POINTER;
    if (iid == __uuidof(IUnknown) || iid == __uuidof(IMFSourceReaderCallback)) {
      *ppv = static_cast<IMFSourceReaderCallback *>(this);
      AddRef();
      return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++m_refCount; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG count = --m_refCount;
    if (count == 0)
      delete this;
    return count;
  }

  STDMETHODIMP OnReadSample(HRESULT status, DWORD, DWORD flags, LONGLONG timestamp,
                            IMFSample *sample) override {
    std::lock_guard<std::mutex> guard(m_lock);
    if (!m_parent)
      return S_OK;
    if (FAILED(status) ||
        (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM))) {
      m_parent->OnFailure(FAILED(status) ? status : E_FAIL, flags);
      return S_OK;
    }
    if (sample)
      m_parent->OnSample(sample, timestamp);
    m_parent->RequestSample();
    return S_OK;
  }
  STDMETHODIMP OnFlush(DWORD) override { return S_OK; }
  STDMETHODIMP OnEvent(DWORD, IMFMediaEvent *) override { return S_OK; }

  // Waits for a running callback and ignores later ones. A closed stream still
  // reports errors, which must not be taken for errors of the next stream.
  void Detach() {
    std::lock_guard<std::mutex> guard(m_lock);
    m_parent = nullptr;
  }

private:
  std::mutex m_lock;
  Capture *m_parent;
  std::atomic<ULONG> m_refCount{1};
};

namespace {
constexpr double kRateSeconds = 8.0; // after that, the measured rate is good enough
constexpr double kStartSeconds = 3.0; // the first frames can come late, or all at once

// MF_XVP_DISABLE_FRC, which not every SDK declares.
constexpr GUID kDisableRateConversion = {
    0x2c0afa19, 0x7a97, 0x4d5a, {0x9e, 0xe8, 0x16, 0xd4, 0xfc, 0x51, 0x8d, 0x8c}};

HRESULT OpenSource(const std::wstring &symbolicLink, ComPtr<IMFMediaSource> &source) {
  ComPtr<IMFAttributes> attributes;
  const HRESULT hr = MFCreateAttributes(&attributes, 2);
  if (FAILED(hr))
    return hr;
  attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                      MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
  attributes->SetString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK,
                        symbolicLink.c_str());
  return MFCreateDeviceSource(attributes.Get(), &source);
}

// Video subtypes are FourCC codes, except the RGB ones.
std::string SubtypeName(const GUID &subtype) {
  std::string name;
  for (int shift = 0; shift < 32; shift += 8) {
    const char c = static_cast<char>((subtype.Data1 >> shift) & 0xFF);
    if (c < 0x20 || c > 0x7E)
      return "RGB";
    name += c;
  }
  return name;
}

// The video processor that Windows puts in to make RGB pictures also converts to the
// frame rate that the format promises. 24 fps from 23.976 means a copy of a picture
// every 41.7 seconds, and lost frames get replaced by copies, so nobody can count them.
void KeepFrameRate(IMFSourceReader *reader) {
  ComPtr<IMFSourceReaderEx> extended;
  bool off = false;
  if (SUCCEEDED(reader->QueryInterface(IID_PPV_ARGS(&extended)))) {
    ComPtr<IMFTransform> transform;
    GUID category = {};
    for (DWORD i = 0; SUCCEEDED(extended->GetTransformForStream(
             static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), i, &category,
             transform.ReleaseAndGetAddressOf()));
         ++i) {
      ComPtr<IMFAttributes> attributes;
      if (category == MFT_CATEGORY_VIDEO_PROCESSOR &&
          SUCCEEDED(transform->GetAttributes(&attributes)))
        off = SUCCEEDED(attributes->SetUINT32(kDisableRateConversion, TRUE)) || off;
    }
  }
  Log("Windows' frame rate conversion: %s", off ? "off" : "can't be turned off");
}

std::wstring GetString(IMFActivate *activate, const GUID &key) {
  std::wstring value;
  WCHAR *text = nullptr;
  UINT32 length = 0;
  if (SUCCEEDED(activate->GetAllocatedString(key, &text, &length))) {
    value = text;
    CoTaskMemFree(text);
  }
  return value;
}
} // namespace

Capture::Capture() {
  MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET);
  LARGE_INTEGER frequency;
  QueryPerformanceFrequency(&frequency);
  m_qpcFrequency = static_cast<double>(frequency.QuadPart);
}

Capture::~Capture() {
  StopDevice();
  m_dxgiManager.Reset();
  MFShutdown();
}

bool Capture::Initialize(ComPtr<ID3D11Device> device) {
  m_device = device;
  m_device->GetImmediateContext(&m_context);
  UINT resetToken = 0;
  if (FAILED(MFCreateDXGIDeviceManager(&resetToken, &m_dxgiManager)) ||
      FAILED(m_dxgiManager->ResetDevice(device.Get(), resetToken)))
    return false;
  return true;
}

std::vector<CaptureDeviceInfo> Capture::EnumerateDevices() {
  std::vector<CaptureDeviceInfo> devices;
  ComPtr<IMFAttributes> attributes;
  if (FAILED(MFCreateAttributes(&attributes, 1)))
    return devices;
  attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                      MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);

  IMFActivate **found = nullptr;
  UINT32 count = 0;
  if (FAILED(MFEnumDeviceSources(attributes.Get(), &found, &count)))
    return devices;
  for (UINT32 i = 0; i < count; ++i) {
    CaptureDeviceInfo info;
    info.name = GetString(found[i], MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME);
    info.symbolicLink =
        GetString(found[i], MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK);
    if (!info.symbolicLink.empty())
      devices.push_back(info);
    found[i]->Release();
  }
  CoTaskMemFree(found);
  return devices;
}

std::vector<CaptureFormat> Capture::GetSupportedFormats(const std::wstring &symbolicLink) {
  std::vector<CaptureFormat> formats;
  ComPtr<IMFMediaSource> source;
  if (FAILED(OpenSource(symbolicLink, source)))
    return formats;
  ComPtr<IMFSourceReader> reader;
  if (FAILED(MFCreateSourceReaderFromMediaSource(source.Get(), nullptr, &reader))) {
    source->Shutdown();
    return formats;
  }

  ComPtr<IMFMediaType> type;
  for (DWORD index = 0;
       SUCCEEDED(reader->GetNativeMediaType(
           static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), index,
           type.ReleaseAndGetAddressOf()));
       ++index) {
    CaptureFormat f;
    f.nativeIndex = index;
    GUID subtype = {};
    if (FAILED(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &f.width, &f.height)) ||
        FAILED(MFGetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, &f.fpsNumerator,
                                   &f.fpsDenominator)) ||
        f.fpsDenominator == 0 || FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype)))
      continue;
    f.compressed = subtype == MFVideoFormat_MJPG || subtype == MFVideoFormat_H264 ||
                   subtype == MFVideoFormat_HEVC;
    char text[96];
    snprintf(text, sizeof(text), "%ux%u @ %.2f %s", f.width, f.height,
             double(f.fpsNumerator) / f.fpsDenominator, SubtypeName(subtype).c_str());
    f.name = text;
    if (std::none_of(formats.begin(), formats.end(),
                     [&](const CaptureFormat &o) { return o.name == f.name; }))
      formats.push_back(f);
  }
  return formats;
}

bool Capture::StartDevice(const std::wstring &symbolicLink, const CaptureFormat &format) {
  StopDevice();
  m_received = m_missingFromCard = m_skipped = 0;

  ComPtr<IMFMediaSource> source;
  HRESULT hr = OpenSource(symbolicLink, source);
  m_deviceOpened = SUCCEEDED(hr);
  if (FAILED(hr)) {
    Log("Open %s: the device can't be opened, error 0x%08lX", format.name.c_str(),
        static_cast<unsigned long>(hr));
    m_error = hr;
    return false;
  }
  ComPtr<CaptureCallback> callback;
  callback.Attach(new CaptureCallback(this));

  ComPtr<IMFAttributes> attributes;
  MFCreateAttributes(&attributes, 3);
  attributes->SetUnknown(MF_SOURCE_READER_ASYNC_CALLBACK, callback.Get());
  attributes->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, m_dxgiManager.Get());
  attributes->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);

  constexpr DWORD stream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
  ComPtr<IMFSourceReader> reader;
  ComPtr<IMFMediaType> nativeType, outputType;
  hr = MFCreateSourceReaderFromMediaSource(source.Get(), attributes.Get(), &reader);
  if (SUCCEEDED(hr))
    hr = reader->GetNativeMediaType(stream, format.nativeIndex, &nativeType);
  if (SUCCEEDED(hr))
    hr = reader->SetCurrentMediaType(stream, nullptr, nativeType.Get());
  if (SUCCEEDED(hr))
    hr = MFCreateMediaType(&outputType);
  if (SUCCEEDED(hr))
    hr = outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  if (SUCCEEDED(hr))
    hr = outputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
  if (SUCCEEDED(hr))
    hr = reader->SetCurrentMediaType(stream, nullptr, outputType.Get());
  if (FAILED(hr)) {
    Log("Open %s: error 0x%08lX", format.name.c_str(), static_cast<unsigned long>(hr));
    m_error = hr;
    reader.Reset();
    source->Shutdown();
    return false;
  }
  KeepFrameRate(reader.Get());
  Log("Open %s: ok, waiting for the first frame", format.name.c_str());

  {
    std::lock_guard<std::mutex> guard(m_lock);
    m_source = source;
    m_callback = callback;
    m_sourceReader = reader;
    m_width = format.width;
    m_height = format.height;
    m_lastTimestamp = 0;
    m_formatInterval = double(format.fpsDenominator) / std::max(1u, format.fpsNumerator);
    m_clock.Reset(m_formatInterval);
    m_sourceFps = 0.0;
    m_watch.Reset();
    m_wasGone = false;
    m_stamps = m_clock;
    m_gaps.clear();
    m_allowance.Reset();
    m_rate.Reset();
    m_arrivals.Reset();
  }
  LARGE_INTEGER now;
  QueryPerformanceCounter(&now);
  m_openedSec = now.QuadPart / m_qpcFrequency;
  RequestSample();
  return true;
}

void Capture::StopDevice() {
  if (m_callback)
    m_callback->Detach();
  ComPtr<IMFSourceReader> reader;
  ComPtr<IMFMediaSource> source;
  {
    std::lock_guard<std::mutex> guard(m_lock);
    reader.Swap(m_sourceReader);
    source.Swap(m_source);
    m_queue.clear();
    m_pool.clear();
  }
  m_callback.Reset();
  m_error = S_OK;
  // The device has to be free again before it is opened in another size.
  reader.Reset();
  if (source)
    source->Shutdown();
}

void Capture::RequestSample() {
  ComPtr<IMFSourceReader> reader;
  {
    std::lock_guard<std::mutex> guard(m_lock);
    reader = m_sourceReader;
  }
  if (!reader)
    return;
  const HRESULT hr = reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
                                        0, nullptr, nullptr, nullptr, nullptr);
  if (FAILED(hr))
    OnFailure(hr, 0);
}

void Capture::OnFailure(HRESULT error, DWORD flags) {
  LARGE_INTEGER now;
  QueryPerformanceCounter(&now);
  Log("Stream broke: error 0x%08lX, flags 0x%lX, after %u frames and %.2f s",
      static_cast<unsigned long>(error), static_cast<unsigned long>(flags),
      m_received.load(), now.QuadPart / m_qpcFrequency - m_openedSec);
  m_error = error;
}

// A texture for one picture. `desc` is what Media Foundation delivers.
FramePtr Capture::UnusedFrame(D3D11_TEXTURE2D_DESC desc) {
  for (const FramePtr &candidate : m_pool)
    if (candidate.use_count() == 1)
      return candidate;
  if (m_pool.size() >= kPoolSize)
    return nullptr;
  FramePtr frame = std::make_shared<CapturedFrame>();
  frame->width = desc.Width = std::min(desc.Width, m_width);
  frame->height = desc.Height = std::min(desc.Height, m_height);
  desc.MipLevels = desc.ArraySize = 1;
  desc.SampleDesc = {1, 0};
  desc.Usage = D3D11_USAGE_DEFAULT;
  desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  desc.CPUAccessFlags = desc.MiscFlags = 0;
  if (FAILED(m_device->CreateTexture2D(&desc, nullptr, &frame->texture)) ||
      FAILED(m_device->CreateShaderResourceView(frame->texture.Get(), nullptr, &frame->srv)))
    return nullptr;
  m_pool.push_back(frame);
  return frame;
}

// How many frames after the previous one this is. More than 1 = the card lost some.
int Capture::CountSteps(LONGLONG timestamp) {
  const double seconds = (timestamp - m_lastTimestamp) * 1e-7;
  const bool first = m_lastTimestamp == 0;
  m_lastTimestamp = timestamp;
  m_stamps.Tick(timestamp * 1e-7 + 1.0);
  if (first || seconds <= 0.0)
    return 1;
  // Without a signal nothing is lost, and nothing can be measured. All starts anew after it.
  const bool gone = m_watch.Add(seconds) || m_inputGone;
  if (gone || m_wasGone) {
    if (!m_wasGone && !m_gaps.empty() && m_gaps.back().seconds > 0.1)
      m_missingFromCard -= m_gaps.back().missing; // that was the signal going, too
    if (gone != m_wasGone)
      Log(gone ? "No signal" : "The signal is back");
    m_wasGone = gone;
    m_firstSec = m_lastArrivalSec;
    m_stamps.Reset(m_formatInterval);
    m_clock.Reset(m_formatInterval);
    m_sourceFps = 0.0;
    m_allowance.Reset();
    m_gaps.clear();
    m_rate.Reset();
    m_arrivals.Reset();
    m_stamps.Tick(timestamp * 1e-7 + 1.0);
    return 1;
  }
  m_gaps.push_back({seconds, m_stamps.Steps() - 1});
  m_missingFromCard += m_gaps.back().missing;
  if (m_gaps.size() > 15)
    m_gaps.pop_front();

  // The rate of the format is only what the card promises. In 1080p it can follow a
  // console that sends 24 or 50 frames per second instead of 60.
  double sorted[15];
  if (m_gaps.size() == std::size(sorted)) {
    std::transform(m_gaps.begin(), m_gaps.end(), sorted, [](const Gap &g) { return g.seconds; });
    std::nth_element(sorted, sorted + 7, std::end(sorted));
    const double usual = sorted[7];
    if (std::abs(usual / m_stamps.Interval() - 1.0) > 0.1) {
      Log("The card sends %.2f fps in this format", 1.0 / usual);
      m_stamps.Reset(usual);
      m_clock.Reset(usual);
      m_sourceFps = 0.0;
      m_rate.Reset();
      m_arrivals.Reset();
      for (const Gap &g : m_gaps) // none of these was lost
        m_missingFromCard -= g.missing;
      m_gaps.clear();
      return 1;
    }
  }
  return m_stamps.Steps();
}

void Capture::OnSample(IMFSample *sample, LONGLONG timestamp) {
  LARGE_INTEGER now;
  QueryPerformanceCounter(&now);

  ComPtr<IMFMediaBuffer> buffer;
  ComPtr<IMFDXGIBuffer> dxgiBuffer;
  ComPtr<ID3D11Texture2D> texture;
  UINT subresource = 0;
  if (FAILED(sample->GetBufferByIndex(0, &buffer)) || FAILED(buffer.As(&dxgiBuffer)) ||
      FAILED(dxgiBuffer->GetResource(IID_PPV_ARGS(&texture))) ||
      FAILED(dxgiBuffer->GetSubresourceIndex(&subresource))) {
    OnFailure(MF_E_UNSUPPORTED_D3D_TYPE, 0); // not a GPU picture, nothing to show
    return;
  }

  std::unique_lock<std::mutex> guard(m_lock);
  if (!m_sourceReader)
    return;

  const double arrival = now.QuadPart / m_qpcFrequency;
  m_lastArrivalSec = arrival;
  if (++m_received == 1) {
    m_firstSec = arrival;
    Log("First frame after %.2f s", arrival - m_openedSec);
  }
  const int steps = CountSteps(timestamp);
  const double steady = m_clock.Tick(arrival, steps);
  const double allowed = m_allowance.Update(m_clock.Late());
  if (arrival - m_firstSec > kStartSeconds) {
    m_arrivals.Add(arrival, 1);
    m_rate.Add(arrival, steps);
  }
  if (m_sourceFps == 0.0 && m_rate.Seconds() > kRateSeconds)
    m_clock.SetInterval(VideoInterval(m_rate.Interval()));

  // The display is behind: give up the oldest frame to keep the delay bounded.
  if (m_queue.size() >= kMaxQueued) {
    m_queue.pop_front();
    ++m_skipped;
  }
  // Media Foundation reuses its textures as soon as the sample is released, so the
  // picture is copied. Keeping the samples instead could starve the reader.
  D3D11_TEXTURE2D_DESC desc;
  texture->GetDesc(&desc);
  if (FramePtr frame = UnusedFrame(desc)) {
    const D3D11_BOX box = {0, 0, 0, frame->width, frame->height, 1};
    m_context->CopySubresourceRegion(frame->texture.Get(), 0, 0, 0, 0, texture.Get(),
                                     subresource, &box);
    frame->arrivalSec = arrival;
    frame->dueSec = steady + allowed; // the display's margin is added in NextFrame()
    frame->lateSec = m_clock.Late();
    frame->missingBefore = steps - 1;
    m_queue.push_back(frame);
  } else {
    ++m_skipped;
  }
  const UINT width = std::min(desc.Width, m_width), height = std::min(desc.Height, m_height);
  guard.unlock();
  if (onFrame)
    onFrame(texture.Get(), subresource, width, height, arrival, steps);
}

FramePtr Capture::NextFrame(double now, int held, double refresh) {
  std::lock_guard<std::mutex> guard(m_lock);
  const double margin = EarlyMargin(refresh);
  const size_t take =
      FramesToTake(m_queue.size(), [&](size_t i) { return m_queue[i]->dueSec + margin; }, now,
                   held, m_clock.Interval(), refresh);
  if (take == 0)
    return nullptr;
  m_skipped += static_cast<UINT32>(take - 1);
  FramePtr frame = m_queue[take - 1];
  m_queue.erase(m_queue.begin(), m_queue.begin() + take);
  return frame;
}

FramePtr Capture::NextFrameBlended(double now, double refresh, FramePtr &next, float &share) {
  std::lock_guard<std::mutex> guard(m_lock);
  // One refresh later than otherwise, because the next picture has to be here already
  // when the refresh in which it starts is drawn.
  const auto startsIn = [&](const FramePtr &f) { return f->dueSec + refresh - now; };
  size_t take = 0;
  while (take < m_queue.size() && startsIn(m_queue[take]) <= 0.0)
    ++take;
  FramePtr frame;
  if (take > 0) {
    m_skipped += static_cast<UINT32>(take - 1);
    frame = m_queue[take - 1];
    m_queue.erase(m_queue.begin(), m_queue.begin() + take);
  }
  next = nullptr;
  share = 0.0f;
  if (!m_queue.empty() && startsIn(m_queue.front()) < refresh) {
    next = m_queue.front();
    share = static_cast<float>(1.0 - startsIn(next) / refresh);
  }
  return frame;
}

double Capture::FrameInterval() {
  std::lock_guard<std::mutex> guard(m_lock);
  if (m_sourceFps != 0.0)
    return 1.0 / m_sourceFps;
  return m_rate.Seconds() > kRateSeconds ? VideoInterval(m_rate.Interval()) : m_clock.Interval();
}

bool Capture::RateKnown() {
  std::lock_guard<std::mutex> guard(m_lock);
  // A rate that no video has is more often a measurement that went wrong.
  const bool usual = VideoInterval(m_rate.Interval()) != m_rate.Interval();
  return m_sourceFps != 0.0 || m_rate.Seconds() > (usual ? kRateSeconds : 25.0);
}

double Capture::MeasuredFps() {
  std::lock_guard<std::mutex> guard(m_lock);
  return m_arrivals.Seconds() > 2.0 ? 1.0 / m_arrivals.Interval() : 0.0;
}

double Capture::SourceFps(double seconds) {
  std::lock_guard<std::mutex> guard(m_lock);
  return m_rate.Seconds() > seconds ? 1.0 / m_rate.Interval() : 0.0;
}

void Capture::SetSourceFps(double fps) {
  std::lock_guard<std::mutex> guard(m_lock);
  if (std::abs(fps * m_clock.Interval() - 1.0) > 0.01)
    return; // the card sends another rate than it gets
  m_sourceFps = fps;
  m_clock.SetInterval(1.0 / fps);
}

bool Capture::NoSignal() {
  LARGE_INTEGER now;
  QueryPerformanceCounter(&now);
  std::lock_guard<std::mutex> guard(m_lock);
  return m_wasGone || m_inputGone ||
         (m_received > 0 && now.QuadPart / m_qpcFrequency - m_lastArrivalSec > SignalWatch::kSilence);
}
