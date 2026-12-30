#include "VideoEncoder.h"
#include "Log.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <codecapi.h>
#include <deque>
#include <cstdio>
#include <iterator>
#include <mfapi.h>
#include <mferror.h>
#include <mutex>
#include <numeric>
#include <strmif.h>
#include <utility>
#include <vector>

namespace {
double NowMs() {
  LARGE_INTEGER now, frequency;
  QueryPerformanceCounter(&now);
  QueryPerformanceFrequency(&frequency);
  return now.QuadPart * 1000.0 / frequency.QuadPart;
}

constexpr DWORD kPatienceMs = 3000; // an encoder that does nothing for this long is stuck

// A step that must succeed. Says in the log which one did not.
bool Worked(HRESULT hr, const char *step) {
  if (FAILED(hr))
    Log("Recording: %s failed, 0x%08lX", step, static_cast<unsigned long>(hr));
  return SUCCEEDED(hr);
}

std::vector<ComPtr<IMFActivate>> Find(const GUID &category, const GUID &major, const GUID &codec,
                                      UINT32 flags, const LUID *card = nullptr) {
  const MFT_REGISTER_TYPE_INFO type = {major, codec};
  IMFActivate **list = nullptr;
  UINT32 count = 0;
  ComPtr<IMFAttributes> attributes;
  if (card && SUCCEEDED(MFCreateAttributes(&attributes, 1)))
    attributes->SetBlob(MFT_ENUM_ADAPTER_LUID, reinterpret_cast<const UINT8 *>(card), sizeof(*card));
  MFTEnum2(category, flags | MFT_ENUM_FLAG_SORTANDFILTER, nullptr, &type, attributes.Get(), &list,
           &count);
  std::vector<ComPtr<IMFActivate>> found(count);
  for (UINT32 i = 0; i < count; ++i)
    found[i].Attach(list[i]);
  CoTaskMemFree(list);
  return found;
}

std::string TextOf(IMFAttributes *attributes, const GUID &key) {
  wchar_t wide[128] = L"";
  char text[256] = "";
  if (SUCCEEDED(attributes->GetString(key, wide, static_cast<UINT32>(std::size(wide)), nullptr)))
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, text, sizeof(text), nullptr, nullptr);
  return text;
}

// Fetches one encoded piece. MF_E_TRANSFORM_NEED_MORE_INPUT = there is none.
HRESULT Fetch(IMFTransform *transform, DWORD stream, ComPtr<IMFSample> &sample) {
  MFT_OUTPUT_STREAM_INFO info = {};
  transform->GetOutputStreamInfo(stream, &info);
  MFT_OUTPUT_DATA_BUFFER data = {};
  data.dwStreamID = stream;
  sample.Reset();
  if (!(info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES))) {
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateSample(&sample)) ||
        FAILED(MFCreateMemoryBuffer(std::max<DWORD>(info.cbSize, 8192), &buffer)))
      return E_OUTOFMEMORY;
    sample->AddBuffer(buffer.Get());
    data.pSample = sample.Get();
  }
  DWORD status = 0;
  const HRESULT hr = transform->ProcessOutput(0, 1, &data, &status);
  if (data.pEvents)
    data.pEvents->Release();
  if (data.pSample && data.pSample != sample.Get())
    sample.Attach(data.pSample);
  return hr;
}

template <typename F> bool WithBytes(IMFSample *sample, F &&use) {
  ComPtr<IMFMediaBuffer> buffer;
  BYTE *data = nullptr;
  DWORD size = 0;
  if (!Worked(sample->ConvertToContiguousBuffer(&buffer), "Reading from the encoder") ||
      !Worked(buffer->Lock(&data, nullptr, &size), "Reading from the encoder"))
    return false;
  use(data, size);
  buffer->Unlock();
  return true;
}
} // namespace

// What the encoder has to say. Asking it again and again with Sleep() in between isn't enough:
// that takes up to 16 ms, nearly the whole time of a frame.
class VideoEncoder::Events : public IMFAsyncCallback {
public:
  explicit Events(ComPtr<IMFMediaEventGenerator> source)
      : m_source(source), m_ready(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {}
  HRESULT Start() { return m_source->BeginGetEvent(this, nullptr); }
  void Stop() {
    std::lock_guard<std::mutex> guard(m_lock);
    m_source.Reset();
  }
  void Wait(DWORD milliseconds) { WaitForSingleObject(m_ready, milliseconds); }
  // MF_E_NO_EVENTS_AVAILABLE = there is nothing new.
  HRESULT Next(ComPtr<IMFMediaEvent> &event) {
    std::lock_guard<std::mutex> guard(m_lock);
    if (m_waiting.empty())
      return FAILED(m_error) ? m_error : MF_E_NO_EVENTS_AVAILABLE;
    event = m_waiting.front();
    m_waiting.pop_front();
    return S_OK;
  }

  STDMETHODIMP QueryInterface(REFIID iid, void **object) override {
    if (iid != __uuidof(IUnknown) && iid != __uuidof(IMFAsyncCallback)) {
      *object = nullptr;
      return E_NOINTERFACE;
    }
    *object = static_cast<IMFAsyncCallback *>(this);
    AddRef();
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++m_references; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG left = --m_references;
    if (left == 0)
      delete this;
    return left;
  }
  STDMETHODIMP GetParameters(DWORD *, DWORD *) override { return E_NOTIMPL; }
  STDMETHODIMP Invoke(IMFAsyncResult *result) override {
    ComPtr<IMFMediaEventGenerator> source;
    {
      std::lock_guard<std::mutex> guard(m_lock);
      source = m_source;
    }
    if (!source)
      return S_OK;
    ComPtr<IMFMediaEvent> event;
    HRESULT hr = source->EndGetEvent(result, &event);
    {
      std::lock_guard<std::mutex> guard(m_lock);
      if (SUCCEEDED(hr))
        m_waiting.push_back(event);
    }
    if (SUCCEEDED(hr))
      hr = source->BeginGetEvent(this, nullptr);
    if (FAILED(hr)) {
      std::lock_guard<std::mutex> guard(m_lock);
      m_error = hr;
    }
    SetEvent(m_ready);
    return S_OK;
  }

private:
  virtual ~Events() { CloseHandle(m_ready); }

  std::atomic<ULONG> m_references{0};
  std::mutex m_lock;
  ComPtr<IMFMediaEventGenerator> m_source;
  std::deque<ComPtr<IMFMediaEvent>> m_waiting;
  HRESULT m_error = S_OK;
  HANDLE m_ready;
};

VideoEncoder::VideoEncoder() = default;
VideoEncoder::~VideoEncoder() { Close(); }

UINT VideoEncoder::BindFlags() const {
  ComPtr<IMFAttributes> attributes;
  UINT32 flags = 0;
  if (m_transform && SUCCEEDED(m_transform->GetInputStreamAttributes(m_in, &attributes)))
    attributes->GetUINT32(MF_SA_D3D11_BINDFLAGS, &flags);
  return flags;
}

void VideoEncoder::Wait(DWORD milliseconds) {
  if (m_events)
    m_events->Wait(milliseconds);
}

double VideoEncoder::TakeWaited() { return std::exchange(m_waitedMs, 0.0); }

bool VideoEncoder::Open(Format format, IMFDXGIDeviceManager *manager,
                        const DXGI_ADAPTER_DESC &card, Way first, Output output) {
  m_output = std::move(output);
  m_format = format;
  m_duration = std::llround(format.interval * 1e7);
  const GUID category = MFT_CATEGORY_VIDEO_ENCODER;
  for (const bool hevc : {true, false}) {
    m_format.hevc = hevc;
    if (first == Way::Processor || (hevc && !format.hevc))
      continue;
    const GUID codec = hevc ? MFVideoFormat_HEVC : MFVideoFormat_H264;
    std::vector<ComPtr<IMFActivate>> found =
        Find(category, MFMediaType_Video, codec, MFT_ENUM_FLAG_HARDWARE, &card.AdapterLuid);
    if (found.empty()) {
      // Not every driver says which card its encoder is on, but it says who made it.
      char maker[16];
      snprintf(maker, sizeof(maker), "VEN_%04X", card.VendorId);
      for (const auto &activate :
           Find(category, MFMediaType_Video, codec, MFT_ENUM_FLAG_HARDWARE))
        if (TextOf(activate.Get(), MFT_ENUM_HARDWARE_VENDOR_ID_Attribute) == maker)
          found.push_back(activate);
    }
    for (const Way way : {Way::Textures, Way::Memory})
      for (const auto &activate : found)
        if (way >= first && Try(activate.Get(), way, manager))
          return true;
    Log("Recording: this graphics card has no working %s encoder", hevc ? "H.265" : "H.264");
  }
  for (const auto &activate :
       Find(category, MFMediaType_Video, MFVideoFormat_H264, MFT_ENUM_FLAG_SYNCMFT))
    if (Try(activate.Get(), Way::Processor, nullptr))
      return true;
  return false;
}

bool VideoEncoder::Try(IMFActivate *activate, Way way, IMFDXGIDeviceManager *manager) {
  Close();
  m_way = way;
  m_name = TextOf(activate, MFT_FRIENDLY_NAME_Attribute);
  Log("Recording: trying %s%s", m_name.c_str(), way == Way::Memory ? " through memory" : "");
  if (!Worked(activate->ActivateObject(IID_PPV_ARGS(&m_transform)), "Opening the encoder"))
    return false;
  m_activate = activate;
  if (m_transform->GetStreamIDs(1, &m_in, 1, &m_out) != S_OK)
    m_in = m_out = 0;
  bool good = true;
  if (way != Way::Processor) {
    ComPtr<IMFAttributes> attributes;
    ComPtr<IMFMediaEventGenerator> source;
    good = Worked(m_transform->GetAttributes(&attributes), "Asking the encoder") &&
           Worked(attributes->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE), "Unlocking the encoder") &&
           Worked(m_transform.As(&source), "Asking the encoder for events") &&
           (way == Way::Memory ||
            Worked(m_transform->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER,
                                               reinterpret_cast<ULONG_PTR>(manager)),
                   "Giving the graphics card to the encoder"));
    if (good) {
      m_events = new Events(source);
      good = Worked(m_events->Start(), "Asking the encoder for events");
    }
  }
  good = good && (Configure(true) || Configure(false)) &&
         Worked(m_transform->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0),
                "Starting the encoder") &&
         Worked(m_transform->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0),
                "Starting the encoder");
  if (!good)
    Close();
  return good;
}

bool VideoEncoder::Configure(bool withColors) {
  const UINT32 length = static_cast<UINT32>(std::lround(m_format.interval * 240000.0)),
               common240000 = std::gcd(length, 240000u); // such as 24000 / 1001
  const auto common = [&](IMFMediaType *type) {
    type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(type, MF_MT_FRAME_SIZE, m_format.width, m_format.height);
    MFSetAttributeRatio(type, MF_MT_FRAME_RATE, 240000 / common240000, length / common240000);
    MFSetAttributeRatio(type, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    if (withColors) {
      type->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
      type->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
      type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
      type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
    }
  };
  // What an encoder doesn't know, it leaves at its own choice.
  ComPtr<ICodecAPI> settings;
  if (SUCCEEDED(m_transform.As(&settings))) {
    const auto set = [&](const GUID &name, UINT32 number) {
      VARIANT value = {};
      value.vt = VT_UI4;
      value.ulVal = number;
      return SUCCEEDED(settings->SetValue(&name, &value));
    };
    if (!set(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_PeakConstrainedVBR))
      set(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_CBR);
    set(CODECAPI_AVEncCommonMeanBitRate, m_format.bitsPerSecond);
    set(CODECAPI_AVEncCommonMaxBitRate, m_format.bitsPerSecond * 2);
    set(CODECAPI_AVEncMPVGOPSize, std::lround(2.0 / m_format.interval)); // for quick seeking
    set(CODECAPI_AVEncMPVDefaultBPictureCount, 0);
  }
  ComPtr<IMFMediaType> out, in;
  if (FAILED(MFCreateMediaType(&out)) || FAILED(MFCreateMediaType(&in)))
    return false;
  common(out.Get());
  out->SetGUID(MF_MT_SUBTYPE, m_format.hevc ? MFVideoFormat_HEVC : MFVideoFormat_H264);
  out->SetUINT32(MF_MT_AVG_BITRATE, m_format.bitsPerSecond);
  out->SetUINT32(MF_MT_MPEG2_PROFILE, m_format.hevc ? 1 /* Main */ : eAVEncH264VProfile_High);
  common(in.Get());
  in->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
  return Worked(m_transform->SetOutputType(m_out, out.Get(), 0), "Setting the encoder's format") &&
         Worked(m_transform->SetInputType(m_in, in.Get(), 0), "Setting the encoder's input");
}

bool VideoEncoder::TakeOutput() {
  ComPtr<IMFSample> sample;
  while (true) {
    const HRESULT hr = Fetch(m_transform.Get(), m_out, sample);
    if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
      return true;
    if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
      ComPtr<IMFMediaType> type;
      if (!Worked(m_transform->GetOutputAvailableType(m_out, 0, &type), "Following the encoder") ||
          !Worked(m_transform->SetOutputType(m_out, type.Get(), 0), "Following the encoder"))
        return false;
      if (m_events)
        return true; // it tells when there is more
      continue;
    }
    if (!Worked(hr, "Encoding"))
      return false;
    LONGLONG time = 0;
    sample->GetSampleTime(&time);
    // Some give the parameter sets only here and not with the first frame.
    ComPtr<IMFMediaType> type;
    UINT8 *header = nullptr;
    UINT32 headerSize = 0;
    if (!m_drained && SUCCEEDED(m_transform->GetOutputCurrentType(m_out, &type)) &&
        SUCCEEDED(type->GetAllocatedBlob(MF_MT_MPEG_SEQUENCE_HEADER, &header, &headerSize))) {
      m_output(header, headerSize, SIZE_MAX);
      CoTaskMemFree(header);
    }
    const auto frame = static_cast<size_t>((time + m_duration / 2) / m_duration);
    if (!WithBytes(sample.Get(), [&](const BYTE *data, DWORD size) { m_output(data, size, frame); }))
      return false;
    if (m_events)
      return true;
  }
}

bool VideoEncoder::Collect() {
  if (!m_events)
    return TakeOutput();
  ComPtr<IMFMediaEvent> event;
  while (true) {
    const HRESULT hr = m_events->Next(event);
    if (hr == MF_E_NO_EVENTS_AVAILABLE)
      return true;
    MediaEventType type = MEUnknown;
    HRESULT status = S_OK;
    if (!Worked(hr, "Waiting for the encoder") || FAILED(event->GetType(&type)))
      return false;
    event->GetStatus(&status);
    if (type == METransformNeedInput)
      ++m_wanted;
    else if (type == METransformHaveOutput && !TakeOutput())
      return false;
    else if (type == METransformDrainComplete)
      m_drained = true;
    else if (type == MEError)
      return Worked(FAILED(status) ? status : E_FAIL, "Encoding");
  }
}

bool VideoEncoder::Encode(IMFSample *sample, size_t frame) {
  sample->SetSampleTime(static_cast<LONGLONG>(frame) * m_duration);
  sample->SetSampleDuration(m_duration);
  if (!m_events) {
    HRESULT hr = m_transform->ProcessInput(m_in, sample, 0);
    if (hr == MF_E_NOTACCEPTING) {
      if (!TakeOutput())
        return false;
      hr = m_transform->ProcessInput(m_in, sample, 0);
    }
    return Worked(hr, "Encoding") && TakeOutput();
  }
  const double since = NowMs();
  while (true) {
    if (!Collect())
      return false;
    if (m_wanted > 0)
      break;
    if (NowMs() - since > kPatienceMs)
      return Worked(HRESULT_FROM_WIN32(ERROR_TIMEOUT), "Waiting for the encoder");
    Wait(100);
  }
  m_waitedMs += NowMs() - since;
  --m_wanted;
  return Worked(m_transform->ProcessInput(m_in, sample, 0), "Encoding");
}

bool VideoEncoder::Finish() {
  if (!m_transform)
    return true;
  m_drained = false;
  bool good = SUCCEEDED(m_transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0)) &&
              Worked(m_transform->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0), "Finishing the video") &&
              Collect();
  const double since = NowMs();
  while (good && m_events && !m_drained) {
    Wait(100);
    good = Collect() && NowMs() - since < kPatienceMs;
  }
  Close();
  return good;
}

void VideoEncoder::Close() {
  if (m_events)
    m_events->Stop();
  m_events.Reset();
  m_transform.Reset();
  if (m_activate)
    m_activate->ShutdownObject();
  m_activate.Reset();
  m_wanted = 0;
}

bool SoundEncoder::Open(Output output) {
  m_output = std::move(output);
  m_frames = 0;
  for (const auto &activate :
       Find(MFT_CATEGORY_AUDIO_ENCODER, MFMediaType_Audio, MFAudioFormat_AAC, MFT_ENUM_FLAG_SYNCMFT)) {
    ComPtr<IMFMediaType> in, out;
    if (!Worked(activate->ActivateObject(IID_PPV_ARGS(&m_transform)), "Opening the sound encoder") ||
        FAILED(MFCreateMediaType(&in)) || FAILED(MFCreateMediaType(&out)))
      continue;
    for (IMFMediaType *type : {in.Get(), out.Get()}) {
      type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
      type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, kRate);
      type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
      type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    }
    in->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    in->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
    in->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, kRate * 4);
    out->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
    out->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 24000); // 192 kbit/s, the most it offers
    if (Worked(m_transform->SetInputType(0, in.Get(), 0), "Setting the sound encoder's input") &&
        Worked(m_transform->SetOutputType(0, out.Get(), 0), "Setting the sound encoder's format"))
      return true;
  }
  m_transform.Reset();
  return false;
}

bool SoundEncoder::Encode(const float *samples, size_t frames) {
  ComPtr<IMFSample> sample;
  ComPtr<IMFMediaBuffer> buffer;
  BYTE *data = nullptr;
  const DWORD size = static_cast<DWORD>(frames * 4);
  if (FAILED(MFCreateSample(&sample)) || FAILED(MFCreateMemoryBuffer(size, &buffer)) ||
      FAILED(buffer->Lock(&data, nullptr, nullptr)))
    return false;
  for (size_t i = 0; i < frames * 2; ++i)
    reinterpret_cast<int16_t *>(data)[i] =
        static_cast<int16_t>(std::lround(std::clamp(samples[i], -1.0f, 1.0f) * 32767.0f));
  buffer->Unlock();
  buffer->SetCurrentLength(size);
  sample->AddBuffer(buffer.Get());
  sample->SetSampleTime(static_cast<LONGLONG>(m_frames * 10000000 / kRate));
  sample->SetSampleDuration(static_cast<LONGLONG>(frames * 10000000 / kRate));
  m_frames += frames;
  return Worked(m_transform->ProcessInput(0, sample.Get(), 0), "Encoding the sound") && TakeOutput();
}

bool SoundEncoder::TakeOutput() {
  ComPtr<IMFSample> sample;
  while (true) {
    const HRESULT hr = Fetch(m_transform.Get(), 0, sample);
    if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
      return true;
    if (!Worked(hr, "Encoding the sound") ||
        !WithBytes(sample.Get(), [&](const BYTE *data, DWORD size) { m_output(data, size); }))
      return false;
  }
}

bool SoundEncoder::Finish() {
  const bool good = !m_transform ||
                    (SUCCEEDED(m_transform->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0)) &&
                     TakeOutput());
  m_transform.Reset();
  return good;
}
