#pragma once

#include "DisplayXr.h"
#include "LeiaWeaver.h"
#include "StereoDetector.h"
#include <cstdint>
#include <d3d11.h>
#include <dxgi1_3.h>
#include <vector>
#include <windows.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

// The first seven values are shared with the shader (OutputMode). The numbers are saved, so new
// ones go to the end.
enum class OutputMode {
  SideBySide = 0, // each eye in its own shape, for displays with room for both
  TopAndBottom,
  RowInterlaced,
  ColumnInterlaced,
  Checkerboard,
  Anaglyph,
  Flat,
  LeiaSR,
  DisplayXR,
  HalfSideBySide, // each eye squeezed to half, which the display stretches again
  HalfTopAndBottom,
  Count
};
const char *OutputModeName(OutputMode mode);
// Width / height of one eye's picture as the console meant it.
float PictureAspect(StereoLayout layout, float width, float height);

struct RenderSettings {
  StereoLayout layout = StereoLayout::Mono;
  OutputMode output = OutputMode::SideBySide;
  bool swapEyes = false;
  float trimAbove = 0.0f, trimBelow = 0.0f; // lines to hide next to the frame-packing band
  float lowerShift = 0.0f; // lines that the card has moved the lower eye down by stretching
  bool bt601 = false;      // the frame holds BT.601 colours, which Windows took for BT.709
  // The picture inside the captured frame, in pixels. All zero = the whole frame.
  float sourceX = 0.0f, sourceY = 0.0f, sourceWidth = 0.0f, sourceHeight = 0.0f;
  // The next picture and its share of this refresh, 0 = only the current one.
  ID3D11ShaderResourceView *next = nullptr;
  float nextShare = 0.0f;
  float overlayShift = 0.0f; // of each eye, as a share of its width. More = further in front
};

class Renderer {
public:
  Renderer() = default;
  ~Renderer();

  // `card` = null: the one that Windows prefers.
  bool Initialize(HWND hwndSettings, IDXGIAdapter *card = nullptr);
  bool DrawsOn(IDXGIAdapter *card) const;
  void ResizeSettings(UINT width, UINT height);

  // For LeiaSR and DisplayXR, Initialize() of theirs must have succeeded before.
  // Call DestroyOutput() to stop, and also when this fails.
  bool CreateOutput(HWND hwndOutput, OutputMode mode);
  void DestroyOutput();
  LeiaWeaver &Weaver() { return m_weaver; }
  DisplayXr &Xr() { return m_xr; }

  void BeginSettingsFrame();
  void EndSettingsFrame(bool waitForVSync);

  // Blocks until the output can take a new frame. Pick the picture after this.
  void WaitForOutput();
  // How many frames can be drawn ahead of the one on screen, 1 or 2.
  void SetQueue(int frames);
  // How long the last frame that is finished took, in milliseconds.
  struct Timing {
    double cpu = 0.0;   // to hand it to the GPU
    double weave = 0.0; // of that, inside LeiaSR
    double gpu = 0.0;   // on the GPU, together with what others did there meanwhile
  };
  Timing LastTiming();
  // How Windows brings the frames to the display, for the log.
  const char *Presentation() const;
  double PresentMs() const { return m_presentMs; } // the last call
  // `overlay` may be null. Returns false when nothing could be shown.
  bool RenderOutputFrame(ID3D11ShaderResourceView *input, ID3D11ShaderResourceView *overlay,
                         const RenderSettings &settings);
  // `displayAspect` is the shape of the whole display when `target` isn't the display
  // itself. 0 means that it is, or that it goes to the display unchanged.
  void Draw(ID3D11RenderTargetView *target, UINT width, UINT height,
            ID3D11ShaderResourceView *input, ID3D11ShaderResourceView *overlay,
            const RenderSettings &settings, float displayAspect = 0.0f);

  // Shrinks a frame for StereoDetector without waiting for the GPU: start one,
  // then fetch it on a later frame.
  void StartAnalysis(ID3D11ShaderResourceView *input);
  bool FetchAnalysis(uint8_t *luma);
  // The same for whole lines of the picture, unscaled, four bytes per pixel: `count` from each
  // of `firsts` on.
  bool StartReadingLines(ID3D11Texture2D *input, const std::vector<UINT> &firsts, UINT count);
  bool FetchLines(std::vector<uint8_t> &pixels, UINT &width);

  ID3D11Device *Device() const { return m_device.Get(); }
  ID3D11DeviceContext *Context() const { return m_context.Get(); }

private:
  void StartTiming();
  void EndTiming();
  bool CreatePipeline();
  bool CreateViewTexture(UINT width, UINT height);
  void DrawFullscreen(ID3D11RenderTargetView *target, UINT width, UINT height,
                      ID3D11PixelShader *shader, ID3D11ShaderResourceView *input,
                      ID3D11ShaderResourceView *overlay, ID3D11ShaderResourceView *next);

  ComPtr<ID3D11Device> m_device;
  ComPtr<ID3D11DeviceContext> m_context;

  ComPtr<IDXGISwapChain> m_settingsSwapChain;
  ComPtr<ID3D11RenderTargetView> m_settingsRTV;

  ComPtr<IDXGISwapChain> m_outputSwapChain;
  ComPtr<ID3D11RenderTargetView> m_outputRTV;
  HANDLE m_outputReady = nullptr;
  struct TimedFrame {
    ComPtr<ID3D11Query> clock, start, end;
    Timing timing;
    bool pending = false;
  };
  TimedFrame m_timed[4];
  size_t m_timedNext = 0;
  double m_drawStartSec = 0.0;
  double m_weaveMs = 0.0;
  double m_presentMs = 0.0;
  Timing m_lastTiming;
  UINT m_outputWidth = 0;
  UINT m_outputHeight = 0;

  ComPtr<ID3D11VertexShader> m_vertexShader;
  ComPtr<ID3D11PixelShader> m_stereoShader;
  ComPtr<ID3D11PixelShader> m_analysisShader;
  ComPtr<ID3D11SamplerState> m_sampler;
  ComPtr<ID3D11Buffer> m_config;

  ComPtr<ID3D11Texture2D> m_analysisTexture;
  ComPtr<ID3D11RenderTargetView> m_analysisRTV;
  ComPtr<ID3D11Texture2D> m_analysisStaging;
  bool m_analysisPending = false;
  ComPtr<ID3D11Texture2D> m_linesStaging;
  bool m_linesPending = false;

  DisplayXr m_xr;
  LeiaWeaver m_weaver;
  ComPtr<ID3D11Texture2D> m_viewTexture; // both views side by side, for the weaver
  ComPtr<ID3D11ShaderResourceView> m_viewSRV;
  ComPtr<ID3D11RenderTargetView> m_viewRTV;
};
