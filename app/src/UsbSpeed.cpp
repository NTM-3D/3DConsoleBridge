#include "UsbSpeed.h"

#include <windows.h>
#include <winioctl.h>

#include <initguid.h>

#include <cfgmgr32.h>
#include <devpkey.h>
#include <usbiodef.h>
#include <usbioctl.h>
#include <cwchar>
#include <iterator>
#include <vector>

namespace {
// The path to open this part of the PC as a USB hub, empty if it isn't one.
std::wstring HubPath(DEVINST device) {
  wchar_t id[MAX_DEVICE_ID_LEN];
  GUID guid = GUID_DEVINTERFACE_USB_HUB;
  ULONG size = 0;
  if (CM_Get_Device_IDW(device, id, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS ||
      CM_Get_Device_Interface_List_SizeW(&size, &guid, id,
                                         CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS ||
      size < 2)
    return L"";
  std::vector<wchar_t> list(size);
  if (CM_Get_Device_Interface_ListW(&guid, id, list.data(), size,
                                    CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS)
    return L"";
  return list.data(); // the first one
}
} // namespace

int UsbGeneration(const std::wstring &devicePath) {
  wchar_t id[MAX_DEVICE_ID_LEN];
  DEVPROPTYPE type = 0;
  ULONG size = sizeof(id);
  DEVINST device = 0, parent = 0;
  if (CM_Get_Device_Interface_PropertyW(devicePath.c_str(), &DEVPKEY_Device_InstanceId, &type,
                                        reinterpret_cast<BYTE *>(id), &size, 0) != CR_SUCCESS ||
      CM_Locate_DevNodeW(&device, id, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
    return 0;
  // The video is one part of the card. The card itself is what hangs on the hub.
  for (; CM_Get_Parent(&parent, device, 0) == CR_SUCCESS; device = parent) {
    const std::wstring path = HubPath(parent);
    if (path.empty())
      continue;
    ULONG port = 0;
    size = sizeof(port);
    if (CM_Get_DevNode_Registry_PropertyW(device, CM_DRP_ADDRESS, nullptr, &port, &size, 0) !=
        CR_SUCCESS)
      return 0;
    HANDLE hub = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             nullptr, OPEN_EXISTING, 0, nullptr);
    if (hub == INVALID_HANDLE_VALUE)
      return 0;
    // Whether that port really is the one with the card, or its speed says nothing.
    USB_NODE_CONNECTION_INFORMATION_EX found = {};
    found.ConnectionIndex = port;
    DWORD got = 0;
    wchar_t ids[] = L"VID_0000&PID_0000";
    const bool right =
        DeviceIoControl(hub, IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX, &found, sizeof(found),
                        &found, sizeof(found), &got, nullptr) &&
        found.ConnectionStatus == DeviceConnected &&
        swprintf(ids, std::size(ids), L"VID_%04X&PID_%04X", found.DeviceDescriptor.idVendor,
                 found.DeviceDescriptor.idProduct) > 0 &&
        CM_Get_Device_IDW(device, id, MAX_DEVICE_ID_LEN, 0) == CR_SUCCESS &&
        wcsstr(CharUpperW(id), ids);
    USB_NODE_CONNECTION_INFORMATION_EX_V2 info = {};
    info.ConnectionIndex = port;
    info.Length = sizeof(info);
    info.SupportedUsbProtocols.Usb300 = 1;
    const bool ok =
        right && DeviceIoControl(hub, IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX_V2, &info,
                                 sizeof(info), &info, sizeof(info), &got, nullptr);
    CloseHandle(hub);
    return !ok ? 0 : info.Flags.DeviceIsOperatingAtSuperSpeedOrHigher ? 3 : 2;
  }
  return 0;
}
