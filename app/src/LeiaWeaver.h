#pragma once

#include <atomic>
#include <d3d11.h>
#include <memory>
#include <string>
#include <windows.h>

// Glasses-free output through the LeiaSR runtime. Built without the SDK, or run
// on a PC without the runtime, Initialize() fails and nothing else is affected.
class LeiaWeaver {
public:
  LeiaWeaver();
  ~LeiaWeaver();

  // Whether the LeiaSR runtime is installed. Cheap, does not start it.
  static bool RuntimeInstalled();

  // Connects to the SR service and waits for its display.
  bool Initialize(double timeoutSeconds = 10.0);
  void Shutdown();

  std::string Version() const; // of the runtime that is being used
  bool GetDisplayRect(RECT &rect);
  UINT ViewWidth() const;
  UINT ViewHeight() const;

  // `sideBySide` holds both views next to each other, ViewWidth() * 2 wide.
  bool CreateForWindow(HWND hwnd, ID3D11DeviceContext *context,
                       ID3D11ShaderResourceView *sideBySide);
  // Draws into the bound render target. False when the weaver was lost.
  bool Weave();

  // The SR service restarted, so everything has to be set up again.
  bool ContextLost() const;

private:
  struct Impl;
  std::unique_ptr<Impl> m_impl;
};
