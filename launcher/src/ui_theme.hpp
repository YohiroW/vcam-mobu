#pragma once

#include <windows.h>
#include <dwmapi.h>
#include <objidl.h>
#include <uxtheme.h>

#pragma warning(push)
#pragma warning(disable : 4458)
#include <gdiplus.h>
#pragma warning(pop)

#include <algorithm>
#include <cstdint>
#include <string_view>

namespace vcam::ui {

namespace Palette {
inline constexpr COLORREF Canvas         = RGB(9, 13, 18);       // #090d12
inline constexpr COLORREF TitleBar       = RGB(13, 19, 26);      // #0d131a
inline constexpr COLORREF Card           = RGB(17, 24, 31);      // #11181f
inline constexpr COLORREF CardSubtle     = RGB(20, 29, 37);      // #141d25
inline constexpr COLORREF InputBg        = RGB(14, 21, 27);      // #0e151b
inline constexpr COLORREF InputHover     = RGB(20, 30, 39);      // #141e27
inline constexpr COLORREF InputLocked    = RGB(12, 17, 23);      // #0c1117
inline constexpr COLORREF LogBg          = RGB(8, 12, 16);       // #080c10
inline constexpr COLORREF PopupBg        = RGB(17, 25, 33);      // #111921
inline constexpr COLORREF PopupSelected  = RGB(28, 49, 66);      // #1c3142

inline constexpr COLORREF BorderSubtle   = RGB(31, 44, 55);      // #1f2c37
inline constexpr COLORREF BorderControl  = RGB(40, 56, 70);      // #283846
inline constexpr COLORREF BorderHover    = RGB(61, 85, 104);     // #3d5568
inline constexpr COLORREF BorderLog      = RGB(24, 35, 45);      // #18232d

inline constexpr COLORREF TextPrimary    = RGB(237, 243, 243);   // #edf3f3
inline constexpr COLORREF TextSecondary  = RGB(180, 196, 202);   // #b4c4ca
inline constexpr COLORREF TextMuted      = RGB(125, 146, 156);   // #7d929c
inline constexpr COLORREF TextDisabled   = RGB(82, 100, 110);    // #52646e
inline constexpr COLORREF TextLocked     = RGB(108, 127, 138);   // #6c7f8a

inline constexpr COLORREF Accent         = RGB(56, 189, 248);    // #38bdf8
inline constexpr COLORREF AccentHover    = RGB(86, 204, 249);    // #56ccf9
inline constexpr COLORREF AccentPress    = RGB(30, 167, 232);    // #1ea7e8
inline constexpr COLORREF AccentInk      = RGB(6, 19, 28);       // #06131c
inline constexpr COLORREF AccentSoft     = RGB(125, 211, 252);   // #7dd3fc
inline constexpr COLORREF AccentBorder   = RGB(40, 89, 116);     // #285974
inline constexpr COLORREF AccentTint     = RGB(18, 40, 54);      // #122836

inline constexpr COLORREF SecondaryBg    = RGB(23, 33, 42);      // #17212a
inline constexpr COLORREF SecondaryHover = RGB(31, 44, 56);      // #1f2c38
inline constexpr COLORREF SecondaryPress = RGB(18, 26, 34);      // #121a22
inline constexpr COLORREF SecondaryBorder = RGB(42, 59, 73);     // #2a3b49

inline constexpr COLORREF Success        = RGB(34, 197, 94);     // #22c55e
inline constexpr COLORREF SuccessText    = RGB(74, 222, 128);    // #4ade80
inline constexpr COLORREF SuccessTint    = RGB(17, 45, 31);      // #112d1f
inline constexpr COLORREF SuccessBorder  = RGB(34, 102, 62);     // #22663e

inline constexpr COLORREF Warning        = RGB(245, 158, 11);    // #f59e0b
inline constexpr COLORREF WarningText    = RGB(251, 191, 36);    // #fbbf24
inline constexpr COLORREF WarningTint    = RGB(49, 34, 15);      // #31220f
inline constexpr COLORREF WarningBorder  = RGB(120, 80, 22);     // #785016

inline constexpr COLORREF Danger         = RGB(220, 38, 38);     // #dc2626
inline constexpr COLORREF DangerHover    = RGB(239, 68, 68);     // #ef4444
inline constexpr COLORREF DangerPress    = RGB(185, 28, 28);     // #b91c1c
inline constexpr COLORREF DangerText     = RGB(248, 113, 113);   // #f87171
inline constexpr COLORREF DangerTint     = RGB(48, 20, 24);      // #301418
inline constexpr COLORREF DangerBorder   = RGB(118, 42, 46);     // #762a2e

inline constexpr COLORREF Teal           = RGB(45, 212, 191);    // #2dd4bf
inline constexpr COLORREF Slate          = RGB(100, 116, 139);   // #64748b
inline constexpr COLORREF SwitchOff      = RGB(36, 50, 63);      // #24323f
inline constexpr COLORREF LogText        = RGB(214, 226, 230);   // #d6e2e6
} // namespace Palette

inline Gdiplus::Color toGdiPlus(COLORREF color, BYTE alpha = 255) {
  return Gdiplus::Color(alpha, GetRValue(color), GetGValue(color), GetBValue(color));
}

inline int scalePx(int logical, UINT dpi) {
  return MulDiv(logical, static_cast<int>(dpi), 96);
}

inline float scaleF(float logical, UINT dpi) {
  return logical * static_cast<float>(dpi) / 96.0f;
}

inline void enableDarkAppChrome() {
  HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  if (!ntdll) {
    return;
  }
  using RtlGetNtVersionNumbersFn = void(WINAPI*)(DWORD*, DWORD*, DWORD*);
  auto getVersion = reinterpret_cast<RtlGetNtVersionNumbersFn>(
      GetProcAddress(ntdll, "RtlGetNtVersionNumbers"));
  DWORD major = 0, minor = 0, build = 0;
  if (getVersion) {
    getVersion(&major, &minor, &build);
    build &= 0xFFFFu;
  }
  if (major < 10 || (major == 10 && build < 18362)) {
    return;
  }
  HMODULE uxtheme = LoadLibraryW(L"uxtheme.dll");
  if (!uxtheme) {
    return;
  }
  enum PreferredAppMode { Default = 0, AllowDark = 1, ForceDark = 2 };
  using SetPreferredAppModeFn = int(WINAPI*)(PreferredAppMode);
  using FlushMenuThemesFn = void(WINAPI*)();
  auto setMode = reinterpret_cast<SetPreferredAppModeFn>(
      GetProcAddress(uxtheme, MAKEINTRESOURCEA(135)));
  auto flushMenus = reinterpret_cast<FlushMenuThemesFn>(
      GetProcAddress(uxtheme, MAKEINTRESOURCEA(136)));
  if (setMode) {
    setMode(ForceDark);
  }
  if (flushMenus) {
    flushMenus();
  }
}

inline void applyDarkWindowFrame(HWND hwnd) {
  const BOOL dark = TRUE;
  constexpr DWORD kImmersiveDarkMode = 20;
  constexpr DWORD kImmersiveDarkModePre20H1 = 19;
  if (FAILED(DwmSetWindowAttribute(hwnd, kImmersiveDarkMode, &dark, sizeof(dark)))) {
    DwmSetWindowAttribute(hwnd, kImmersiveDarkModePre20H1, &dark, sizeof(dark));
  }
  constexpr DWORD kBorderColor = 34;
  constexpr DWORD kCaptionColor = 35;
  COLORREF caption = Palette::TitleBar;
  COLORREF border = Palette::BorderSubtle;
  DwmSetWindowAttribute(hwnd, kCaptionColor, &caption, sizeof(caption));
  DwmSetWindowAttribute(hwnd, kBorderColor, &border, sizeof(border));
}

inline bool fontAvailable(const wchar_t* familyName) {
  HDC hdc = GetDC(nullptr);
  if (!hdc) {
    return false;
  }
  LOGFONTW lf{};
  lf.lfCharSet = DEFAULT_CHARSET;
  wcsncpy_s(lf.lfFaceName, familyName, _TRUNCATE);
  bool found = false;
  auto callback = [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM lp) -> int {
    *reinterpret_cast<bool*>(lp) = true;
    return 0;
  };
  EnumFontFamiliesExW(hdc, &lf, callback, reinterpret_cast<LPARAM>(&found), 0);
  ReleaseDC(nullptr, hdc);
  return found;
}

inline const wchar_t* selectUiFontFamily(bool preferCjk = false) {
  static const wchar_t* enFamily = fontAvailable(L"Segoe UI Variable Text") ? L"Segoe UI Variable Text" : L"Segoe UI";
  static const wchar_t* zhFamily = fontAvailable(L"Microsoft YaHei UI")
                                       ? L"Microsoft YaHei UI"
                                       : (fontAvailable(L"Microsoft YaHei") ? L"Microsoft YaHei" : enFamily);
  return preferCjk ? zhFamily : enFamily;
}

inline const wchar_t* selectDisplayFontFamily(bool preferCjk = false) {
  static const wchar_t* enFamily =
      fontAvailable(L"Segoe UI Variable Display") ? L"Segoe UI Variable Display" : selectUiFontFamily(false);
  return preferCjk ? selectUiFontFamily(true) : enFamily;
}

inline const wchar_t* selectMonoFontFamily() {
  static const wchar_t* cached = fontAvailable(L"Cascadia Mono") ? L"Cascadia Mono" : L"Consolas";
  return cached;
}

inline void addRoundedRect(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& rect, float radius) {
  const float maxR = std::min(rect.Width, rect.Height) * 0.5f;
  const float r = std::clamp(radius, 0.0f, maxR);
  if (r <= 0.05f) {
    path.AddRectangle(rect);
    return;
  }
  const float d = r * 2.0f;
  path.AddArc(rect.X, rect.Y, d, d, 180.0f, 90.0f);
  path.AddArc(rect.GetRight() - d, rect.Y, d, d, 270.0f, 90.0f);
  path.AddArc(rect.GetRight() - d, rect.GetBottom() - d, d, d, 0.0f, 90.0f);
  path.AddArc(rect.X, rect.GetBottom() - d, d, d, 90.0f, 90.0f);
  path.CloseFigure();
}

inline void fillRoundedRect(Gdiplus::Graphics& g, const Gdiplus::RectF& rect, float radius, Gdiplus::Color fill) {
  Gdiplus::GraphicsPath path;
  addRoundedRect(path, rect, radius);
  Gdiplus::SolidBrush brush(fill);
  g.FillPath(&brush, &path);
}

inline void strokeRoundedRect(Gdiplus::Graphics& g, const Gdiplus::RectF& rect, float radius,
                              Gdiplus::Color stroke, float width = 1.0f) {
  Gdiplus::GraphicsPath path;
  addRoundedRect(path, rect, radius);
  Gdiplus::Pen pen(stroke, width);
  g.DrawPath(&pen, &path);
}

inline void fillAndStrokeRoundedRect(Gdiplus::Graphics& g, const Gdiplus::RectF& rect, float radius,
                                     Gdiplus::Color fill, Gdiplus::Color stroke, float strokeWidth = 1.0f) {
  Gdiplus::GraphicsPath path;
  addRoundedRect(path, rect, radius);
  Gdiplus::SolidBrush brush(fill);
  g.FillPath(&brush, &path);
  Gdiplus::Pen pen(stroke, strokeWidth);
  g.DrawPath(&pen, &path);
}

inline void drawViewfinderEmblem(Gdiplus::Graphics& g, float x, float y, float size, bool drawTile = true) {
  if (drawTile) {
    const Gdiplus::RectF tile(x + 0.5f, y + 0.5f, size - 1.0f, size - 1.0f);
    fillAndStrokeRoundedRect(g, tile, size * 0.22f,
                             Gdiplus::Color(255, 16, 25, 34),
                             Gdiplus::Color(255, 38, 57, 73), 1.0f);
  }
  const float bPad = x + size * 0.23f;
  const float bEnd = x + size * 0.77f;
  const float bTop = y + size * 0.23f;
  const float bBot = y + size * 0.77f;
  const float arm = size * 0.145f;
  Gdiplus::Pen bracket(toGdiPlus(Palette::Accent), std::max(1.2f, size * 0.056f));
  bracket.SetStartCap(Gdiplus::LineCapRound);
  bracket.SetEndCap(Gdiplus::LineCapRound);
  bracket.SetLineJoin(Gdiplus::LineJoinRound);

  const Gdiplus::PointF tl[] = {{bPad, bTop + arm}, {bPad, bTop}, {bPad + arm, bTop}};
  const Gdiplus::PointF tr[] = {{bEnd - arm, bTop}, {bEnd, bTop}, {bEnd, bTop + arm}};
  const Gdiplus::PointF bl[] = {{bPad, bBot - arm}, {bPad, bBot}, {bPad + arm, bBot}};
  const Gdiplus::PointF br[] = {{bEnd - arm, bBot}, {bEnd, bBot}, {bEnd, bBot - arm}};
  g.DrawLines(&bracket, tl, 3);
  g.DrawLines(&bracket, tr, 3);
  g.DrawLines(&bracket, bl, 3);
  g.DrawLines(&bracket, br, 3);

  const float cx = x + size * 0.5f;
  const float cy = y + size * 0.5f;
  const float ringR = size * 0.185f;
  Gdiplus::Pen ring(toGdiPlus(Palette::TextPrimary, 240), std::max(1.1f, size * 0.048f));
  g.DrawEllipse(&ring, cx - ringR, cy - ringR, ringR * 2.0f, ringR * 2.0f);

  const float dotR = std::max(1.2f, size * 0.068f);
  Gdiplus::SolidBrush centerBrush(toGdiPlus(Palette::Accent));
  g.FillEllipse(&centerBrush, cx - dotR, cy - dotR, dotR * 2.0f, dotR * 2.0f);
}

enum class TrayStatusTone { Idle, Starting, Running };

inline HICON createTrayStatusIcon(int sizePx, TrayStatusTone tone) {
  const int sz = std::clamp(sizePx, 16, 64);
  BITMAPV5HEADER bi{};
  bi.bV5Size = sizeof(bi);
  bi.bV5Width = sz;
  bi.bV5Height = -sz; // top-down
  bi.bV5Planes = 1;
  bi.bV5BitCount = 32;
  bi.bV5Compression = BI_BITFIELDS;
  bi.bV5RedMask = 0x00FF0000;
  bi.bV5GreenMask = 0x0000FF00;
  bi.bV5BlueMask = 0x000000FF;
  bi.bV5AlphaMask = 0xFF000000;

  void* bits = nullptr;
  HDC screen = GetDC(nullptr);
  HBITMAP colorBmp = CreateDIBSection(screen, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
  HBITMAP maskBmp = CreateBitmap(sz, sz, 1, 1, nullptr);
  ReleaseDC(nullptr, screen);
  if (!colorBmp || !maskBmp) {
    if (colorBmp) DeleteObject(colorBmp);
    if (maskBmp) DeleteObject(maskBmp);
    return nullptr;
  }

  {
    Gdiplus::Bitmap canvas(sz, sz, sz * 4, PixelFormat32bppPARGB, static_cast<BYTE*>(bits));
    Gdiplus::Graphics g(&canvas);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    g.Clear(Gdiplus::Color(0, 0, 0, 0));

    const float s = static_cast<float>(sz);
    drawViewfinderEmblem(g, 0.0f, 0.0f, s, true);

    COLORREF badge = Palette::Slate;
    if (tone == TrayStatusTone::Running) {
      badge = Palette::Success;
    } else if (tone == TrayStatusTone::Starting) {
      badge = Palette::Warning;
    }
    const float dotD = std::max(5.5f, s * 0.34f);
    const float ringPad = std::max(1.2f, s * 0.06f);
    const float bx = s - dotD - 0.5f;
    const float by = s - dotD - 0.5f;
    Gdiplus::SolidBrush cutout(toGdiPlus(Palette::Canvas));
    g.FillEllipse(&cutout, bx - ringPad, by - ringPad, dotD + ringPad * 2.0f, dotD + ringPad * 2.0f);
    Gdiplus::SolidBrush dot(toGdiPlus(badge));
    g.FillEllipse(&dot, bx, by, dotD, dotD);
  }

  ICONINFO ii{};
  ii.fIcon = TRUE;
  ii.hbmMask = maskBmp;
  ii.hbmColor = colorBmp;
  HICON icon = CreateIconIndirect(&ii);
  DeleteObject(colorBmp);
  DeleteObject(maskBmp);
  return icon;
}

enum class LogTone { Default, Gateway, Launcher, Bridge, Encoder, Session, Error };

inline bool containsCaseInsensitive(std::wstring_view haystack, std::wstring_view needle) {
  if (needle.empty() || haystack.size() < needle.size()) {
    return false;
  }
  auto it = std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
                        [](wchar_t a, wchar_t b) { return towlower(a) == towlower(b); });
  return it != haystack.end();
}

inline LogTone classifyLogLine(std::wstring_view line) {
  if (containsCaseInsensitive(line, L"error") || containsCaseInsensitive(line, L"failed") ||
      containsCaseInsensitive(line, L"timed out") || containsCaseInsensitive(line, L"terminated") ||
      line.find(L"失败") != line.npos || line.find(L"超时") != line.npos ||
      line.find(L"终止") != line.npos || line.find(L"错误") != line.npos ||
      line.find(L"无法") != line.npos) {
    return LogTone::Error;
  }
  if (line.starts_with(L"[Gateway]")) return LogTone::Gateway;
  if (line.starts_with(L"[Launcher]")) return LogTone::Launcher;
  if (line.starts_with(L"[IPC]") || line.starts_with(L"[Mobu]")) return LogTone::Bridge;
  if (line.starts_with(L"[Encoder]")) return LogTone::Encoder;
  if (line.starts_with(L"[WS]") || line.starts_with(L"[Control]") ||
      line.starts_with(L"[Session]") || line.starts_with(L"[HUD]")) {
    return LogTone::Session;
  }
  return LogTone::Default;
}

inline COLORREF logTagColor(LogTone tone) {
  switch (tone) {
    case LogTone::Gateway: return Palette::Accent;
    case LogTone::Launcher: return Palette::WarningText;
    case LogTone::Bridge: return Palette::SuccessText;
    case LogTone::Encoder: return Palette::Teal;
    case LogTone::Session: return Palette::AccentSoft;
    case LogTone::Error: return Palette::DangerText;
    case LogTone::Default: return Palette::LogText;
  }
  return Palette::LogText;
}

inline COLORREF logTextColor(LogTone tone) {
  if (tone == LogTone::Error) {
    return Palette::DangerText;
  }
  return Palette::LogText;
}

} // namespace vcam::ui
