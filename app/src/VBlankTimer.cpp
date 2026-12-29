#include "VBlankTimer.h"
#include "Pacing.h"

#include <dxgi.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace {
double NowSec() {
  LARGE_INTEGER now, frequency;
  QueryPerformanceCounter(&now);
  QueryPerformanceFrequency(&frequency);
  return static_cast<double>(now.QuadPart) / frequency.QuadPart;
}

ComPtr<IDXGIOutput> FindOutput(const std::wstring &display) {
  ComPtr<IDXGIFactory1> factory;
  ComPtr<IDXGIAdapter1> adapter;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
    return nullptr;
  for (UINT a = 0; factory->EnumAdapters1(a, adapter.ReleaseAndGetAddressOf()) == S_OK; ++a) {
    ComPtr<IDXGIOutput> output;
    for (UINT o = 0; adapter->EnumOutputs(o, output.ReleaseAndGetAddressOf()) == S_OK; ++o) {
      DXGI_OUTPUT_DESC desc = {};
      if (SUCCEEDED(output->GetDesc(&desc)) && display == desc.DeviceName)
        return output;
    }
  }
  return nullptr;
}
} // namespace

void VBlankTimer::Start(const std::wstring &display) {
  Stop();
  m_stop = m_failed = false;
  m_interval = 0.0;
  m_thread = std::thread([this, display] { Run(display); });
}

void VBlankTimer::Stop() {
  m_stop = true;
  if (m_thread.joinable())
    m_thread.join();
}

void VBlankTimer::Run(const std::wstring &display) {
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
  const ComPtr<IDXGIOutput> output = FindOutput(display);
  std::vector<double> lengths; // of the first refreshes, to know roughly what to expect
  RefreshMeter meter;
  double last = 0.0;
  while (!m_stop) {
    if (!output || FAILED(output->WaitForVBlank())) {
      m_failed = true;
      return;
    }
    const double now = NowSec(), length = now - last;
    last = now;
    if (lengths.size() < 61) {
      lengths.push_back(length);
      if (lengths.size() < 61)
        continue;
      std::nth_element(lengths.begin(), lengths.begin() + 30, lengths.end());
      if (lengths[30] < 0.001) { // it doesn't wait at all
        m_failed = true;
        return;
      }
      meter.Reset(lengths[30]);
    }
    meter.Add(now);
    m_interval = meter.Interval();
  }
}
