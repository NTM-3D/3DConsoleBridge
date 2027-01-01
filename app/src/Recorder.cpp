#include "Recorder.h"
#include "Log.h"
#include "Renderer.h"
#include "Shaders.h"
#include "SoundBuffer.h"
#include "VideoEncoder.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <d3d10.h>
#include <d3dcompiler.h>
#include <deque>
#include <mfapi.h>
#include <mferror.h>

namespace {
constexpr double kSoundBehindSec = 0.5;  // sound is taken this long after it was captured
constexpr double kIdleSec = 60.0;        // without a signal, until the file is closed
constexpr double kShortestSec = 5.0;     // files that are shorter are not kept after a change
constexpr uint64_t kFreeBytes = 1ull << 30; // left on the disk
constexpr uint64_t kFat32Bytes = 4000ull << 20; // no file on such a disk can be 4 GB

double NowSec() {
  LARGE_INTEGER now, frequency;
  QueryPerformanceCounter(&now);
  QueryPerformanceFrequency(&frequency);
  return static_cast<double>(now.QuadPart) / frequency.QuadPart;
}

struct Size { unsigned width, height; };

// Of one eye, as the console sent it.
Size EyeSize(StereoLayout layout, unsigned width, unsigned height) {
  const double aspect = double(width) / height;
  if (layout == StereoLayout::FramePacking && aspect < 1.2)
    height = width * 9 / 16;
  if (layout == StereoLayout::SideBySide && aspect > 2.5)
    width /= 2;
  if (layout == StereoLayout::TopAndBottom && aspect < 1.2)
    height /= 2;
  return {width & ~1u, height & ~1u};
}

const wchar_t *FormatName(RecordFormat format) {
  switch (format) {
  case RecordFormat::HalfSideBySide:   return L"Half SBS";
  case RecordFormat::FullTopAndBottom: return L"Full OU";
  case RecordFormat::HalfTopAndBottom: return L"Half OU";
  default:                             return L"Full SBS";
  }
}

ComPtr<ID3DBlob> Compile(const char *entry, const char *target) {
  const std::string code = std::string(kShaderCode) + kRecordShaderCode;
  ComPtr<ID3DBlob> result, errors;
  D3DCompile(code.data(), code.size(), nullptr, nullptr, nullptr, entry, target, 0, 0, &result,
             &errors);
  if (!result && errors) // otherwise only warnings
    Log("Recording: %s", static_cast<const char *>(errors->GetBufferPointer()));
  return result;
}
} // namespace

struct Recorder::Worker {
  Recorder &owner;
  const RecordOptions options;
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> context;
  ComPtr<IMFDXGIDeviceManager> manager;
  DXGI_ADAPTER_DESC card = {};
  ComPtr<ID3D11VertexShader> vertexShader;
  ComPtr<ID3D11PixelShader> lumaShader, chromaShader;
  ComPtr<ID3D11SamplerState> sampler;
  ComPtr<ID3D11Buffer> config;

  std::wstring folder;
  std::wstring begun; // date and time, for the names
  int part = 0;
  VideoEncoder::Way way = VideoEncoder::Way::Textures; // the first that is worth trying
  bool fat32 = false;

  // The file that is being written
  struct Current {
    std::wstring name;
    Mp4File file;
    VideoEncoder video;
    SoundEncoder sound;
    bool stereo = false;
    Size eye = {}, size = {};
    double interval = 0.0;
    RecordTimes times;
    bool encodes = false; // the encoder has given something
    ComPtr<IMFVideoSampleAllocatorEx> allocator; // textures for the encoder
    ComPtr<ID3D11Texture2D> planes[2], staging[2]; // for memory
  };
  std::unique_ptr<Current> file;
  int run = 0;               // the last one of which something was recorded
  double soundFrom = 0.0;    // in time of the PC: from where on sound is missing in the file
  double pictureUntil = 0.0; // and until when there is video
  uint64_t soundSamples = 0; // in this file
  double seconds = 0.0;      // in files that are finished
  uint32_t lost = 0;         // in files that are finished
  double convertMs = 0.0, waitedMs = 0.0; // for all frames of this file
  double openedSec = 0.0;    // when the file was ready
  double checkedDiskSec = 0.0;
  SoundBuffer buffer{SoundEncoder::kRate};

  Worker(Recorder &recorder, const RecordOptions &o) : owner(recorder), options(o) {}

  bool Fail(const char *text) {
    owner.SetText(text);
    Log("Recording: %s", text);
    return false;
  }

  bool Open(ID3D11Device *source) {
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    UINT token = 0;
    if (FAILED(source->QueryInterface(IID_PPV_ARGS(&dxgi))) || FAILED(dxgi->GetAdapter(&adapter)) ||
        FAILED(adapter->GetDesc(&card)) ||
        FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                 D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                 &level, 1, D3D11_SDK_VERSION, &device, nullptr, &context)) ||
        FAILED(MFCreateDXGIDeviceManager(&token, &manager)) ||
        FAILED(manager->ResetDevice(device.Get(), token)))
      return Fail("The graphics card can't be used for recording");
    ComPtr<ID3D10Multithread> multithread;
    if (SUCCEEDED(device.As(&multithread)))
      multithread->SetMultithreadProtected(TRUE);
    if (SUCCEEDED(device.As(&dxgi)))
      dxgi->SetGPUThreadPriority(-7); // playing comes first

    const ComPtr<ID3DBlob> vs = Compile("VSMain", "vs_5_0"), luma = Compile("PSLuma", "ps_5_0"),
                           chroma = Compile("PSChroma", "ps_5_0");
    D3D11_BUFFER_DESC constants = {sizeof(ShaderConfig), D3D11_USAGE_DEFAULT,
                                   D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    D3D11_SAMPLER_DESC linear = {};
    linear.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    linear.AddressU = linear.AddressV = linear.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    if (!vs || !luma || !chroma ||
        FAILED(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr,
                                          &vertexShader)) ||
        FAILED(device->CreatePixelShader(luma->GetBufferPointer(), luma->GetBufferSize(), nullptr,
                                         &lumaShader)) ||
        FAILED(device->CreatePixelShader(chroma->GetBufferPointer(), chroma->GetBufferSize(),
                                         nullptr, &chromaShader)) ||
        FAILED(device->CreateBuffer(&constants, nullptr, &config)) ||
        FAILED(device->CreateSamplerState(&linear, &sampler)))
      return Fail("The graphics card can't be used for recording");

    SYSTEMTIME now;
    GetLocalTime(&now);
    wchar_t text[64];
    swprintf(text, std::size(text), L"%04d-%02d-%02d %02d.%02d.%02d", now.wYear, now.wMonth,
             now.wDay, now.wHour, now.wMinute, now.wSecond);
    begun = text;
    folder = BesideProgram(L"Recordings");
    if (!CreateDirectoryW(folder.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
      return Fail("The folder Recordings can't be made next to the program");
    wchar_t root[MAX_PATH] = L"", system[32] = L"";
    GetVolumePathNameW(folder.c_str(), root, MAX_PATH);
    GetVolumeInformationW(root, nullptr, 0, nullptr, nullptr, nullptr, system,
                          static_cast<DWORD>(std::size(system)));
    fat32 = wcscmp(system, L"FAT32") == 0;
    return true;
  }

  // ---- Files

  std::wstring PathOf(const std::wstring &name) const { return folder + L"\\" + name; }

  bool OpenFile(const Frame &frame, bool stereo, Size eye) {
    file = std::make_unique<Current>();
    file->stereo = stereo;
    file->eye = eye;
    file->interval = frame.view.interval;
    const bool side = options.format == RecordFormat::FullSideBySide,
               over = options.format == RecordFormat::FullTopAndBottom;
    file->size = {eye.width * (side && stereo ? 2 : 1), eye.height * (over && stereo ? 2 : 1)};
    soundSamples = 0;

    ++part;
    std::wstring name = begun;
    if (part > 1)
      name += L" part " + std::to_wstring(part);
    name += L" -";
    if (!options.oneFile)
      name += L" " + std::to_wstring(eye.height) + L"p";
    name += stereo ? std::wstring(L" 3D ") + FormatName(options.format) : L" 2D";
    file->name = name + L".mp4";

    const double interval = VideoInterval(frame.view.interval);
    VideoEncoder::Format format;
    format.width = file->size.width;
    format.height = file->size.height;
    format.interval = interval;
    format.hevc = options.hevc;
    // Bits per pixel at which games still look clean. H.264 needs more for the same.
    format.bitsPerSecond = static_cast<unsigned>(double(format.width) * format.height / interval *
                                                 (options.hevc ? 0.2 : 0.35));
    const double started = NowSec();
    owner.m_part = part;
    owner.m_seconds = 0.0;
    owner.m_lost = 0;
    convertMs = waitedMs = 0.0;
    const auto writeVideo = [f = file.get()](const uint8_t *data, size_t size, size_t number) {
      f->encodes = true;
      if (number == SIZE_MAX)
        f->file.AddHeader(data, size);
      else if (number < f->times.Count())
        f->file.AddVideo(data, size, number);
    };
    if (!file->video.Open(format, manager.Get(), card, way, writeVideo))
      return Drop("No video encoder works on this PC");
    if (!file->file.Open(PathOf(file->name).c_str(), file->video.Hevc()))
      return Drop("The recording can't be saved in the program's folder");
    if (!file->sound.Open([f = file.get()](const uint8_t *data, size_t size) {
          f->file.AddSound(data, size);
        }))
      return Drop("Windows' sound encoder can't be used");
    if (!(file->video.Uses() == VideoEncoder::Way::Textures ? MakeTextures() : MakePlanes()))
      return EncoderFailed();

    Log("Recording: %ls, %ux%u, %s, %.0f Mbit/s, ready after %.0f ms",
        file->name.c_str(), file->size.width, file->size.height,
        file->video.Name().c_str(), format.bitsPerSecond * 1e-6, (NowSec() - started) * 1000.0);
    owner.SetText(file->video.Uses() == VideoEncoder::Way::Processor ? "No encoder on this graphics card, the processor does it"
                  : options.hevc && !file->video.Hevc()
                      ? "This graphics card has no H.265, recording H.264"
                      : "");
    return true;
  }

  bool Drop(const char *text) {
    const std::wstring path = PathOf(file->name);
    file.reset();
    DeleteFileW(path.c_str());
    return Fail(text);
  }

  // One that never gave anything can't do it this way: the next frame tries the next one.
  bool EncoderFailed() {
    if (file->encodes || file->video.Uses() == VideoEncoder::Way::Processor)
      return Fail("The video encoder failed");
    way = file->video.Uses() == VideoEncoder::Way::Textures ? VideoEncoder::Way::Memory
                                                            : VideoEncoder::Way::Processor;
    soundFrom = 0.0;
    const std::wstring path = PathOf(file->name);
    file.reset();
    DeleteFileW(path.c_str());
    --part;
    return true;
  }

  // `changed` = because the console sends something else, not because the user stopped it.
  bool CloseFile(bool changed) {
    if (!file)
      return true;
    TakeSound(pictureUntil);
    const bool empty = file->times.Count() == 0;
    const bool encoded = file->video.Finish() && file->sound.Finish();
    uint32_t timescale = 0;
    bool good = false;
    double length = 0.0;
    if (!empty) {
      const std::vector<int64_t> times = file->times.Compute(timescale);
      length = double(times.back()) / timescale;
      good = file->file.Finish(file->size.width, file->size.height, times, timescale,
                               SoundEncoder::kRate, SoundEncoder::kPriming);
    }
    const bool keep = good && (!changed || length >= kShortestSec);
    const double count = std::max<double>(1.0, double(file->times.Count()));
    lost += owner.m_lost;
    Log("Recording: %ls %s, %.1f s, %zu frames, %u lost, %.1f MB, per frame %.1f ms to convert "
        "it and %.1f ms waiting for the encoder%s", file->name.c_str(),
        keep ? "saved" : empty ? "is empty" : good ? "not kept, too short" : "FAILED", length, file->times.Count(),
        owner.m_lost.load(), file->file.Size() / 1048576.0, convertMs / count, waitedMs / count,
        encoded ? "" : ", the encoder failed at the end");
    const std::wstring path = PathOf(file->name);
    file.reset();
    if (keep) {
      seconds += length;
    } else {
      DeleteFileW(path.c_str());
      --part;
    }
    return good || empty || Fail("A recording could not be saved");
  }

  // ---- Video

  bool MakeTextures() {
    ComPtr<IMFMediaType> type;
    ComPtr<IMFAttributes> attributes;
    const UINT32 wanted = file->video.BindFlags();
    const auto make = [&](UINT32 flags) {
      return SUCCEEDED(attributes->SetUINT32(MF_SA_D3D11_BINDFLAGS, flags)) &&
             SUCCEEDED(file->allocator->InitializeSampleAllocatorEx(4, 16, attributes.Get(),
                                                                    type.Get()));
    };
    return SUCCEEDED(MFCreateVideoSampleAllocatorEx(IID_PPV_ARGS(&file->allocator))) &&
           SUCCEEDED(file->allocator->SetDirectXManager(manager.Get())) &&
           SUCCEEDED(MFCreateMediaType(&type)) && SUCCEEDED(MFCreateAttributes(&attributes, 2)) &&
           SUCCEEDED(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) &&
           SUCCEEDED(type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12)) &&
           SUCCEEDED(MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, file->size.width,
                                        file->size.height)) &&
           SUCCEEDED(attributes->SetUINT32(MF_SA_D3D11_USAGE, D3D11_USAGE_DEFAULT)) &&
           (make(D3D11_BIND_RENDER_TARGET | wanted) || (wanted && make(D3D11_BIND_RENDER_TARGET)));
  }

  bool MakePlanes() {
    for (int i = 0; i < 2; ++i) {
      D3D11_TEXTURE2D_DESC desc = {};
      desc.Width = file->size.width >> i;
      desc.Height = file->size.height >> i;
      desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
      desc.Format = i == 0 ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_R8G8_UNORM;
      desc.BindFlags = D3D11_BIND_RENDER_TARGET;
      if (FAILED(device->CreateTexture2D(&desc, nullptr, &file->planes[i])))
        return false;
      desc.Usage = D3D11_USAGE_STAGING;
      desc.BindFlags = 0;
      desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      if (FAILED(device->CreateTexture2D(&desc, nullptr, &file->staging[i])))
        return false;
    }
    return true;
  }

  // The captured frame as this device sees it.
  static bool OpenSlot(ID3D11Device *device, Slot &slot) {
    ComPtr<ID3D11Texture2D> texture;
    return slot.view || (SUCCEEDED(device->OpenSharedResource(slot.handle, IID_PPV_ARGS(&texture))) &&
                         SUCCEEDED(texture.As(&slot.viewMutex)) &&
                         SUCCEEDED(device->CreateShaderResourceView(texture.Get(), nullptr,
                                                                    &slot.view)));
  }

  // Draws one plane of the encoder's frame.
  bool DrawPlane(ID3D11Texture2D *target, UINT slice, int plane, ID3D11ShaderResourceView *input) {
    D3D11_TEXTURE2D_DESC desc;
    target->GetDesc(&desc);
    D3D11_RENDER_TARGET_VIEW_DESC view = {};
    view.Format = plane == 0 ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_R8G8_UNORM;
    view.ViewDimension = desc.ArraySize > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DARRAY
                                            : D3D11_RTV_DIMENSION_TEXTURE2D;
    if (desc.ArraySize > 1) {
      view.Texture2DArray.FirstArraySlice = slice;
      view.Texture2DArray.ArraySize = 1;
    }
    ComPtr<ID3D11RenderTargetView> rtv;
    if (FAILED(device->CreateRenderTargetView(target, &view, &rtv)))
      return false;
    const D3D11_VIEWPORT viewport = {0.0f, 0.0f, float(file->size.width >> plane),
                                     float(file->size.height >> plane), 0.0f, 1.0f};
    context->RSSetViewports(1, &viewport);
    context->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vertexShader.Get(), nullptr, 0);
    context->PSSetShader(plane == 0 ? lumaShader.Get() : chromaShader.Get(), nullptr, 0);
    context->PSSetConstantBuffers(0, 1, config.GetAddressOf());
    context->PSSetSamplers(0, 1, sampler.GetAddressOf());
    context->PSSetShaderResources(0, 1, &input);
    context->Draw(3, 0);
    context->ClearState();
    return true;
  }

  void Configure(const Frame &frame) {
    const RecordView &v = frame.view;
    ShaderConfig c = {};
    c.inputLayout = static_cast<int>(v.layout);
    c.outputMode = static_cast<int>(
        !file->stereo ? OutputMode::Flat
        : options.format == RecordFormat::FullSideBySide || options.format == RecordFormat::HalfSideBySide
            ? OutputMode::SideBySide
            : OutputMode::TopAndBottom);
    c.swapEyes = v.swapEyes;
    c.trimAbove = v.trimAbove;
    c.trimBelow = v.trimBelow;
    c.lowerShift = v.lowerShift;
    c.bt601 = v.bt601;
    std::copy(std::begin(v.source), std::end(v.source), c.sourceRect);
    const float picture = PictureAspect(v.layout, v.source[2], v.source[3]),
                eye = float(file->eye.width) / file->eye.height;
    c.pictureScale[0] = std::min(1.0f, picture / eye);
    c.pictureScale[1] = std::min(1.0f, eye / picture);
    context->UpdateSubresource(config.Get(), 0, nullptr, &c, 0, 0);
  }

  // A frame for the encoder, null if there was none to be had.
  ComPtr<IMFSample> Convert(const Frame &frame) {
    Slot &slot = *frame.slot;
    ComPtr<IMFSample> sample;
    if (!OpenSlot(device.Get(), slot) || slot.viewMutex->AcquireSync(1, 1000) != S_OK)
      return nullptr;
    Configure(frame);
    bool good = false;
    if (file->video.Uses() == VideoEncoder::Way::Textures) {
      HRESULT hr = file->allocator->AllocateSample(&sample);
      for (int i = 0; hr == MF_E_SAMPLEALLOCATOR_EMPTY && i < 1000; ++i) {
        file->video.Wait(1);
        if (!file->video.Collect())
          break;
        hr = file->allocator->AllocateSample(&sample);
      }
      ComPtr<IMFMediaBuffer> media;
      ComPtr<IMFDXGIBuffer> dxgi;
      ComPtr<ID3D11Texture2D> texture;
      UINT slice = 0;
      DWORD length = 0;
      good = SUCCEEDED(hr) && SUCCEEDED(sample->GetBufferByIndex(0, &media)) &&
             SUCCEEDED(media.As(&dxgi)) && SUCCEEDED(dxgi->GetResource(IID_PPV_ARGS(&texture))) &&
             SUCCEEDED(dxgi->GetSubresourceIndex(&slice)) &&
             DrawPlane(texture.Get(), slice, 0, slot.view.Get()) &&
             DrawPlane(texture.Get(), slice, 1, slot.view.Get());
      if (good && SUCCEEDED(media->GetMaxLength(&length)))
        media->SetCurrentLength(length);
    } else {
      good = DrawPlane(file->planes[0].Get(), 0, 0, slot.view.Get()) &&
             DrawPlane(file->planes[1].Get(), 0, 1, slot.view.Get());
    }
    context->Flush();
    slot.viewMutex->ReleaseSync(0);
    if (!good)
      return nullptr;
    return file->video.Uses() == VideoEncoder::Way::Textures ? sample : ReadPlanes();
  }

  ComPtr<IMFSample> ReadPlanes() {
    ComPtr<IMFSample> sample;
    ComPtr<IMFMediaBuffer> media;
    BYTE *to = nullptr;
    const UINT width = file->size.width, height = file->size.height;
    if (FAILED(MFCreateSample(&sample)) ||
        FAILED(MFCreateMemoryBuffer(width * height * 3 / 2, &media)) ||
        FAILED(media->Lock(&to, nullptr, nullptr)))
      return nullptr;
    bool good = true;
    for (int i = 0; i < 2; ++i) {
      D3D11_MAPPED_SUBRESOURCE from;
      context->CopyResource(file->staging[i].Get(), file->planes[i].Get());
      if (FAILED(context->Map(file->staging[i].Get(), 0, D3D11_MAP_READ, 0, &from))) {
        good = false;
        break;
      }
      for (UINT y = 0; y < height >> i; ++y, to += width)
        memcpy(to, static_cast<const BYTE *>(from.pData) + size_t(y) * from.RowPitch, width);
      context->Unmap(file->staging[i].Get(), 0);
    }
    media->Unlock();
    media->SetCurrentLength(width * height * 3 / 2);
    return good && SUCCEEDED(sample->AddBuffer(media.Get())) ? sample : nullptr;
  }

  // ---- Sound

  // Adds what was captured until then to the file.
  bool TakeSound(double until) {
    constexpr size_t kPart = 480;
    float samples[kPart * 2];
    while (file && soundFrom != 0.0) {
      const size_t count = std::min<size_t>(
          kPart, size_t(std::max(0.0, std::round((until - soundFrom) * SoundEncoder::kRate))));
      if (count == 0)
        break;
      buffer.Pull(samples, count, soundFrom + kSoundBehindSec, kSoundBehindSec);
      if (!file->sound.Encode(samples, count))
        return Fail("The sound could not be recorded");
      soundFrom += double(count) / SoundEncoder::kRate;
      soundSamples += count;
    }
    return true;
  }

  // ---- What happens for every frame

  bool Record(const Frame &frame) {
    const bool stereo = options.oneFile || frame.view.layout != StereoLayout::Mono;
    const Size eye = options.oneFile
                         ? Size{1920, 1080} // everything fits in it
                         : EyeSize(frame.view.layout, frame.slot->width, frame.slot->height);
    if (file && ((!options.oneFile &&
                  (stereo != file->stereo || eye.width != file->eye.width ||
                   eye.height != file->eye.height ||
                   !RecordGate::SameRate(frame.view.interval, file->interval))) ||
                 (fat32 && file->file.Size() > kFat32Bytes)) &&
        !CloseFile(true))
      return false;
    if (!file) {
      // It takes a moment, so the recording starts with the first frame after it.
      owner.m_opening = true;
      const bool good = OpenFile(frame, stereo, eye);
      owner.m_opening = false;
      openedSec = NowSec();
      return good;
    }
    if (frame.arrival < openedSec)
      return true;

    const double started = NowSec();
    ComPtr<IMFSample> sample = Convert(frame);
    convertMs += (NowSec() - started) * 1000.0;
    if (!sample) {
      if (FAILED(device->GetDeviceRemovedReason()))
        return Fail("The graphics card was restarted");
      ++owner.m_lost;
      return true;
    }
    // A card hands over a frame only once it has all of it, so it began one interval earlier.
    const double begins = frame.arrival - VideoInterval(frame.view.interval);
    if (file->times.Count() == 0 || run != frame.run) {
      TakeSound(pictureUntil);
      soundFrom = begins;
      file->times.StartRun(double(soundSamples) / SoundEncoder::kRate, frame.view.interval);
    }
    run = frame.run;
    pictureUntil = frame.arrival;
    file->times.Add(frame.arrival, frame.number);
    owner.m_seconds = double(soundSamples) / SoundEncoder::kRate +
                      std::max(0.0, pictureUntil - soundFrom);
    if (!file->video.Encode(sample.Get(), file->times.Count() - 1))
      return EncoderFailed();
    waitedMs += file->video.TakeWaited();
    if (!file->file.Good())
      return Fail("The recording can't be written, is the disk full?");
    return true;
  }

  bool CheckDisk() {
    if (NowSec() - checkedDiskSec < 2.0)
      return true;
    checkedDiskSec = NowSec();
    ULARGE_INTEGER available = {};
    return !GetDiskFreeSpaceExW(folder.c_str(), &available, nullptr, nullptr) ||
           available.QuadPart > kFreeBytes ||
           Fail("Stopped: less than 1 GB is free on the disk");
  }

  bool Step() {
    std::vector<Frame> frames;
    std::vector<SoundPart> sound;
    double presentSec = 0.0;
    {
      std::lock_guard<std::mutex> guard(owner.m_lock);
      frames.swap(owner.m_frames);
      sound.swap(owner.m_sound);
      presentSec = owner.m_presentSec;
    }
    bool good = true;
    for (Frame &frame : frames) {
      good = good && Record(frame);
      std::lock_guard<std::mutex> guard(owner.m_lock);
      frame.slot->used = false;
    }
    for (const SoundPart &part : sound) {
      buffer.Push(part.samples.data(), part.samples.size() / 2, part.firstAt);
      // In step with what arrives, because the buffer holds little more than a second.
      good = good && TakeSound(std::min(pictureUntil, part.firstAt - kSoundBehindSec));
    }
    good = good && TakeSound(std::min(pictureUntil, NowSec() - 2.0 * kSoundBehindSec)) &&
           (!file || file->video.Collect() || EncoderFailed()) && CheckDisk();
    if (good && file && !options.oneFile && NowSec() - presentSec > kIdleSec) {
      Log("Recording: no signal for %.0f s", kIdleSec);
      good = CloseFile(true);
    }
    return good;
  }
};

Recorder::~Recorder() {
  Stop();
  if (m_thread.joinable())
    m_thread.join();
  if (m_wake)
    CloseHandle(m_wake);
}

bool Recorder::Start(ID3D11Device *device, const RecordOptions &options) {
  if (m_recording || !m_done)
    return false;
  if (m_thread.joinable())
    m_thread.join();
  if (!m_wake)
    m_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  {
    std::lock_guard<std::mutex> guard(m_lock);
    m_device = device;
    device->GetImmediateContext(&m_context);
    m_gate = RecordGate();
    m_only3D = options.only3D;
    m_slots.clear();
    m_frames.clear();
    m_sound.clear();
    m_number = 0;
    m_presentSec = NowSec();
    m_copyMostMs = m_copyAllMs = 0.0;
    m_copies = 0;
    m_view = RecordView();
  }
  SetText("");
  m_opening = true;
  m_seconds = 0.0;
  m_part = 1;
  m_lost = 0;
  m_takenSec = NowSec();
  m_done = false;
  m_recording = true;
  m_thread = std::thread([this, options] { Run(options); });
  return true;
}

void Recorder::Stop() {
  m_recording = false;
  if (m_wake)
    SetEvent(m_wake);
}

void Recorder::Run(RecordOptions options) {
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
  {
    auto worker = std::make_unique<Worker>(*this, options);
    bool good = worker->Open(m_device.Get());
    m_opening = false;
    while (good && m_recording) {
      WaitForSingleObject(m_wake, 10);
      good = worker->Step();
    }
    m_recording = false;
    if (good) { // the last sound is still on its way
      Sleep(150);
      worker->Step();
    }
    good = worker->CloseFile(false) && good;
    if (good)
      SetText(worker->seconds > 0.0 ? "Saved in the folder Recordings" : "Nothing was recorded");
    std::lock_guard<std::mutex> guard(m_lock);
    Log("Recording: ended after %.1f s of video, %u frames lost, %zu buffers. Ordering the "
        "copy of a frame took %.3f ms, at most %.3f ms", worker->seconds, worker->lost,
        m_slots.size(), m_copyAllMs / std::max(1u, m_copies), m_copyMostMs);
    m_slots.clear();
    m_frames.clear();
    m_sound.clear();
    m_context.Reset();
    m_device.Reset();
  }
  CoUninitialize();
  m_done = true;
}

void Recorder::SetText(const std::string &text) {
  std::lock_guard<std::mutex> guard(m_textLock);
  m_text = text;
}

Recorder::Status Recorder::GetStatus() const {
  std::lock_guard<std::mutex> guard(m_textLock);
  return {m_part, m_seconds, m_lost, NowSec() - m_takenSec > 0.5, m_text};
}

void Recorder::SetView(const RecordView &view) {
  if (!m_recording)
    return;
  // The next refresh is as good if this one would have to wait.
  const std::unique_lock<std::mutex> guard(m_lock, std::try_to_lock);
  if (!guard)
    return;
  m_view = view;
  m_viewSec = NowSec();
}

std::shared_ptr<Recorder::Slot> Recorder::FreeSlot(ID3D11Texture2D *texture, UINT width,
                                                   UINT height) {
  for (size_t i = m_slots.size(); i-- > 0;) {
    if (m_slots[i]->used)
      continue;
    if (m_slots[i]->width == width && m_slots[i]->height == height)
      return m_slots[i];
    m_slots.erase(m_slots.begin() + i); // of another signal
  }
  if (m_slots.size() >= kSlots)
    return nullptr;
  D3D11_TEXTURE2D_DESC desc;
  texture->GetDesc(&desc);
  desc.Width = width;
  desc.Height = height;
  desc.MipLevels = desc.ArraySize = 1;
  desc.Usage = D3D11_USAGE_DEFAULT;
  desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
  desc.CPUAccessFlags = 0;
  desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
  auto slot = std::make_shared<Slot>();
  ComPtr<IDXGIResource> resource;
  if (FAILED(m_device->CreateTexture2D(&desc, nullptr, &slot->texture)) ||
      FAILED(slot->texture.As(&slot->mutex)) || FAILED(slot->texture.As(&resource)) ||
      FAILED(resource->GetSharedHandle(&slot->handle)))
    return nullptr;
  slot->width = width;
  slot->height = height;
  m_slots.push_back(slot);
  return slot;
}

void Recorder::OnFrame(ID3D11Texture2D *texture, UINT subresource, UINT width, UINT height,
                       double arrival, int steps) {
  if (!m_recording)
    return;
  const double start = NowSec();
  std::lock_guard<std::mutex> guard(m_lock);
  if (!m_context || m_view.interval == 0.0) // stopped meanwhile, or not told yet what it is
    return;
  m_number += steps;
  if (m_view.present)
    m_presentSec = arrival;
  const RecordGate::Signal signal = {static_cast<int>(m_view.layout), width, height,
                                     m_view.interval};
  // Playing can be busy for seconds with switching the display. What it said before that isn't
  // enough to begin with.
  const bool present = m_view.present && (m_gate.IsOpen() || arrival - m_viewSec < 0.5);
  if (!m_gate.Open(signal, present, arrival) ||
      (m_only3D && m_view.layout == StereoLayout::Mono) || m_opening)
    return;
  const std::shared_ptr<Slot> slot = FreeSlot(texture, width, height);
  m_takenSec = arrival;
  // 1 = it was filled, but the recorder had no use for it.
  if (!slot || (slot->mutex->AcquireSync(0, 0) != S_OK && slot->mutex->AcquireSync(1, 0) != S_OK)) {
    ++m_lost;
    return;
  }
  const D3D11_BOX box = {0, 0, 0, width, height, 1};
  m_context->CopySubresourceRegion(slot->texture.Get(), 0, 0, 0, 0, texture, subresource, &box);
  slot->mutex->ReleaseSync(1);
  slot->used = true;
  m_frames.push_back({slot, m_view, arrival, m_number, m_gate.Run()});
  SetEvent(m_wake);
  const double took = (NowSec() - start) * 1000.0;
  m_copyMostMs = std::max(m_copyMostMs, took);
  m_copyAllMs += took;
  ++m_copies;
}

void Recorder::OnSound(const float *samples, size_t frames, double firstAt) {
  if (m_done) // also taken for a moment after Stop(), for the last frames
    return;
  SoundPart part;
  part.firstAt = firstAt;
  if (samples)
    part.samples.assign(samples, samples + frames * 2);
  else
    part.samples.assign(frames * 2, 0.0f);
  std::lock_guard<std::mutex> guard(m_lock);
  if (m_context && m_sound.size() < 1000) // the recorder is stuck
    m_sound.push_back(std::move(part));
}
