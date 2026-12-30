#include "Sound.h"
#include "Log.h"
#include "SoundBuffer.h"

#include <algorithm>
#include <audioclient.h>
#include <avrt.h>
#include <cfgmgr32.h>
#include <cstdio>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <propsys.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace {
constexpr DWORD kRate = 48000; // Windows converts from and to what the devices use
constexpr REFERENCE_TIME kCaptureBuffer = 1000000; // 0.1 s, in units of 100 ns

// The same value for all parts of one device, such as its video and its sound.
constexpr DEVPROPKEY kContainerId = {
    {0x8c7ed206, 0x3f8a, 0x4827, {0xb3, 0xab, 0xae, 0x9e, 0x1f, 0xae, 0xfc, 0x6c}}, 2};
constexpr PROPERTYKEY kFriendlyName = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};

double NowSec() {
  LARGE_INTEGER now, frequency;
  QueryPerformanceCounter(&now);
  QueryPerformanceFrequency(&frequency);
  return static_cast<double>(now.QuadPart) / frequency.QuadPart;
}

bool ContainerOf(const std::wstring &link, GUID &container) {
  // \\?\usb#vid_345f&pid_2130&mi_00#instance#{class}\global is the device
  // usb\vid_345f&pid_2130&mi_00\instance.
  if (link.compare(0, 4, L"\\\\?\\") != 0 || link.find(L"#{") == std::wstring::npos)
    return false;
  std::wstring name = link.substr(4, link.find(L"#{") - 4);
  std::replace(name.begin(), name.end(), L'#', L'\\');
  DEVPROPTYPE type = 0;
  DEVINST node = 0;
  if (CM_Locate_DevNodeW(&node, name.data(), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
    return false;
  ULONG size = sizeof(container);
  return CM_Get_DevNode_PropertyW(node, &kContainerId, &type,
                                  reinterpret_cast<BYTE *>(&container), &size, 0) == CR_SUCCESS;
}

std::wstring DeviceId(IMMDevice *device) {
  LPWSTR id = nullptr;
  std::wstring text;
  if (device && SUCCEEDED(device->GetId(&id))) {
    text = id;
    CoTaskMemFree(id);
  }
  return text;
}

std::string DeviceName(IMMDevice *device) {
  ComPtr<IPropertyStore> store;
  PROPVARIANT value;
  PropVariantInit(&value);
  char name[256] = "?";
  if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &store)) &&
      SUCCEEDED(store->GetValue(kFriendlyName, &value)) && value.vt == VT_LPWSTR)
    WideCharToMultiByte(CP_UTF8, 0, value.pwszVal, -1, name, sizeof(name), nullptr, nullptr);
  PropVariantClear(&value);
  return name;
}

// The sound input that is part of the same device as the video.
ComPtr<IMMDevice> FindCardSound(IMMDeviceEnumerator *devices, const std::wstring &captureLink) {
  GUID card = {};
  ComPtr<IMMDeviceCollection> inputs;
  UINT count = 0;
  if (!ContainerOf(captureLink, card) ||
      FAILED(devices->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &inputs)) ||
      FAILED(inputs->GetCount(&count)))
    return nullptr;
  for (UINT i = 0; i < count; ++i) {
    ComPtr<IMMDevice> device;
    ComPtr<IPropertyStore> store;
    PROPVARIANT value;
    PropVariantInit(&value);
    const bool same =
        SUCCEEDED(inputs->Item(i, &device)) &&
        SUCCEEDED(device->OpenPropertyStore(STGM_READ, &store)) &&
        SUCCEEDED(store->GetValue(reinterpret_cast<const PROPERTYKEY &>(kContainerId), &value)) &&
        value.vt == VT_CLSID && *value.puuid == card;
    PropVariantClear(&value);
    if (same)
      return device;
  }
  return nullptr;
}

// What Windows does to the loudness, as text for the log.
std::string Volume(IMMDevice *speaker, IAudioClient *output) {
  ComPtr<IAudioEndpointVolume> whole;
  ComPtr<ISimpleAudioVolume> own;
  float wholeLevel = -1.0f, ownLevel = -1.0f;
  BOOL wholeMuted = FALSE, ownMuted = FALSE;
  if (SUCCEEDED(speaker->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &whole))) {
    whole->GetMasterVolumeLevelScalar(&wholeLevel);
    whole->GetMute(&wholeMuted);
  }
  if (SUCCEEDED(output->GetService(IID_PPV_ARGS(&own)))) {
    own->GetMasterVolume(&ownLevel);
    own->GetMute(&ownMuted);
  }
  char text[96];
  snprintf(text, sizeof(text), "speaker at %.0f%%%s, this program at %.0f%%%s",
           wholeLevel * 100.0f, wholeMuted ? " (muted)" : "", ownLevel * 100.0f,
           ownMuted ? " (muted)" : "");
  return text;
}

HRESULT Open(IMMDevice *device, REFERENCE_TIME buffer, HANDLE ready, ComPtr<IAudioClient> &client) {
  WAVEFORMATEX format = {};
  format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
  format.nChannels = 2;
  format.nSamplesPerSec = kRate;
  format.wBitsPerSample = 32;
  format.nBlockAlign = 8;
  format.nAvgBytesPerSec = kRate * 8;
  HRESULT hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client);
  if (SUCCEEDED(hr))
    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                            AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
                                AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                            buffer, 0, &format, nullptr);
  if (SUCCEEDED(hr))
    hr = client->SetEventHandle(ready);
  return hr;
}
} // namespace

void Sound::Start(const std::wstring &captureLink) {
  if (m_thread.joinable())
    return;
  m_captureLink = captureLink;
  m_reopen = false;
  m_patienceSec = 2.0;
  m_silentSec = 5.0;
  m_heard = false;
  m_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  m_thread = std::thread([this] { Run(); });
}

void Sound::Stop() {
  if (!m_thread.joinable())
    return;
  SetEvent(m_stopEvent);
  m_thread.join();
  CloseHandle(m_stopEvent);
  m_stopEvent = nullptr;
  std::lock_guard<std::mutex> guard(m_lock);
  m_problem.clear();
}

std::string Sound::Problem() const {
  std::lock_guard<std::mutex> guard(m_lock);
  return m_problem;
}

void Sound::SetProblem(const std::string &text) {
  std::lock_guard<std::mutex> guard(m_lock);
  if (!text.empty() && text != m_problem)
    Log("Sound: %s", text.c_str());
  m_problem = text;
}

void Sound::Run() {
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  DWORD task = 0;
  HANDLE priority = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
  HANDLE captureReady = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  HANDLE renderReady = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  do {
    Play(captureReady, renderReady); // until something changes
    m_delay = 0.0;
  } while (WaitForSingleObject(m_stopEvent, 500) == WAIT_TIMEOUT);
  CloseHandle(captureReady);
  CloseHandle(renderReady);
  if (priority)
    AvRevertMmThreadCharacteristics(priority);
  CoUninitialize();
}

void Sound::Play(HANDLE captureReady, HANDLE renderReady) {
  ComPtr<IMMDeviceEnumerator> devices;
  ComPtr<IMMDevice> speaker;
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                              IID_PPV_ARGS(&devices))))
    return SetProblem("Windows' sound system can't be used");
  const ComPtr<IMMDevice> card = FindCardSound(devices.Get(), m_captureLink);
  if (!card)
    return SetProblem("Windows shows no sound input for this card");
  if (FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &speaker)))
    return SetProblem("No speaker is connected");

  ComPtr<IAudioClient> input, output;
  ComPtr<IAudioCaptureClient> reader;
  ComPtr<IAudioRenderClient> writer;
  ComPtr<IAudioClock> clock;
  UINT32 room = 0;
  UINT64 clockRate = 0;
  HRESULT hr = Open(card.Get(), kCaptureBuffer, captureReady, input);
  if (hr == E_ACCESSDENIED)
    return SetProblem("Blocked. Allow desktop apps to use the microphone in Windows' privacy settings");
  if (SUCCEEDED(hr))
    hr = input->GetService(IID_PPV_ARGS(&reader));
  if (SUCCEEDED(hr))
    hr = Open(speaker.Get(), 0, renderReady, output); // 0 = the shortest that works
  if (SUCCEEDED(hr))
    hr = output->GetService(IID_PPV_ARGS(&writer));
  if (SUCCEEDED(hr))
    hr = output->GetService(IID_PPV_ARGS(&clock));
  if (SUCCEEDED(hr))
    hr = output->GetBufferSize(&room);
  if (SUCCEEDED(hr))
    hr = clock->GetFrequency(&clockRate);
  if (SUCCEEDED(hr))
    hr = input->Start();
  if (SUCCEEDED(hr))
    hr = output->Start();
  if (FAILED(hr)) {
    char text[96];
    snprintf(text, sizeof(text), "The sound can't be opened, error 0x%08lX",
             static_cast<unsigned long>(hr));
    return SetProblem(text);
  }
  SetProblem("");
  Log("Sound: %s to %s, %.1f ms buffer", DeviceName(card.Get()).c_str(),
      DeviceName(speaker.Get()).c_str(), room * 1000.0 / kRate);

  SoundBuffer buffer(kRate);
  const std::wstring speakerId = DeviceId(speaker.Get());
  UINT64 written = 0;
  int gaps = 0;
  double cameSec = NowSec(), longestWait = 0.0;
  double checkedSec = NowSec();
  const double openedSec = checkedSec;
  double movedSec = openedSec; // when the speaker's position last changed
  UINT64 lastPosition = 0, captured = 0;
  float loudest = 0.0f;
  bool reported = false;
  const HANDLE events[] = {m_stopEvent, captureReady, renderReady};
  while (true) {
    const DWORD event = WaitForMultipleObjects(3, events, FALSE, 1000);
    if (event == WAIT_OBJECT_0)
      break;
    if (m_reopen.exchange(false)) {
      Log("Sound: opening it again, because the display changed");
      break;
    }

    UINT32 frames = 0;
    BYTE *data = nullptr;
    DWORD flags = 0;
    UINT64 capturedAt = 0; // in units of 100 ns
    while ((hr = reader->GetBuffer(&data, &frames, &flags, nullptr, &capturedAt)) == S_OK) {
      const float *samples =
          flags & AUDCLNT_BUFFERFLAGS_SILENT ? nullptr : reinterpret_cast<const float *>(data);
      const double firstAt = flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR
                                 ? NowSec() - double(frames) / kRate
                                 : capturedAt * 1e-7;
      buffer.Push(samples, frames, firstAt);
      if (onSound)
        onSound(samples, frames, firstAt);
      if ((!reported || !m_heard) && !(flags & AUDCLNT_BUFFERFLAGS_SILENT))
        for (UINT32 i = 0; i < frames * 2; ++i)
          loudest = std::max(loudest, std::abs(reinterpret_cast<const float *>(data)[i]));
      m_heard = m_heard || loudest > 0.0f;
      captured += frames;
      m_patienceSec = 2.0;
      reader->ReleaseBuffer(frames);
      longestWait = std::max(longestWait, NowSec() - cameSec);
      cameSec = NowSec();
    }
    if (FAILED(hr))
      break; // unplugged
    if (NowSec() - cameSec > m_patienceSec) {
      Log("Sound: nothing from the card for %.0f s, opening it again", m_patienceSec);
      m_patienceSec = std::min(m_patienceSec * 2.0, 60.0);
      break;
    }

    UINT32 waiting = 0;
    if (FAILED(output->GetCurrentPadding(&waiting)))
      break;
    UINT64 position = 0, positionAt = 0;
    if (FAILED(clock->GetPosition(&position, &positionAt)))
      position = 0;
    if (position != lastPosition)
      movedSec = NowSec();
    lastPosition = position;
    if (NowSec() - movedSec > (position == 0 ? 5.0 : 1.0)) { // some need a while to begin
      Log("Sound: the speaker stopped, opening it again");
      break;
    }
    if (waiting < room && SUCCEEDED(writer->GetBuffer(room - waiting, &data))) {
      // When the first of the new samples will be heard.
      double heardAt = NowSec() + double(waiting) / kRate;
      if (position != 0)
        heardAt = positionAt * 1e-7 + double(written) / kRate - double(position) / clockRate;
      if (m_settle.exchange(false))
        buffer.Settle();
      const double delay = m_wantedDelay; // 0 = no picture yet
      if (delay > 0.0)
        buffer.Pull(reinterpret_cast<float *>(data), room - waiting, heardAt, delay);
      writer->ReleaseBuffer(room - waiting, delay > 0.0 ? 0 : AUDCLNT_BUFFERFLAGS_SILENT);
      written += room - waiting;
      m_delay = buffer.Delay();
      if (buffer.Gaps() != gaps && gaps < 50) {
        gaps = buffer.Gaps();
        Log("Sound: came too late %d times, now %.1f ms after the card, longest wait for it "
            "%.1f ms", gaps, buffer.Delay() * 1000.0, longestWait * 1000.0);
        longestWait = 0.0;
      }
    }

    if (!reported && NowSec() - openedSec > 5.0) {
      reported = true;
      Log("Sound: %.1f s came from the card, loudest %.4f of 1, %.1f s played, %s",
          double(captured) / kRate, loudest, double(position) / clockRate,
          Volume(speaker.Get(), output.Get()).c_str());
    }

    // A card that got stuck sends zeros. While there is nothing to hear, trying costs nothing.
    if (!m_heard && NowSec() - openedSec > m_silentSec + 0.5) {
      Log("Sound: only silence from the card for %.0f s, opening it again", m_silentSec);
      m_silentSec = std::min(m_silentSec * 2.0, 60.0);
      break;
    }

    if (NowSec() - checkedSec > 1.0) {
      checkedSec = NowSec();
      ComPtr<IMMDevice> now;
      devices->GetDefaultAudioEndpoint(eRender, eConsole, &now);
      if (DeviceId(now.Get()) != speakerId) {
        Log("Sound: Windows has another standard speaker now");
        break;
      }
    }
  }
  input->Stop();
  output->Stop();
}
