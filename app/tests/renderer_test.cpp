// Renders known frames through the real shaders and reads the result back.
#include "Renderer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {
int g_failures = 0;

struct Pixel {
  int r, g, b;
};
struct Picture {
  UINT width, height;
  std::vector<uint8_t> rgba;
  Pixel At(UINT x, UINT y) const {
    const uint8_t *p = &rgba[(y * width + x) * 4];
    return {p[0], p[1], p[2]};
  }
  void Set(UINT x, UINT y, Pixel c) {
    uint8_t *p = &rgba[(y * width + x) * 4];
    p[0] = uint8_t(c.r), p[1] = uint8_t(c.g), p[2] = uint8_t(c.b), p[3] = 255;
  }
};
Picture Blank(UINT w, UINT h) { return {w, h, std::vector<uint8_t>(size_t(w) * h * 4, 0)}; }

// Left eye: red marks the eye. Right eye: blue. Green is the row inside the eye,
// so a vertical error of a few lines shows up.
Pixel EyeColor(int eye, double v) { return {eye ? 0 : 200, int(std::lround(v * 200)), eye ? 200 : 0}; }

Picture Source(StereoLayout layout, UINT w, UINT h) {
  Picture p = Blank(w, h);
  for (UINT y = 0; y < h; ++y)
    for (UINT x = 0; x < w; ++x) {
      int eye = 0;
      double v = (y + 0.5) / h;
      if (layout == StereoLayout::FramePacking) {
        const double line = (y + 0.5) / h * 49.0;
        if (line > 24.0 && line < 25.0)
          continue; // the blank lines stay black
        eye = line >= 25.0;
        v = (eye ? line - 25.0 : line) / 24.0;
      } else if (layout == StereoLayout::SideBySide) {
        eye = x >= w / 2;
      } else if (layout == StereoLayout::TopAndBottom) {
        eye = y >= h / 2;
        v = v * 2.0 - eye;
      }
      p.Set(x, y, EyeColor(eye, v));
    }
  return p;
}

ComPtr<ID3D11ShaderResourceView> Upload(Renderer &r, const Picture &p) {
  D3D11_TEXTURE2D_DESC desc = {p.width, p.height, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0},
                               D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
  D3D11_SUBRESOURCE_DATA data = {p.rgba.data(), p.width * 4, 0};
  ComPtr<ID3D11Texture2D> texture;
  ComPtr<ID3D11ShaderResourceView> view;
  if (SUCCEEDED(r.Device()->CreateTexture2D(&desc, &data, &texture)))
    r.Device()->CreateShaderResourceView(texture.Get(), nullptr, &view);
  return view;
}

Picture Render(Renderer &r, ID3D11ShaderResourceView *input, const RenderSettings &s, UINT w,
               UINT h, ID3D11ShaderResourceView *overlay = nullptr) {
  D3D11_TEXTURE2D_DESC desc = {w, h, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0},
                               D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
  ComPtr<ID3D11Texture2D> target, staging;
  ComPtr<ID3D11RenderTargetView> rtv;
  r.Device()->CreateTexture2D(&desc, nullptr, &target);
  r.Device()->CreateRenderTargetView(target.Get(), nullptr, &rtv);
  desc.Usage = D3D11_USAGE_STAGING;
  desc.BindFlags = 0;
  desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  r.Device()->CreateTexture2D(&desc, nullptr, &staging);
  r.Draw(rtv.Get(), w, h, input, overlay, s);
  r.Context()->CopyResource(staging.Get(), target.Get());

  Picture p = Blank(w, h);
  D3D11_MAPPED_SUBRESOURCE mapped = {};
  if (SUCCEEDED(r.Context()->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
    for (UINT y = 0; y < h; ++y)
      memcpy(&p.rgba[size_t(y) * w * 4], (const uint8_t *)mapped.pData + y * mapped.RowPitch, w * 4);
    r.Context()->Unmap(staging.Get(), 0);
  }
  return p;
}

// Which eye, and which height inside it, has to appear at an output pixel.
void Expected(OutputMode mode, UINT x, UINT y, UINT w, UINT h, int &eye, double &v) {
  eye = 0;
  v = (y + 0.5) / h;
  switch (mode) {
  case OutputMode::SideBySide:
  case OutputMode::HalfSideBySide:   eye = x >= w / 2; break;
  case OutputMode::HalfTopAndBottom: eye = y >= h / 2; v = v * 2.0 - eye; break;
  case OutputMode::RowInterlaced:    eye = y & 1; break;
  case OutputMode::ColumnInterlaced: eye = x & 1; break;
  case OutputMode::Checkerboard:     eye = (x + y) & 1; break;
  default: break;
  }
}

void Check(Renderer &r, StereoLayout layout, UINT sw, UINT sh, OutputMode mode, bool swap) {
  const UINT w = mode == OutputMode::SideBySide ? 3840 : 1920, h = 1080;
  const Picture out = Render(r, Upload(r, Source(layout, sw, sh)).Get(),
                             {layout, mode, swap}, w, h);
  int worst = 0;
  UINT wx = 0, wy = 0;
  for (UINT y = 0; y < h; ++y)
    for (UINT x = 0; x < w; x += (x % 97 == 0) ? 1 : 32) {
      int eye;
      double v;
      Expected(mode, x, y, w, h, eye, v);
      if (layout == StereoLayout::Mono)
        eye = 0;
      else if (swap)
        eye = 1 - eye;
      const Pixel want = EyeColor(eye, v), got = out.At(x, y);
      const int error = std::max({std::abs(want.r - got.r), std::abs(want.g - got.g),
                                  std::abs(want.b - got.b)});
      if (error > worst)
        worst = error, wx = x, wy = y;
    }
  const bool ok = worst <= 2;
  g_failures += !ok;
  printf("%s %-13s %4ux%-4u -> %-26s%s worst error %d/255", ok ? "ok    " : "FAILED",
         StereoLayoutName(layout), sw, sh, OutputModeName(mode), swap ? " swapped" : "", worst);
  if (!ok)
    printf(" at %u,%u", wx, wy);
  printf("\n");
}

// Everything outside the picture is white, so any of it that leaks in is noticed.
void CheckSourceRect(Renderer &r, UINT pw, UINT ph, UINT w, UINT h, UINT left) {
  const Picture picture = Source(StereoLayout::FramePacking, pw, ph);
  Picture frame = Blank(w, h);
  for (UINT y = 0; y < h; ++y)
    for (UINT x = 0; x < w; ++x)
      frame.Set(x, y, x >= left && x < left + pw && y < ph ? picture.At(x - left, y)
                                                          : Pixel{255, 255, 255});
  RenderSettings s = {StereoLayout::FramePacking, OutputMode::SideBySide, false};
  s.sourceX = float(left);
  s.sourceWidth = float(pw);
  s.sourceHeight = float(ph);
  const Picture out = Render(r, Upload(r, frame).Get(), s, 3840, 1080);
  int worst = 0;
  for (UINT y = 0; y < 1080; ++y)
    for (UINT x = 0; x < 3840; ++x) {
      const Pixel want = EyeColor(x >= 1920, (y + 0.5) / 1080), got = out.At(x, y);
      worst = std::max({worst, std::abs(want.r - got.r), std::abs(want.g - got.g),
                        std::abs(want.b - got.b)});
    }
  const bool ok = worst <= 2;
  g_failures += !ok;
  printf("%s %ux%u picture in a %ux%u frame, worst error %d/255\n", ok ? "ok    " : "FAILED", pw,
         ph, w, h, worst);
}

// The black border around each eye has to be exactly `left` pixels wide on both
// sides and `top` high above and below.
void CheckShape(Renderer &r, StereoLayout layout, UINT sw, UINT sh, OutputMode mode, UINT w,
                UINT h, UINT left, UINT top) {
  const RenderSettings s = {layout, mode, false};
  const Picture out = Render(r, Upload(r, Source(layout, sw, sh)).Get(), s, w, h);
  const bool sbs = mode == OutputMode::SideBySide || mode == OutputMode::HalfSideBySide;
  const bool tab = mode == OutputMode::TopAndBottom || mode == OutputMode::HalfTopAndBottom;
  const UINT ew = sbs ? w / 2 : w, eh = tab ? h / 2 : h;
  bool ok = true;
  for (UINT oy = 0; oy < h; oy += eh)
    for (UINT ox = 0; ox < w; ox += ew)
      for (UINT y = 0; y < eh; ++y)
        for (UINT x = 0; x < ew; ++x) {
          const Pixel p = out.At(ox + x, oy + y);
          const bool inside = x >= left && x < ew - left && y >= top && y < eh - top;
          ok = ok && inside == (p.r + p.b > 100);
        }
  g_failures += !ok;
  printf("%s shape %s %ux%u -> %s %ux%u, borders %u and %u\n", ok ? "ok    " : "FAILED",
         StereoLayoutName(layout), sw, sh, OutputModeName(mode), w, h, left, top);
}

// Lines that the card blended with the green band must not show, and every other
// line has to stay where it is.
void CheckBandTrim(Renderer &r) {
  Picture p = Source(StereoLayout::FramePacking, 1920, 2205);
  for (UINT y = 1077; y < 1128; ++y)
    for (UINT x = 0; x < 1920; ++x)
      p.Set(x, y, {0, 255, 0});
  const RenderSettings s = {StereoLayout::FramePacking, OutputMode::SideBySide, false, 3.0f, 3.0f};
  const Picture out = Render(r, Upload(r, p).Get(), s, 3840, 1080);
  bool ok = true;
  for (UINT y = 0; y < 1080; ++y)
    for (int eye = 0; eye < 2; ++eye) {
      const UINT line = eye ? std::max(y, 3u) : std::min(y, 1076u);
      const Pixel got = out.At(960 + 1920 * eye, y), want = EyeColor(eye, (line + 0.5) / 1080);
      ok = ok && std::abs(got.r - want.r) < 3 && std::abs(got.g - want.g) < 3;
    }
  g_failures += !ok;
  printf("%s band trim\n", ok ? "ok    " : "FAILED");
}

// Where the card has moved the lower eye down by a line, both eyes have to line up again, and the
// black lines that the card adds at the end must not show.
void CheckLowerShift(Renderer &r) {
  const Picture source = Source(StereoLayout::FramePacking, 1920, 2205);
  Picture p = Blank(1920, 2206);
  for (UINT y = 0; y < 2204; ++y)
    for (UINT x = 0; x < 1920; ++x)
      p.Set(x, y, source.At(x, y < 1100 ? y : y - 1));
  RenderSettings s = {StereoLayout::FramePacking, OutputMode::SideBySide, false};
  s.sourceWidth = 1920.0f;
  s.sourceHeight = 2205.0f;
  s.lowerShift = 1.0f;
  const Picture out = Render(r, Upload(r, p).Get(), s, 3840, 1080);
  bool ok = true;
  for (UINT y = 0; y < 1080; ++y)
    for (int eye = 0; eye < 2; ++eye) {
      const UINT line = eye ? std::min(y, 1077u) : y;
      const Pixel got = out.At(960 + 1920 * eye, y), want = source.At(960, line + 1125 * eye);
      ok = ok && got.r == want.r && got.g == want.g && got.b == want.b;
    }
  g_failures += !ok;
  printf("%s lower eye one line up\n", ok ? "ok    " : "FAILED");
}

// A refresh that is half one picture and half the next shows the light of both.
void CheckBlend(Renderer &r) {
  Picture a = Blank(1920, 2205), b = Blank(1920, 2205);
  for (UINT y = 0; y < a.height; ++y)
    for (UINT x = 0; x < a.width; ++x)
      a.Set(x, y, {200, 40, 0}), b.Set(x, y, {200, 160, 100});
  const auto next = Upload(r, b);
  RenderSettings s = {StereoLayout::FramePacking, OutputMode::SideBySide, false};
  s.next = next.Get();
  s.nextShare = 0.5f;
  const Pixel got = Render(r, Upload(r, a).Get(), s, 3840, 1080).At(100, 100);
  const bool ok = std::abs(got.r - 200) < 2 && std::abs(got.g - 117) < 2 && std::abs(got.b - 71) < 2;
  g_failures += !ok;
  printf("%s blend %d,%d,%d\n", ok ? "ok    " : "FAILED", got.r, got.g, got.b);
}
// A white box in the overlay has to keep its shape and place, whatever the frame below it
// looks like, and to move inwards in both eyes by the same amount.
void CheckOverlay(Renderer &r, StereoLayout layout, UINT sw, UINT sh, OutputMode mode, UINT w,
                  UINT h, int shift) {
  Picture box = {1920, 1080, std::vector<uint8_t>(1920 * 1080 * 4, 0)};
  for (UINT y = 100; y < 300; ++y)
    for (UINT x = 1400; x < 1800; ++x)
      box.Set(x, y, {255, 255, 255});
  RenderSettings s = {layout, mode, false};
  s.overlayShift = shift / 1920.0f;
  const Picture out = Render(r, Upload(r, Blank(sw, sh)).Get(), s, w, h, Upload(r, box).Get());
  const bool wide = mode == OutputMode::SideBySide;
  const int ew = int(wide ? w / 2 : w), move = wide ? shift : 0;
  const double scale = std::min(ew / 1920.0, h / 1080.0);
  bool ok = true;
  for (int eye = 0; eye < (wide ? 2 : 1); ++eye) {
    int left = ew, right = 0, top = int(h), bottom = 0;
    for (int y = 0; y < int(h); ++y)
      for (int x = 0; x < ew; ++x)
        if (out.At(eye * ew + x, y).r > 128) {
          left = std::min(left, x), right = std::max(right, x + 1);
          top = std::min(top, y), bottom = std::max(bottom, y + 1);
        }
    const auto fits = [](int got, double want) { return std::abs(got - want) <= 1.0; };
    const double x0 = (ew - 1920 * scale) / 2 + (eye ? -move : move) * scale;
    const double y0 = (h - 1080 * scale) / 2;
    ok = ok && fits(left, x0 + 1400 * scale) && fits(right, x0 + 1800 * scale) &&
         fits(top, y0 + 100 * scale) && fits(bottom, y0 + 300 * scale);
  }
  g_failures += !ok;
  printf("%s overlay over %s %ux%u -> %s %ux%u, moved by %d\n", ok ? "ok    " : "FAILED",
         StereoLayoutName(layout), sw, sh, OutputModeName(mode), w, h, shift);
}
} // namespace

// RGB that the card has turned into BT.601 and Windows has decoded as BT.709. Without the flag
// nothing changes. Colours that Windows had to cut off can't come back whole, so there are none.
void CheckColors(Renderer &r) {
  const Pixel colors[] = {{255, 255, 255}, {0, 0, 0},      {128, 128, 128}, {180, 120, 90},
                          {90, 150, 70},   {60, 90, 170},  {200, 180, 60},  {150, 70, 130}};
  for (const Pixel &c : colors) {
    const double y = 0.299 * c.r + 0.587 * c.g + 0.114 * c.b;
    const double pb = (c.b - y) / 1.772, pr = (c.r - y) / 1.402;
    const double wrong[3] = {y + 1.5748 * pr, y - 0.1873 * pb - 0.4681 * pr, y + 1.8556 * pb};
    const Pixel sent = {int(std::lround(wrong[0])), int(std::lround(wrong[1])),
                        int(std::lround(wrong[2]))};
    Picture p = Blank(64, 64);
    for (UINT i = 0; i < 64 * 64; ++i)
      p.Set(i % 64, i / 64, sent);
    const auto input = Upload(r, p);
    RenderSettings s = {StereoLayout::Mono, OutputMode::Flat, false};
    const auto error = [&](const Pixel &want) {
      const Pixel got = Render(r, input.Get(), s, 64, 64).At(32, 32);
      return std::max({std::abs(want.r - got.r), std::abs(want.g - got.g),
                       std::abs(want.b - got.b)});
    };
    const int plain = error(sent);
    s.bt601 = true;
    const int fixed = error(c);
    const bool ok = plain == 0 && fixed <= 2;
    g_failures += !ok;
    printf("%s colour %d,%d,%d comes as %d,%d,%d, corrected error %d/255\n",
           ok ? "ok    " : "FAILED", c.r, c.g, c.b, sent.r, sent.g, sent.b, fixed);
  }
}

int main() {
  HWND hwnd = CreateWindowExW(0, L"STATIC", L"test", WS_POPUP, 0, 0, 64, 64, nullptr, nullptr,
                              GetModuleHandleW(nullptr), nullptr);
  Renderer r;
  if (!hwnd || !r.Initialize(hwnd)) {
    printf("FAILED: no Direct3D 11 device\n");
    return 1;
  }

  struct Input {
    StereoLayout layout;
    UINT width, height;
  };
  constexpr Input inputs[] = {
      {StereoLayout::FramePacking, 1920, 1080}, // what cards deliver today
      {StereoLayout::FramePacking, 1920, 2205}, {StereoLayout::FramePacking, 1280, 1470},
      {StereoLayout::SideBySide, 1920, 1080},   {StereoLayout::TopAndBottom, 1920, 1080},
      {StereoLayout::TopAndBottom, 1920, 2160}, {StereoLayout::TopAndBottom, 1280, 1440},
      {StereoLayout::Mono, 1920, 1080},
  };
  for (const Input &in : inputs)
    for (OutputMode mode : {OutputMode::SideBySide, OutputMode::HalfSideBySide, OutputMode::HalfTopAndBottom,
                            OutputMode::RowInterlaced, OutputMode::ColumnInterlaced,
                            OutputMode::Checkerboard, OutputMode::Flat})
      Check(r, in.layout, in.width, in.height, mode, false);
  Check(r, StereoLayout::FramePacking, 1920, 2205, OutputMode::SideBySide, true);

  // The picture is only a part of the frame: a padding line under 2205, and the wide
  // borders of a card that keeps the shape of the picture at 1920x1080.
  CheckSourceRect(r, 1920, 2205, 1920, 2206, 0);
  CheckSourceRect(r, 1280, 1470, 1280, 1472, 0);
  CheckSourceRect(r, 940, 1080, 1920, 1080, 490);

  // The shape of the picture stays the same on every display.
  CheckShape(r, StereoLayout::FramePacking, 1920, 2205, OutputMode::SideBySide, 3840, 1200, 0, 60);
  CheckShape(r, StereoLayout::FramePacking, 1280, 1470, OutputMode::SideBySide, 3840, 1200, 0, 60);
  CheckShape(r, StereoLayout::Mono, 1920, 1080, OutputMode::SideBySide, 3840, 1200, 0, 60);
  CheckShape(r, StereoLayout::FramePacking, 1920, 2205, OutputMode::SideBySide, 3840, 1080, 0, 0);
  CheckShape(r, StereoLayout::FramePacking, 1920, 2205, OutputMode::HalfSideBySide, 3840, 2160, 0, 0);
  CheckShape(r, StereoLayout::FramePacking, 1920, 2205, OutputMode::SideBySide, 3840, 2160, 0, 540);
  CheckShape(r, StereoLayout::FramePacking, 1920, 2205, OutputMode::TopAndBottom, 1920, 2160, 0, 0);
  CheckShape(r, StereoLayout::FramePacking, 1920, 2205, OutputMode::HalfTopAndBottom, 1920, 1080, 0, 0);
  CheckShape(r, StereoLayout::FramePacking, 1920, 2205, OutputMode::HalfTopAndBottom, 1920, 1200, 0, 30);
  CheckShape(r, StereoLayout::SideBySide, 1920, 1080, OutputMode::Flat, 1920, 1200, 0, 60);
  CheckShape(r, StereoLayout::TopAndBottom, 1920, 2160, OutputMode::Flat, 1600, 1200, 0, 150);
  CheckShape(r, StereoLayout::Mono, 1600, 1200, OutputMode::Flat, 1920, 1080, 240, 0);
  CheckShape(r, StereoLayout::FramePacking, 1920, 2205, OutputMode::HalfSideBySide, 3840, 1080, 480, 0);
  CheckShape(r, StereoLayout::FramePacking, 1920, 2205, OutputMode::SideBySide, 2880, 1600, 0, 395);
  CheckLowerShift(r);
  CheckBandTrim(r);
  CheckBlend(r);
  CheckColors(r);
  CheckOverlay(r, StereoLayout::FramePacking, 1920, 2205, OutputMode::SideBySide, 3840, 1080, 12);
  CheckOverlay(r, StereoLayout::Mono, 1920, 2205, OutputMode::SideBySide, 3840, 1200, 12);
  CheckOverlay(r, StereoLayout::Mono, 1280, 1470, OutputMode::Flat, 3840, 2160, 12);
  CheckOverlay(r, StereoLayout::Mono, 1600, 1200, OutputMode::Flat, 1600, 1200, 0);

  // Anaglyph: the red glass sees the left eye, the cyan glass the right one.
  const Picture ana = Render(r, Upload(r, Source(StereoLayout::SideBySide, 1920, 1080)).Get(),
                             {StereoLayout::SideBySide, OutputMode::Anaglyph, false}, 1920,
                             1080);
  const Pixel top = ana.At(960, 0);
  const bool anaOk = top.r > 80 && top.g < 10 && top.b > 220;
  g_failures += !anaOk;
  printf("%s anaglyph %d,%d,%d\n", anaOk ? "ok    " : "FAILED", top.r, top.g, top.b);

  // 2D keeps its colours, but the overlay in front of it is another one for each eye.
  Picture red = Blank(1920, 1080), box = {1920, 1080, std::vector<uint8_t>(1920 * 1080 * 4, 0)};
  for (UINT y = 0; y < 1080; ++y)
    for (UINT x = 0; x < 1920; ++x) {
      red.Set(x, y, {200, 40, 0});
      if (x >= 900 && x < 1000)
        box.Set(x, y, {255, 255, 255});
    }
  RenderSettings flat = {StereoLayout::Mono, OutputMode::Anaglyph, false};
  flat.overlayShift = 12.0f / 1920.0f;
  const Picture both = Render(r, Upload(r, red).Get(), flat, 1920, 1080, Upload(r, box).Get());
  const Pixel plain = both.At(100, 100), left = both.At(1006, 100), right = both.At(894, 100);
  const bool flatOk = std::abs(plain.r - 200) < 2 && std::abs(plain.g - 40) < 2 && plain.b < 2 &&
                      left.r > 230 && left.g < 100 && right.g > 230 && right.b > 230 && right.r < 120;
  g_failures += !flatOk;
  printf("%s anaglyph overlay over 2D %d,%d,%d left %d,%d,%d right %d,%d,%d\n",
         flatOk ? "ok    " : "FAILED", plain.r, plain.g, plain.b, left.r, left.g, left.b, right.r,
         right.g, right.b);

  // The GPU's greyscale copy leads the detector to the right answer.
  for (const Input &in : inputs) {
    Picture p = Source(in.layout, in.width, in.height);
    for (UINT y = 0; y < p.height; ++y) // detail that both eyes share
      for (UINT x = 0; x < p.width; ++x) {
        Pixel c = p.At(x, y);
        if (c.r + c.b == 0)
          continue;
        const bool sbs = in.layout == StereoLayout::SideBySide;
        const double u = std::fmod((x + 0.5) / p.width * (sbs ? 2 : 1), 1.0);
        const double v = c.g / 200.0;
        const int g = int(127 + 60 * std::sin(u * 40 + 9 * v * v) + 60 * std::sin(v * 31 + u * u * 25));
        p.Set(x, y, {g, g, g});
      }
    const auto input = Upload(r, p);
    std::vector<uint8_t> luma(StereoDetector::kWidth * StereoDetector::kHeight);
    StereoDetector detector;
    for (int i = 0; i < 10; ++i) {
      r.StartAnalysis(input.Get());
      while (!r.FetchAnalysis(luma.data()))
        Sleep(1);
      detector.Update(luma.data());
    }
    const bool ok = detector.Current() == in.layout;
    g_failures += !ok;
    printf("%s detect %s %ux%u -> %s\n", ok ? "ok    " : "FAILED", StereoLayoutName(in.layout),
           in.width, in.height, StereoLayoutName(detector.Current()));
  }

  printf("%s\n", g_failures ? "renderer_test FAILED" : "renderer_test passed");
  return g_failures != 0;
}
