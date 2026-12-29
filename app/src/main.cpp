#include "App.h"
#include "Log.h"

namespace {
LPTOP_LEVEL_EXCEPTION_FILTER g_previousFilter = nullptr;

LONG WINAPI LogCrash(EXCEPTION_POINTERS *crash) {
  const auto address = static_cast<const char *>(crash->ExceptionRecord->ExceptionAddress);
  HMODULE module = nullptr;
  char name[MAX_PATH] = "unknown module";
  if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                             GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast<const wchar_t *>(address), &module))
    GetModuleFileNameA(module, name, MAX_PATH);
  Log("Crash 0x%08lx in %s at 0x%llx", crash->ExceptionRecord->ExceptionCode, name,
      static_cast<unsigned long long>(address - reinterpret_cast<const char *>(module)));
  return g_previousFilter ? g_previousFilter(crash) : EXCEPTION_CONTINUE_SEARCH;
}
} // namespace

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int nCmdShow) {
  // Interlaced and woven output only works when it lands on physical pixels.
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

  // A second copy would write to the same settings and log, and couldn't open the card.
  std::wstring name = BesideProgram(L"");
  CharLowerW(name.data());
  name = L"3DConsoleBridge-" + std::to_wstring(std::hash<std::wstring>()(name));
  CreateMutexW(nullptr, FALSE, name.c_str());
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    if (const HWND window = FindWindowW(L"3DConsoleBridgeSettings", nullptr)) {
      ShowWindow(window, IsIconic(window) ? SW_RESTORE : SW_SHOW);
      SetForegroundWindow(window);
      return 0;
    }
  }

  g_previousFilter = SetUnhandledExceptionFilter(LogCrash);

  App app;
  if (!app.Initialize(hInstance, nCmdShow)) {
    MessageBoxW(nullptr, L"Failed to initialize the application.", L"3DConsoleBridge",
                MB_ICONERROR | MB_OK);
    return -1;
  }
  return app.Run();
}
