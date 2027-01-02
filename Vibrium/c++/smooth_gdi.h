// Anti-aliased stand-ins for GDI's RoundRect and Ellipse (same arguments, same
// selected pen and brush), plus smooth corners and a fade-in for popups.
#ifndef VIBRIUM_SMOOTH_GDI_H_
#define VIBRIUM_SMOOTH_GDI_H_

#include <windows.h>
#include <dwmapi.h>

#include <algorithm>
#include <chrono>
#include <map>
using std::max;
using std::min;
#include <objidl.h>
#include <gdiplus.h>

#include "icon_util.h"

#pragma comment(lib, "dwmapi.lib")

namespace vibrium {

inline void SmoothShape(HDC hdc, int left, int top, int right, int bottom,
                        int cornerW, int cornerH, bool ellipse) {
  EnsureGdiplus();
  LOGPEN pen{};
  LOGBRUSH brush{};
  GetObjectW(GetCurrentObject(hdc, OBJ_PEN), sizeof(pen), &pen);
  HGDIOBJ current = GetCurrentObject(hdc, OBJ_BRUSH);
  GetObjectW(current, sizeof(brush), &brush);
  if (current == GetStockObject(DC_BRUSH)) brush.lbColor = GetDCBrushColor(hdc);

  const bool stroke = pen.lopnStyle != PS_NULL;
  const float width =
      stroke ? static_cast<float>(max(1L, pen.lopnWidth.x)) : 0.0f;
  const float x = left + width / 2, y = top + width / 2;
  const float w = right - left - width, h = bottom - top - width;
  if (w <= 0 || h <= 0) return;

  Gdiplus::GraphicsPath path;
  const float dw = min(static_cast<float>(cornerW), w);
  const float dh = min(static_cast<float>(cornerH), h);
  if (ellipse) {
    path.AddEllipse(x, y, w, h);
  } else if (dw < 1 || dh < 1) {
    path.AddRectangle(Gdiplus::RectF(x, y, w, h));
  } else {
    path.AddArc(x, y, dw, dh, 180, 90);
    path.AddArc(x + w - dw, y, dw, dh, 270, 90);
    path.AddArc(x + w - dw, y + h - dh, dw, dh, 0, 90);
    path.AddArc(x, y + h - dh, dw, dh, 90, 90);
    path.CloseFigure();
  }

  auto argb = [](COLORREF c) {
    return Gdiplus::Color(255, GetRValue(c), GetGValue(c), GetBValue(c));
  };
  Gdiplus::Graphics g(hdc);
  g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
  g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
  if (brush.lbStyle != BS_NULL) {
    Gdiplus::SolidBrush fill(argb(brush.lbColor));
    g.FillPath(&fill, &path);
  }
  if (stroke) {
    Gdiplus::Pen outline(argb(pen.lopnColor), width);
    g.DrawPath(&outline, &path);
  }
}

inline void SmoothRoundRect(HDC hdc, int l, int t, int r, int b, int w, int h) {
  SmoothShape(hdc, l, t, r, b, w, h, false);
}

inline void SmoothEllipse(HDC hdc, int l, int t, int r, int b) {
  SmoothShape(hdc, l, t, r, b, 0, 0, true);
}

// LineTo with anti-aliasing: draws from the current position and moves it.
inline void SmoothLineTo(HDC hdc, int x, int y) {
  EnsureGdiplus();
  POINT from{};
  GetCurrentPositionEx(hdc, &from);
  LOGPEN pen{};
  GetObjectW(GetCurrentObject(hdc, OBJ_PEN), sizeof(pen), &pen);
  if (pen.lopnStyle != PS_NULL) {
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::Pen line(
        Gdiplus::Color(255, GetRValue(pen.lopnColor),
                       GetGValue(pen.lopnColor), GetBValue(pen.lopnColor)),
        static_cast<float>(max(1L, pen.lopnWidth.x)));
    line.SetStartCap(Gdiplus::LineCapRound);
    line.SetEndCap(Gdiplus::LineCapRound);
    g.DrawLine(&line, static_cast<INT>(from.x), static_cast<INT>(from.y), x, y);
  }
  MoveToEx(hdc, x, y, nullptr);
}

// Anti-aliased Polyline / Polygon with the selected pen and brush.
inline void SmoothPoly(HDC hdc, const POINT* points, int count, bool closed) {
  EnsureGdiplus();
  LOGPEN pen{};
  LOGBRUSH brush{};
  GetObjectW(GetCurrentObject(hdc, OBJ_PEN), sizeof(pen), &pen);
  GetObjectW(GetCurrentObject(hdc, OBJ_BRUSH), sizeof(brush), &brush);
  static_assert(sizeof(Gdiplus::Point) == sizeof(POINT), "same layout");
  const auto* p = reinterpret_cast<const Gdiplus::Point*>(points);
  Gdiplus::Graphics g(hdc);
  g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
  auto argb = [](COLORREF c) {
    return Gdiplus::Color(255, GetRValue(c), GetGValue(c), GetBValue(c));
  };
  if (closed && brush.lbStyle != BS_NULL) {
    Gdiplus::SolidBrush fill(argb(brush.lbColor));
    g.FillPolygon(&fill, p, count);
  }
  if (pen.lopnStyle != PS_NULL) {
    Gdiplus::Pen line(argb(pen.lopnColor),
                      static_cast<float>(max(1L, pen.lopnWidth.x)));
    if (closed) {
      g.DrawPolygon(&line, p, count);
    } else {
      g.DrawLines(&line, p, count);
    }
  }
}

inline void SmoothPolygon(HDC hdc, const POINT* points, int count) {
  SmoothPoly(hdc, points, count, true);
}

inline void SmoothPolyline(HDC hdc, const POINT* points, int count) {
  SmoothPoly(hdc, points, count, false);
}

// Slide position of a switch, 0 = off to 1 = on. Switches are told apart by
// where they are drawn; when one changes state it repaints until it arrives.
inline float ToggleSlide(int x, int y, bool on) {
  using Clock = std::chrono::steady_clock;
  struct State {
    bool on;
    Clock::time_point since;
  };
  static std::map<long long, State> states;
  static UINT_PTR timer = 0;
  static Clock::time_point until;
  constexpr float kMs = 220.0f;

  const long long key = (static_cast<long long>(x) << 32) ^ static_cast<unsigned>(y);
  const auto now = Clock::now();
  auto found = states.find(key);
  if (found == states.end()) {
    states[key] = State{on, Clock::time_point{}};
    return on ? 1.0f : 0.0f;
  }
  State& state = found->second;
  if (state.on != on) {
    state = State{on, now};
    until = now + std::chrono::milliseconds(300);
    if (!timer) {
      timer = SetTimer(nullptr, 0, 15, [](HWND, UINT, UINT_PTR id, DWORD) {
        RedrawWindow(GetActiveWindow(), nullptr, nullptr,
                     RDW_INVALIDATE | RDW_ALLCHILDREN);
        if (Clock::now() > until) {
          KillTimer(nullptr, id);
          timer = 0;
        }
      });
    }
  }
  float t = std::chrono::duration<float, std::milli>(now - state.since).count() / kMs;
  t = min(1.0f, t);
  t = t * t * (3.0f - 2.0f * t);
  return on ? t : 1.0f - t;
}

// Windows 11 rounds a popup with anti-aliasing. Returns false on Windows 10,
// where the caller keeps its window region.
inline bool DwmRound(HWND hwnd, COLORREF border) {
  const DWORD round = 2;  // DWMWCP_ROUND
  if (FAILED(DwmSetWindowAttribute(hwnd, 33 /* corner preference */, &round,
                                   sizeof(round)))) {
    return false;
  }
  DwmSetWindowAttribute(hwnd, 34 /* border colour */, &border, sizeof(border));
  return true;
}

inline void CALLBACK FadeStep(HWND hwnd, UINT, UINT_PTR id, DWORD now) {
  const DWORD start = static_cast<DWORD>(
      reinterpret_cast<UINT_PTR>(GetPropW(hwnd, L"VibriumFade")));
  const DWORD alpha = min<DWORD>(255, (now - start) * 255 / 160);
  SetLayeredWindowAttributes(hwnd, 0, static_cast<BYTE>(alpha), LWA_ALPHA);
  if (alpha == 255) {
    KillTimer(hwnd, id);
    RemovePropW(hwnd, L"VibriumFade");
  }
}

// Shows a window without activating it, fading in if it was hidden.
inline void FadeIn(HWND hwnd) {
  if (!IsWindowVisible(hwnd)) {
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE,
                      GetWindowLongPtrW(hwnd, GWL_EXSTYLE) | WS_EX_LAYERED);
    SetLayeredWindowAttributes(hwnd, 0, 0, LWA_ALPHA);
    SetPropW(hwnd, L"VibriumFade",
             reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(GetTickCount())));
    SetTimer(hwnd, 0xFADE, 15, FadeStep);
  }
  ShowWindow(hwnd, SW_SHOWNOACTIVATE);
}

}  // namespace vibrium

#endif  // VIBRIUM_SMOOTH_GDI_H_
