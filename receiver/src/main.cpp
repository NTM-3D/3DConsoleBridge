#include "App.h"

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int nCmdShow) {
  // Interlaced and woven output only works when it lands on physical pixels.
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

  App app;
  if (!app.Initialize(hInstance, nCmdShow)) {
    MessageBoxW(nullptr, L"Failed to initialize the application.", L"3DConsoleBridge",
                MB_ICONERROR | MB_OK);
    return -1;
  }
  return app.Run();
}
