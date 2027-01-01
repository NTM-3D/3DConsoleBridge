#include "SignalMonitor.h"
#include "Log.h"
#include "ScreenMode.h"

#include <initguid.h>
#include <setupapi.h>
extern "C" {
#include <hidsdi.h>
}
#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace {
constexpr USHORT kVendorId = 0x345F;
constexpr UINT kPollMs = 1000; // every question interrupts the card in its work
constexpr UINT kRatePollMs = 200, kRateMs = 5000; // while it finds out the rate, and for how long
constexpr UINT kRateCheckMs = 5000; // the rate can change while the size stays
constexpr BYTE kReportId = 1;
constexpr BYTE kStatusOp = 0xA1;
constexpr BYTE kConfigOp = 0xA2;
constexpr BYTE kLatencyKey = 1; // 0 = tear-free, 1 = low latency
constexpr UINT kSettleMs = 2500; // right after a change the card measures wrong

// "vid_345f&pid_2130" of a device path, in lower case.
std::wstring UsbId(std::wstring path) {
  CharLowerW(path.data());
  const size_t at = path.find(L"vid_");
  return at == std::wstring::npos ? L"" : path.substr(at, 17);
}

// The control channels of cards of the same type as the one that is being captured.
std::vector<std::wstring> FindCards(const std::wstring &captureLink) {
  std::vector<std::wstring> paths;
  GUID guid;
  HidD_GetHidGuid(&guid);
  HDEVINFO set = SetupDiGetClassDevsW(&guid, nullptr, nullptr,
                                      DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
  if (set == INVALID_HANDLE_VALUE)
    return paths;
  SP_DEVICE_INTERFACE_DATA item = {};
  item.cbSize = sizeof(item);
  for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &guid, i, &item); ++i) {
    DWORD size = 0;
    SetupDiGetDeviceInterfaceDetailW(set, &item, nullptr, 0, &size, nullptr);
    std::vector<BYTE> storage(size);
    auto *detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W *>(storage.data());
    if (size == 0)
      continue;
    detail->cbSize = sizeof(*detail);
    if (!SetupDiGetDeviceInterfaceDetailW(set, &item, detail, size, nullptr, nullptr))
      continue;
    HANDLE h = CreateFileW(detail->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE)
      continue;
    HIDD_ATTRIBUTES attributes = {};
    attributes.Size = sizeof(attributes);
    if (HidD_GetAttributes(h, &attributes) && attributes.VendorID == kVendorId &&
        UsbId(detail->DevicePath) == UsbId(captureLink))
      paths.push_back(detail->DevicePath);
    CloseHandle(h);
  }
  SetupDiDestroyDeviceInfoList(set);
  return paths;
}

// One page of the card's status: the report ID, the op, the page and six data bytes.
bool ReadPage(HANDLE h, BYTE page, BYTE (&reply)[9]) {
  BYTE report[9] = {kReportId, kStatusOp, page};
  if (!HidD_SetFeature(h, report, sizeof(report)))
    return false;
  memset(reply, 0, sizeof(reply));
  reply[0] = kReportId;
  return HidD_GetFeature(h, reply, sizeof(reply)) && reply[1] == kStatusOp && reply[2] == page;
}

// Reads a setting of the card, or changes it until it is unplugged. -1 = it has no such setting.
int Configure(HANDLE h, BYTE key, int value = -1) {
  BYTE report[9] = {kReportId, kConfigOp, key, value >= 0, static_cast<BYTE>(std::max(value, 0))};
  if (!HidD_SetFeature(h, report, sizeof(report)))
    return -1;
  BYTE reply[9] = {kReportId};
  return HidD_GetFeature(h, reply, sizeof(reply)) && reply[1] == kConfigOp && reply[2] == key &&
                 reply[4] == 1
             ? reply[3]
             : -1;
}

// Status page 0: flags (bit 0 = HDMI locked, bit 7 = borders instead of stretching),
// width and height, little endian, and the colour space.
bool ReadStatus(HANDLE h, BYTE (&reply)[9], uint32_t &size, bool &keepsShape) {
  if (!ReadPage(h, 0, reply))
    return false;
  const uint32_t width = reply[4] | (reply[5] << 8);
  const uint32_t height = reply[6] | (reply[7] << 8);
  keepsShape = (reply[3] & 0x80) != 0;
  size = (reply[3] & 1) ? (width << 16 | height) : 0;
  return true;
}
} // namespace

void SignalMonitor::Start(const std::wstring &captureLink) {
  if (m_thread.joinable())
    return;
  m_captureLink = captureLink;
  m_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  m_thread = std::thread([this] { Run(); });
}

void SignalMonitor::Stop() {
  if (!m_thread.joinable())
    return;
  SetEvent(m_stopEvent);
  m_thread.join();
  CloseHandle(m_stopEvent);
  m_stopEvent = nullptr;
  m_size = 0;
  m_fps = 0.0;
  m_stretches = false;
  m_bt601 = false;
}

bool SignalMonitor::Get(UINT &width, UINT &height) const {
  const uint32_t size = m_size;
  width = size >> 16;
  height = size & 0xFFFF;
  return size != 0;
}

void SignalMonitor::Run() {
  // With two cards of one type there is no telling which one is being captured.
  std::vector<std::wstring> paths = FindCards(m_captureLink);
  // Just after it was plugged in, this part of the card can come later than the video.
  for (int tries = 0; paths.empty() && tries < 10; ++tries) {
    if (WaitForSingleObject(m_stopEvent, 500) != WAIT_TIMEOUT)
      return;
    paths = FindCards(m_captureLink);
  }
  if (paths.size() != 1)
    return;
  HANDLE h = CreateFileW(paths[0].c_str(), GENERIC_READ | GENERIC_WRITE,
                         FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE)
    return;
  int failures = 0;
  CardRate rate;
  UINT64 rateFrom = 0, rateRead = 0; // when it began to ask for the rate, and asked last
  bool layoutKnown = false; // see page 18
  UINT pages = 0; // how many the firmware has, see page 4
  int ownLatency = -1, latency = -1; // the card's setting before, and now. -1 = it has none
  bool colorsLogged = false;
  LinkErrors errors;
  int errorsLogged = 0;
  int noSignal = -1; // what was logged about it
  bool refused = false;
  while (failures < 4) { // stock firmware never answers, so stop asking
    UINT wait = kPollMs;
    uint32_t size = 0;
    bool keepsShape = false;
    m_asked = GetTickCount64();
    BYTE status[9];
    if (ReadStatus(h, status, size, keepsShape)) {
      BYTE page[9];
      if (pages == 0) {
        pages = ReadPage(h, 4, page) ? std::max<UINT>(page[4], 1) : 1;
        ownLatency = latency = Configure(h, kLatencyKey);
        Log("Card's latency setting: %s", latency < 0    ? "none"
                                          : latency == 0 ? "tear-free"
                                                         : "low latency already");
      }
      if (size != m_size) {
        Log("Card reports input %ux%u%s", size >> 16, size & 0xFFFF,
            keepsShape ? ", borders on" : "");
        m_changed = GetTickCount64();
        m_fps = 0.0;
        rate = CardRate();
        rateFrom = m_changed;
        errors = LinkErrors();
        colorsLogged = false;
      }
      m_keepsShape = keepsShape;
      const UINT64 now = GetTickCount64();
      const bool settled = size != 0 && now - m_changed > kSettleMs;
      if (size != 0)
        m_bt601 = SentAsBt601(status[8], size >> 16, size & 0xFFFF);
      if (settled && !colorsLogged) {
        static const char *const kSpaces[] = {"RGB", "YCbCr 4:2:2", "YCbCr 4:4:4", "YCbCr 4:2:0"};
        colorsLogged = true;
        // Page 13: the bits per colour.
        const int bits = pages > 13 && ReadPage(h, 13, page) ? page[6] : 0;
        Log("Card reports %s, %d bits per colour, and sends BT.%s", kSpaces[status[8] & 3], bits,
            m_bt601 ? "601" : "709");
      }
      // Without a signal: what the card does see. Splitters give +5 V even without a console.
      if (size != 0) {
        noSignal = -1;
      } else {
        const bool more = pages > 15 && ReadPage(h, 15, page);
        const int seen = (status[3] & 6) | (more ? page[3] << 8 | page[4] << 16 : 0);
        if (seen != noSignal) {
          noSignal = seen;
          Log("No signal: +5 V %s, clock %s, page 15: %02x %02x", seen & 2 ? "yes" : "no",
              seen & 4 ? "yes" : "no", seen >> 8 & 0xFF, seen >> 16 & 0xFF);
        }
      }
      const bool lost = m_frameLost.exchange(false);
      if (lost && pages > 19 && ReadPage(h, 19, page))
        Log("Card lost step with the console %u times so far (counts to 255)", page[3]);
      // Page 17: errors on the HDMI cable since the signal came, at most 32767 per channel.
      if (settled && pages > 17 && (lost || now - rateRead > kRateCheckMs) &&
          ReadPage(h, 17, page)) {
        const uint16_t counts[3] = {static_cast<uint16_t>(page[3] | page[4] << 8),
                                    static_cast<uint16_t>(page[5] | page[6] << 8),
                                    static_cast<uint16_t>(page[7] | page[8] << 8)};
        const unsigned more = errors.Add(counts);
        if ((more > 0 || lost) && ++errorsLogged <= 200)
          Log("Errors on the HDMI cable: %u new, %u %u %u in all", more, errors.last[0],
              errors.last[1], errors.last[2]);
      }
      if (size != 0 &&
          ((m_fps == 0.0 && now - rateFrom < kRateMs) || now - rateRead > kRateCheckMs)) {
        // Page 1: how long a frame of the input takes, 0 = unknown.
        const double before = m_fps;
        rateRead = now;
        if (ReadPage(h, 1, page))
          m_fps = rate.Update(page[3] | page[4] << 8 | page[5] << 16 |
                              static_cast<UINT>(page[6]) << 24);
        if (m_fps == 0.0) {
          wait = kRatePollMs;
          if (before != 0.0)
            rateFrom = now;
        } else if (m_fps != before) {
          Log("Card reports %.3f fps", m_fps.load());
        }
      }
      // Page 18: size and place of the picture in what the card sends now, and in bit 1 of the
      // last byte whether each of its lines is one of the input.
      if (!layoutKnown && pages > 18 && size >> 16 == 1920 && IsFramePackedSize(1920, size & 0xFFFF) &&
          now - m_changed < kRateMs) {
        if (ReadPage(h, 18, page) && (page[3] | page[4] << 8) == static_cast<int>(size >> 16) &&
            (page[5] | page[6] << 8) == static_cast<int>(size & 0xFFFF)) {
          layoutKnown = true;
          m_stretches = (page[7] & 2) == 0;
          Log("Card stores 1080p 3D %s", m_stretches ? "in fewer lines" : "line by line");
        } else {
          wait = kRatePollMs;
        }
      }
      // Before the size is known to the others, because they open the stream for it then.
      const int wanted = latency < 0 ? latency
                                     : WantedLatency(ownLatency, latency, size >> 16,
                                                     size & 0xFFFF, m_fps);
      if (wanted != latency) {
        const char *const name = wanted == 1 ? "low latency" : "tear-free";
        if (Configure(h, kLatencyKey, wanted) == wanted) {
          latency = wanted;
          Log("Card set to %s", name);
        } else if (!refused) {
          refused = true;
          Log("Card didn't take the setting %s, trying again", name);
        }
      }
      m_size = size;
      m_answers = true;
      failures = 0;
    } else {
      ++failures;
    }
    if (WaitForSingleObject(m_stopEvent, wait) != WAIT_TIMEOUT)
      break;
  }
  if (latency >= 0 && latency != ownLatency)
    Configure(h, kLatencyKey, ownLatency); // for OBS and others
  m_answers = false;
  m_size = 0;
  m_fps = 0.0;
  CloseHandle(h);
}
