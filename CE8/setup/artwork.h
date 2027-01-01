#pragma once

#include <windows.h>
#include <gdiplus.h>
#include <cmath>

namespace setup {
// All coordinates describe the client area. Windows owns the non-client area.
constexpr int kWidth = 539;
constexpr int kHeight = 292;

// Smooth blue light across the upper right and a cool reflection at the foot.
// Generated locally rather than stretching a screenshot when DPI changes.
inline HBITMAP Backdrop(HDC dc, int w, int h, bool contrast) {
  BITMAPINFO info{};
  info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth = w;
  info.bmiHeader.biHeight = -h;
  info.bmiHeader.biPlanes = 1;
  info.bmiHeader.biBitCount = 32;
  void* pixels = nullptr;
  HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
  if (!bitmap)
    return nullptr;
  auto* p = static_cast<DWORD*>(pixels);
  COLORREF face = GetSysColor(COLOR_WINDOW);
  for (int y = 0; y < h; ++y) {
    double v = double(y) / h;
    for (int x = 0; x < w; ++x) {
      double u = double(x) / w;
      if (contrast) {
        *p++ = RGB(GetBValue(face), GetGValue(face), GetRValue(face));
        continue;
      }
      auto glow = [](double a, double b) { return std::exp(-a * a - b * b); };
      double sky = glow((u - 1) * 1.85, v * 2.9);
      double blue = glow(u * 2.7, (v - .48) * 1.55);
      double foot = glow(u * 3.7, (1.02 - v) * 5);
      double light = glow((u - .30) * 5.2, (v - .18) * 3.6);
      double wave = v - .63 + .39 * u - .105 * std::sin(5.5 * u + .38);
      double arc = std::exp(-wave * wave * 135) * (1 - u);
      auto channel = [](double n) { return int((std::clamp)(n, 0., 255.)); };
      int r = channel(252 - 67 * sky - 47 * blue - 42 * foot + 22 * light + 10 * arc);
      int g = channel(254 - 29 * sky - 15 * blue - 29 * foot + 8 * light + 5 * arc);
      int b = channel(255 - 14 * foot);
      *p++ = RGB(b, g, r);
    }
  }
  return bitmap;
}

// Vector rendering of CE8's own icons/ce.svg, including its orbital dot.
inline void Emblem(Gdiplus::Graphics& g, float x, float y, float size) {
  using namespace Gdiplus;
  auto state = g.Save();
  g.SetSmoothingMode(SmoothingModeAntiAlias);
  g.TranslateTransform(x, y);
  g.ScaleTransform(size / 16, size / 16);
  GraphicsPath letter;
  letter.AddBezier(14.f,2.9f, 9.f,-1.6f, 1.f,1.5f, 1.f,8.f);
  letter.AddBezier(1.f,8.f, 1.f,14.7f, 8.5f,17.6f, 14.f,13.f);
  letter.AddLine(14.f,13.f, 11.8f,10.5f);
  letter.AddBezier(11.8f,10.5f, 8.f,13.6f, 4.2f,11.f, 4.4f,8.f);
  letter.AddBezier(4.4f,8.f, 4.6f,4.8f, 8.4f,2.9f, 11.8f,5.6f);
  letter.CloseFigure();
  Color blues[] = {Color(202,245,255), Color(95,175,248), Color(12,89,187), Color(4,196,255)};
  REAL positions[] = {0, .34f, .66f, 1};
  LinearGradientBrush blue(Point(0,0), Point(0,16), blues[0], blues[3]);
  blue.SetInterpolationColors(blues, positions, 4);
  Pen edge(Color(4,86,153), .49f);
  edge.SetLineJoin(LineJoinRound);
  g.FillPath(&blue, &letter);
  g.DrawPath(&edge, &letter);
  GraphicsPath orbit;
  orbit.AddBezier(.4f,11.9f,2.f,13.5f,15.9f,7.8f,15.3f,4.5f);
  orbit.AddBezier(15.3f,4.5f,18.6f,8.5f,1.9f,16.4f,.4f,11.9f);
  orbit.CloseFigure();
  LinearGradientBrush gold(Point(0,5), Point(0,14), Color(255,253,168), Color(255,165,8));
  Pen amber(Color(175,106,0), .34f);
  amber.SetLineJoin(LineJoinRound);
  g.FillPath(&gold, &orbit);
  g.DrawPath(&amber, &orbit);
  LinearGradientBrush teal(Point(0,5), Point(0,10), Color(226,255,255), Color(0,139,173));
  g.FillEllipse(&teal, 7.4f,5.9f,3.2f,3.2f);
  edge.SetWidth(.38f);
  g.DrawEllipse(&edge, 7.4f,5.9f,3.2f,3.2f);
  g.Restore(state);
}
}  // namespace setup
