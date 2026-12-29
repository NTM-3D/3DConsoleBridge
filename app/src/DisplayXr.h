#pragma once

#include <d3d11.h>
#include <memory>
#include <string>
#include <windows.h>

// Glasses-free output through the DisplayXR runtime (displayxr.org), an OpenXR
// runtime for 3D displays. It weaves both views for the display it finds and
// shows them in our window, so there is no swap chain of our own.
class DisplayXr {
public:
  DisplayXr();
  ~DisplayXr();

  // Looks for it without loading anything.
  static bool RuntimeInstalled();
  // Connects to the runtime and finds its display. On failure, Error() says why.
  bool Initialize();
  void Shutdown();
  const wchar_t *Error() const;

  std::string Version() const; // of the runtime that is being used
  RECT DisplayRect() const;
  UINT ViewWidth() const;
  UINT ViewHeight() const;

  bool CreateForWindow(HWND hwnd, ID3D11Device *device);

  // Waits until the runtime wants a new frame.
  void WaitFrame();
  // The target for both views next to each other, ViewWidth() * 2 wide. Null when
  // this frame doesn't have to be drawn. EndFrame() has to follow in any case.
  ID3D11RenderTargetView *BeginFrame();
  void EndFrame();

  // The runtime or its display went away.
  bool Lost() const;

private:
  struct Impl;
  std::unique_ptr<Impl> m_impl;
};
