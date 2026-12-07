#include "ui_controls.hpp"
#include "ui_theme.hpp"

#include <commctrl.h>
#include <richedit.h>

#include <algorithm>
#include <array>
#include <vector>

namespace vcam::ui {
namespace {

constexpr UINT_PTR kButtonSubclassId = 201;
constexpr UINT_PTR kToggleSubclassId = 202;
constexpr UINT_PTR kComboSubclassId  = 203;
constexpr UINT_PTR kEditSubclassId   = 204;

struct ButtonData {
  ButtonStyle style{ButtonStyle::Secondary};
  ButtonGlyph glyph{ButtonGlyph::None};
  bool hovered{false};
  bool active{false};
  bool tracking{false};
};

struct ToggleData {
  bool checked{false};
  bool hovered{false};
  bool tracking{false};
};

struct ComboData {
  bool hovered{false};
  bool tracking{false};
};

struct EditData {
  HWND parent{};
  bool hovered{false};
  bool focused{false};
  bool tracking{false};
};

std::wstring getRawText(HWND hwnd) {
  const int len = GetWindowTextLengthW(hwnd);
  if (len <= 0) {
    return {};
  }
  std::wstring s(static_cast<size_t>(len) + 1, L'\0');
  const int copied = GetWindowTextW(hwnd, s.data(), len + 1);
  s.resize(static_cast<size_t>(std::max(0, copied)));
  return s;
}

void trackMouseLeave(HWND hwnd, bool& tracking) {
  if (tracking) {
    return;
  }
  TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
  if (TrackMouseEvent(&tme)) {
    tracking = true;
  }
}

void invalidateParentContainer(HWND child, HWND parent, UINT dpi) {
  if (!parent || !IsWindow(parent)) {
    return;
  }
  RECT r{};
  GetWindowRect(child, &r);
  MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&r), 2);
  const int pad = scalePx(14, dpi);
  InflateRect(&r, pad, pad);
  InvalidateRect(parent, &r, FALSE);
}

void drawButtonGlyph(Gdiplus::Graphics& g, ButtonGlyph glyph, float x, float y, float sz, COLORREF color) {
  if (glyph == ButtonGlyph::None) {
    return;
  }
  const Gdiplus::Color col = toGdiPlus(color);
  Gdiplus::SolidBrush brush(col);
  Gdiplus::Pen pen(col, std::max(1.3f, sz * 0.13f));
  pen.SetStartCap(Gdiplus::LineCapRound);
  pen.SetEndCap(Gdiplus::LineCapRound);
  pen.SetLineJoin(Gdiplus::LineJoinRound);

  switch (glyph) {
    case ButtonGlyph::Play: {
      const Gdiplus::PointF pts[] = {
          {x + sz * 0.24f, y + sz * 0.14f},
          {x + sz * 0.84f, y + sz * 0.50f},
          {x + sz * 0.24f, y + sz * 0.86f},
      };
      g.FillPolygon(&brush, pts, 3);
      break;
    }
    case ButtonGlyph::Stop: {
      const float inset = sz * 0.20f;
      fillRoundedRect(g, Gdiplus::RectF(x + inset, y + inset, sz - inset * 2.0f, sz - inset * 2.0f),
                      sz * 0.14f, col);
      break;
    }
    case ButtonGlyph::Copy: {
      const float w = sz * 0.54f;
      const float h = sz * 0.62f;
      strokeRoundedRect(g, Gdiplus::RectF(x + sz * 0.14f, y + sz * 0.12f, w, h), sz * 0.10f,
                        toGdiPlus(color, 180), std::max(1.2f, sz * 0.11f));
      fillAndStrokeRoundedRect(g, Gdiplus::RectF(x + sz * 0.34f, y + sz * 0.28f, w, h), sz * 0.10f,
                               toGdiPlus(color, 30), col, std::max(1.2f, sz * 0.11f));
      break;
    }
    case ButtonGlyph::Check: {
      const Gdiplus::PointF pts[] = {
          {x + sz * 0.16f, y + sz * 0.52f},
          {x + sz * 0.40f, y + sz * 0.76f},
          {x + sz * 0.84f, y + sz * 0.24f},
      };
      g.DrawLines(&pen, pts, 3);
      break;
    }
    case ButtonGlyph::Plug: {
      // Plug prongs + head + cord
      g.DrawLine(&pen, x + sz * 0.35f, y + sz * 0.14f, x + sz * 0.35f, y + sz * 0.34f);
      g.DrawLine(&pen, x + sz * 0.65f, y + sz * 0.14f, x + sz * 0.65f, y + sz * 0.34f);
      strokeRoundedRect(g, Gdiplus::RectF(x + sz * 0.22f, y + sz * 0.34f, sz * 0.56f, sz * 0.34f),
                        sz * 0.12f, col, std::max(1.2f, sz * 0.12f));
      g.DrawLine(&pen, x + sz * 0.50f, y + sz * 0.68f, x + sz * 0.50f, y + sz * 0.88f);
      break;
    }
    case ButtonGlyph::Trash: {
      g.DrawLine(&pen, x + sz * 0.18f, y + sz * 0.26f, x + sz * 0.82f, y + sz * 0.26f);
      g.DrawLine(&pen, x + sz * 0.38f, y + sz * 0.14f, x + sz * 0.62f, y + sz * 0.14f);
      const Gdiplus::PointF bin[] = {
          {x + sz * 0.26f, y + sz * 0.28f},
          {x + sz * 0.31f, y + sz * 0.84f},
          {x + sz * 0.69f, y + sz * 0.84f},
          {x + sz * 0.74f, y + sz * 0.28f},
      };
      g.DrawLines(&pen, bin, 4);
      break;
    }
    case ButtonGlyph::Shield: {
      const Gdiplus::PointF shield[] = {
          {x + sz * 0.50f, y + sz * 0.12f},
          {x + sz * 0.82f, y + sz * 0.24f},
          {x + sz * 0.78f, y + sz * 0.58f},
          {x + sz * 0.50f, y + sz * 0.88f},
          {x + sz * 0.22f, y + sz * 0.58f},
          {x + sz * 0.18f, y + sz * 0.24f},
      };
      g.DrawPolygon(&pen, shield, 6);
      break;
    }
    case ButtonGlyph::Folder: {
      const Gdiplus::PointF folder[] = {
          {x + sz * 0.12f, y + sz * 0.24f},
          {x + sz * 0.40f, y + sz * 0.24f},
          {x + sz * 0.48f, y + sz * 0.34f},
          {x + sz * 0.88f, y + sz * 0.34f},
          {x + sz * 0.88f, y + sz * 0.80f},
          {x + sz * 0.12f, y + sz * 0.80f},
      };
      g.DrawPolygon(&pen, folder, 6);
      break;
    }
    case ButtonGlyph::Scroll: {
      g.DrawLine(&pen, x + sz * 0.50f, y + sz * 0.16f, x + sz * 0.50f, y + sz * 0.74f);
      const Gdiplus::PointF chev[] = {
          {x + sz * 0.24f, y + sz * 0.52f},
          {x + sz * 0.50f, y + sz * 0.78f},
          {x + sz * 0.76f, y + sz * 0.52f},
      };
      g.DrawLines(&pen, chev, 3);
      break;
    }
    case ButtonGlyph::None:
      break;
  }
}

void resolveButtonColors(ButtonStyle style, bool disabled, bool hovered, bool pressed, bool active,
                         COLORREF& fill, COLORREF& border, COLORREF& ink) {
  switch (style) {
    case ButtonStyle::Primary:
      if (disabled) {
        fill = RGB(24, 41, 54);
        border = RGB(34, 56, 73);
        ink = Palette::TextDisabled;
      } else if (pressed) {
        fill = Palette::AccentPress;
        border = Palette::AccentPress;
        ink = Palette::AccentInk;
      } else if (hovered) {
        fill = Palette::AccentHover;
        border = Palette::AccentHover;
        ink = Palette::AccentInk;
      } else {
        fill = Palette::Accent;
        border = Palette::Accent;
        ink = Palette::AccentInk;
      }
      return;

    case ButtonStyle::Danger:
      if (disabled) {
        fill = RGB(45, 25, 28);
        border = RGB(74, 38, 42);
        ink = RGB(130, 92, 96);
      } else if (pressed) {
        fill = Palette::DangerPress;
        border = Palette::DangerPress;
        ink = RGB(255, 255, 255);
      } else if (hovered) {
        fill = Palette::DangerHover;
        border = Palette::DangerHover;
        ink = RGB(255, 255, 255);
      } else {
        fill = Palette::Danger;
        border = Palette::Danger;
        ink = RGB(255, 255, 255);
      }
      return;

    case ButtonStyle::AccentOutline:
      if (disabled) {
        fill = Palette::InputLocked;
        border = Palette::BorderSubtle;
        ink = Palette::TextDisabled;
      } else if (pressed) {
        fill = RGB(14, 33, 45);
        border = Palette::Accent;
        ink = Palette::AccentSoft;
      } else if (hovered) {
        fill = RGB(23, 52, 70);
        border = Palette::Accent;
        ink = Palette::TextPrimary;
      } else {
        fill = Palette::AccentTint;
        border = Palette::AccentBorder;
        ink = Palette::AccentSoft;
      }
      return;

    case ButtonStyle::SuccessOutline:
      fill = Palette::SuccessTint;
      border = Palette::SuccessBorder;
      ink = Palette::SuccessText;
      return;

    case ButtonStyle::GhostToggle:
      if (active) {
        fill = hovered ? RGB(23, 52, 70) : Palette::AccentTint;
        border = hovered ? Palette::Accent : Palette::AccentBorder;
        ink = Palette::AccentSoft;
        return;
      }
      [[fallthrough]];
    case ButtonStyle::Ghost:
      if (disabled) {
        fill = Palette::Card;
        border = Palette::Card;
        ink = Palette::TextDisabled;
      } else if (pressed) {
        fill = Palette::SecondaryPress;
        border = Palette::BorderControl;
        ink = Palette::TextPrimary;
      } else if (hovered) {
        fill = Palette::SecondaryBg;
        border = Palette::BorderControl;
        ink = Palette::TextPrimary;
      } else {
        fill = Palette::Card;
        border = Palette::Card;
        ink = Palette::TextSecondary;
      }
      return;

    case ButtonStyle::Tab:
      if (active) {
        fill = hovered ? RGB(21, 31, 41) : Palette::Card;
        border = Palette::Card;
        ink = Palette::TextPrimary;
      } else if (hovered) {
        fill = RGB(21, 30, 39);
        border = RGB(21, 30, 39);
        ink = Palette::TextSecondary;
      } else {
        fill = Palette::Card;
        border = Palette::Card;
        ink = Palette::TextMuted;
      }
      return;

    case ButtonStyle::Secondary:
    default:
      if (disabled) {
        fill = Palette::InputLocked;
        border = Palette::BorderSubtle;
        ink = Palette::TextDisabled;
      } else if (pressed) {
        fill = Palette::SecondaryPress;
        border = Palette::BorderHover;
        ink = Palette::TextPrimary;
      } else if (hovered) {
        fill = Palette::SecondaryHover;
        border = Palette::BorderHover;
        ink = Palette::TextPrimary;
      } else {
        fill = Palette::SecondaryBg;
        border = Palette::SecondaryBorder;
        ink = Palette::TextPrimary;
      }
      return;
  }
}

void drawStyledButton(const DRAWITEMSTRUCT* dis, const ButtonData& data, UINT dpi, HFONT bodyFont, HFONT boldFont) {
  const RECT rc = dis->rcItem;
  const int w = rc.right - rc.left;
  const int h = rc.bottom - rc.top;
  if (w <= 0 || h <= 0) {
    return;
  }

  HDC memDc = CreateCompatibleDC(dis->hDC);
  HBITMAP bmp = CreateCompatibleBitmap(dis->hDC, w, h);
  HGDIOBJ oldBmp = SelectObject(memDc, bmp);

  RECT local{0, 0, w, h};
  HBRUSH backdrop = CreateSolidBrush(Palette::Card);
  FillRect(memDc, &local, backdrop);
  DeleteObject(backdrop);

  const bool disabled = (dis->itemState & ODS_DISABLED) != 0;
  const bool pressed = !disabled && (dis->itemState & ODS_SELECTED) != 0;
  const bool showFocus = !disabled && (dis->itemState & ODS_FOCUS) != 0 && (dis->itemState & ODS_NOFOCUSRECT) == 0;

  COLORREF fill{}, border{}, ink{};
  resolveButtonColors(data.style, disabled, data.hovered, pressed, data.active, fill, border, ink);

  {
    Gdiplus::Graphics g(memDc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);

    if (data.style == ButtonStyle::Tab) {
      const float r = scaleF(6.0f, dpi);
      fillRoundedRect(g, Gdiplus::RectF(1.0f, 3.0f, static_cast<float>(w - 2), static_cast<float>(h - 7)),
                      r, toGdiPlus(fill));
      if (data.active) {
        const float barH = scaleF(2.5f, dpi);
        const float padX = scaleF(10.0f, dpi);
        fillRoundedRect(g, Gdiplus::RectF(padX, static_cast<float>(h) - barH,
                                          std::max(10.0f, static_cast<float>(w) - padX * 2.0f), barH),
                        barH * 0.5f, toGdiPlus(Palette::Accent));
      }
    } else {
      const float r = scaleF(6.0f, dpi);
      fillAndStrokeRoundedRect(g, Gdiplus::RectF(0.5f, 0.5f, static_cast<float>(w - 1), static_cast<float>(h - 1)),
                               r, toGdiPlus(fill), toGdiPlus(border), 1.0f);
    }

    if (showFocus) {
      const float inset = data.style == ButtonStyle::Tab ? 2.5f : 2.0f;
      strokeRoundedRect(g, Gdiplus::RectF(inset, inset, static_cast<float>(w) - inset * 2.0f,
                                          static_cast<float>(h) - inset * 2.0f),
                        scaleF(5.0f, dpi), toGdiPlus(Palette::Accent), scaleF(1.5f, dpi));
    }

    const std::wstring text = getRawText(dis->hwndItem);
    const bool useBold = (data.style == ButtonStyle::Primary || data.style == ButtonStyle::Danger ||
                          (data.style == ButtonStyle::Tab && data.active));
    HFONT font = useBold ? boldFont : bodyFont;
    HGDIOBJ oldFont = SelectObject(memDc, font);

    SIZE textSize{};
    if (!text.empty()) {
      GetTextExtentPoint32W(memDc, text.c_str(), static_cast<int>(text.size()), &textSize);
    }
    const int iconSz = (data.glyph != ButtonGlyph::None) ? scalePx(13, dpi) : 0;
    const int iconGap = (iconSz > 0 && !text.empty()) ? scalePx(7, dpi) : 0;
    const int contentW = iconSz + iconGap + textSize.cx;
    const int startX = std::max(scalePx(8, dpi), (w - contentW) / 2);

    if (iconSz > 0) {
      const float gy = (static_cast<float>(h) - static_cast<float>(iconSz)) * 0.5f;
      drawButtonGlyph(g, data.glyph, static_cast<float>(startX), gy, static_cast<float>(iconSz), ink);
    }

    if (!text.empty()) {
      SetBkMode(memDc, TRANSPARENT);
      SetTextColor(memDc, ink);
      RECT textRc{startX + iconSz + iconGap, 0, w - scalePx(6, dpi), h};
      if (data.style == ButtonStyle::Tab) {
        textRc.bottom -= scalePx(2, dpi);
      }
      DrawTextW(memDc, text.c_str(), static_cast<int>(text.size()), &textRc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    SelectObject(memDc, oldFont);
  }

  BitBlt(dis->hDC, rc.left, rc.top, w, h, memDc, 0, 0, SRCCOPY);
  SelectObject(memDc, oldBmp);
  DeleteObject(bmp);
  DeleteDC(memDc);
}

void drawToggleSwitchItem(const DRAWITEMSTRUCT* dis, const ToggleData& data, UINT dpi, HFONT bodyFont) {
  const RECT rc = dis->rcItem;
  const int w = rc.right - rc.left;
  const int h = rc.bottom - rc.top;
  if (w <= 0 || h <= 0) {
    return;
  }

  HDC memDc = CreateCompatibleDC(dis->hDC);
  HBITMAP bmp = CreateCompatibleBitmap(dis->hDC, w, h);
  HGDIOBJ oldBmp = SelectObject(memDc, bmp);

  RECT local{0, 0, w, h};
  HBRUSH backdrop = CreateSolidBrush(Palette::Card);
  FillRect(memDc, &local, backdrop);
  DeleteObject(backdrop);

  const bool disabled = (dis->itemState & ODS_DISABLED) != 0;
  const bool showFocus = !disabled && (dis->itemState & ODS_FOCUS) != 0 && (dis->itemState & ODS_NOFOCUSRECT) == 0;

  {
    Gdiplus::Graphics g(memDc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);

    const float trackW = scaleF(32.0f, dpi);
    const float trackH = scaleF(18.0f, dpi);
    const float trackX = 1.0f;
    const float trackY = (static_cast<float>(h) - trackH) * 0.5f;

    COLORREF trackFill = Palette::SwitchOff;
    COLORREF trackBorder = data.hovered && !disabled ? Palette::BorderHover : Palette::BorderControl;
    COLORREF knobColor = Palette::TextSecondary;
    if (disabled) {
      trackFill = data.checked ? RGB(23, 49, 63) : Palette::InputLocked;
      trackBorder = Palette::BorderSubtle;
      knobColor = Palette::TextDisabled;
    } else if (data.checked) {
      trackFill = data.hovered ? Palette::AccentHover : Palette::Accent;
      trackBorder = trackFill;
      knobColor = Palette::AccentInk;
    } else if (data.hovered) {
      trackFill = RGB(44, 62, 78);
      knobColor = Palette::TextPrimary;
    }

    fillAndStrokeRoundedRect(g, Gdiplus::RectF(trackX, trackY, trackW, trackH), trackH * 0.5f,
                             toGdiPlus(trackFill), toGdiPlus(trackBorder), 1.0f);

    const float knobD = trackH - scaleF(5.0f, dpi);
    const float pad = (trackH - knobD) * 0.5f;
    const float knobX = data.checked ? (trackX + trackW - knobD - pad) : (trackX + pad);
    const float knobY = trackY + pad;
    Gdiplus::SolidBrush knobBrush(toGdiPlus(knobColor));
    g.FillEllipse(&knobBrush, knobX, knobY, knobD, knobD);

    if (showFocus) {
      strokeRoundedRect(g, Gdiplus::RectF(0.5f, 1.0f, static_cast<float>(w - 1), static_cast<float>(h - 2)),
                        scaleF(5.0f, dpi), toGdiPlus(Palette::Accent), scaleF(1.25f, dpi));
    }
  }

  const std::wstring text = getRawText(dis->hwndItem);
  if (!text.empty()) {
    HGDIOBJ oldFont = SelectObject(memDc, bodyFont);
    SetBkMode(memDc, TRANSPARENT);
    SetTextColor(memDc, disabled ? Palette::TextDisabled : (data.hovered ? Palette::TextPrimary : Palette::TextSecondary));
    RECT textRc{scalePx(40, dpi), 0, w - scalePx(4, dpi), h};
    DrawTextW(memDc, text.c_str(), static_cast<int>(text.size()), &textRc,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(memDc, oldFont);
  }

  BitBlt(dis->hDC, rc.left, rc.top, w, h, memDc, 0, 0, SRCCOPY);
  SelectObject(memDc, oldBmp);
  DeleteObject(bmp);
  DeleteDC(memDc);
}

void drawComboBoxSurface(HWND hwnd, const ComboData& data, HDC targetDc, int w, int h, UINT dpi) {
  HDC memDc = CreateCompatibleDC(targetDc);
  HBITMAP bmp = CreateCompatibleBitmap(targetDc, w, h);
  HGDIOBJ oldBmp = SelectObject(memDc, bmp);

  RECT local{0, 0, w, h};
  HBRUSH backdrop = CreateSolidBrush(Palette::Card);
  FillRect(memDc, &local, backdrop);
  DeleteObject(backdrop);

  const bool disabled = !IsWindowEnabled(hwnd);
  const bool focused = !disabled && GetFocus() == hwnd;
  const bool dropped = SendMessageW(hwnd, CB_GETDROPPEDSTATE, 0, 0) != 0;

  const COLORREF fill = disabled ? Palette::InputLocked
                                 : ((data.hovered || dropped) ? Palette::InputHover : Palette::InputBg);
  const COLORREF border = disabled ? Palette::BorderSubtle
                                   : ((focused || dropped) ? Palette::Accent
                                                           : (data.hovered ? Palette::BorderHover : Palette::BorderControl));
  const COLORREF ink = disabled ? Palette::TextLocked : Palette::TextPrimary;
  const COLORREF chevronColor = disabled ? Palette::TextDisabled
                                         : ((focused || dropped) ? Palette::Accent : Palette::TextMuted);

  {
    Gdiplus::Graphics g(memDc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);

    fillAndStrokeRoundedRect(g, Gdiplus::RectF(0.5f, 0.5f, static_cast<float>(w - 1), static_cast<float>(h - 1)),
                             scaleF(6.0f, dpi), toGdiPlus(fill), toGdiPlus(border),
                             (focused || dropped) ? scaleF(1.3f, dpi) : 1.0f);

    const float cx = static_cast<float>(w - scalePx(15, dpi));
    const float cy = static_cast<float>(h) * 0.5f + (dropped ? -1.0f : 1.0f);
    const float arm = scaleF(3.6f, dpi);
    Gdiplus::Pen chevPen(toGdiPlus(chevronColor), scaleF(1.5f, dpi));
    chevPen.SetStartCap(Gdiplus::LineCapRound);
    chevPen.SetEndCap(Gdiplus::LineCapRound);
    chevPen.SetLineJoin(Gdiplus::LineJoinRound);
    const Gdiplus::PointF pts[] = {
        {cx - arm, dropped ? cy + arm * 0.55f : cy - arm * 0.55f},
        {cx, dropped ? cy - arm * 0.55f : cy + arm * 0.55f},
        {cx + arm, dropped ? cy + arm * 0.55f : cy - arm * 0.55f},
    };
    g.DrawLines(&chevPen, pts, 3);
  }

  const std::wstring text = readControlText(hwnd);
  if (!text.empty()) {
    HFONT font = reinterpret_cast<HFONT>(SendMessageW(hwnd, WM_GETFONT, 0, 0));
    HGDIOBJ oldFont = font ? SelectObject(memDc, font) : nullptr;
    SetBkMode(memDc, TRANSPARENT);
    SetTextColor(memDc, ink);
    RECT textRc{scalePx(10, dpi), 0, std::max(scalePx(12, dpi), w - scalePx(26, dpi)), h};
    DrawTextW(memDc, text.c_str(), static_cast<int>(text.size()), &textRc,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    if (oldFont) {
      SelectObject(memDc, oldFont);
    }
  }

  BitBlt(targetDc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
  SelectObject(memDc, oldBmp);
  DeleteObject(bmp);
  DeleteDC(memDc);
}

LRESULT CALLBACK buttonSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR refData) {
  auto* data = reinterpret_cast<ButtonData*>(refData);
  switch (msg) {
    case WM_ERASEBKGND:
      return 1;
    case WM_MOUSEMOVE:
      if (!data->hovered) {
        data->hovered = true;
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      trackMouseLeave(hwnd, data->tracking);
      break;
    case WM_MOUSELEAVE:
      data->tracking = false;
      if (data->hovered) {
        data->hovered = false;
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      break;
    case WM_ENABLE:
    case WM_SETTEXT:
      InvalidateRect(hwnd, nullptr, FALSE);
      break;
    case WM_NCDESTROY:
      RemoveWindowSubclass(hwnd, buttonSubclassProc, kButtonSubclassId);
      delete data;
      break;
  }
  return DefSubclassProc(hwnd, msg, wp, lp);
}

LRESULT CALLBACK toggleSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR refData) {
  auto* data = reinterpret_cast<ToggleData*>(refData);
  switch (msg) {
    case WM_ERASEBKGND:
      return 1;
    case WM_MOUSEMOVE:
      if (!data->hovered) {
        data->hovered = true;
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      trackMouseLeave(hwnd, data->tracking);
      break;
    case WM_MOUSELEAVE:
      data->tracking = false;
      if (data->hovered) {
        data->hovered = false;
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      break;
    case BM_GETCHECK:
      return data->checked ? BST_CHECKED : BST_UNCHECKED;
    case BM_SETCHECK: {
      const bool next = (wp == BST_CHECKED);
      if (data->checked != next) {
        data->checked = next;
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    }
    case WM_ENABLE:
    case WM_SETTEXT:
      InvalidateRect(hwnd, nullptr, FALSE);
      break;
    case WM_NCDESTROY:
      RemoveWindowSubclass(hwnd, toggleSubclassProc, kToggleSubclassId);
      delete data;
      break;
  }
  return DefSubclassProc(hwnd, msg, wp, lp);
}

LRESULT CALLBACK comboSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR refData) {
  auto* data = reinterpret_cast<ComboData*>(refData);
  switch (msg) {
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      HDC hdc = BeginPaint(hwnd, &ps);
      RECT r{};
      GetClientRect(hwnd, &r);
      const UINT dpi = GetDpiForWindow(hwnd);
      drawComboBoxSurface(hwnd, *data, hdc, r.right - r.left, r.bottom - r.top, dpi ? dpi : 96);
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_MOUSEMOVE:
      if (!data->hovered) {
        data->hovered = true;
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      trackMouseLeave(hwnd, data->tracking);
      break;
    case WM_MOUSELEAVE:
      data->tracking = false;
      if (data->hovered) {
        data->hovered = false;
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      break;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
    case WM_ENABLE:
    case WM_SETTEXT:
      InvalidateRect(hwnd, nullptr, FALSE);
      break;
    case WM_NCDESTROY:
      RemoveWindowSubclass(hwnd, comboSubclassProc, kComboSubclassId);
      delete data;
      break;
  }
  return DefSubclassProc(hwnd, msg, wp, lp);
}

LRESULT CALLBACK editSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR refData) {
  auto* data = reinterpret_cast<EditData*>(refData);
  const UINT dpi = GetDpiForWindow(hwnd) ? GetDpiForWindow(hwnd) : 96;
  switch (msg) {
    case WM_MOUSEMOVE:
      if (!data->hovered) {
        data->hovered = true;
        InvalidateRect(hwnd, nullptr, FALSE);
        invalidateParentContainer(hwnd, data->parent, dpi);
      }
      trackMouseLeave(hwnd, data->tracking);
      break;
    case WM_MOUSELEAVE:
      data->tracking = false;
      if (data->hovered) {
        data->hovered = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        invalidateParentContainer(hwnd, data->parent, dpi);
      }
      break;
    case WM_SETFOCUS:
      data->focused = true;
      invalidateParentContainer(hwnd, data->parent, dpi);
      break;
    case WM_KILLFOCUS:
      data->focused = false;
      invalidateParentContainer(hwnd, data->parent, dpi);
      break;
    case WM_NCDESTROY:
      RemoveWindowSubclass(hwnd, editSubclassProc, kEditSubclassId);
      delete data;
      break;
  }
  return DefSubclassProc(hwnd, msg, wp, lp);
}

} // namespace

void attachStyledButton(HWND hwnd, ButtonStyle style, ButtonGlyph glyph) {
  auto* data = new ButtonData{style, glyph};
  SetWindowSubclass(hwnd, buttonSubclassProc, kButtonSubclassId, reinterpret_cast<DWORD_PTR>(data));
}

void setButtonStyle(HWND hwnd, ButtonStyle style) {
  DWORD_PTR ref = 0;
  if (GetWindowSubclass(hwnd, buttonSubclassProc, kButtonSubclassId, &ref) && ref) {
    auto* data = reinterpret_cast<ButtonData*>(ref);
    if (data->style != style) {
      data->style = style;
      InvalidateRect(hwnd, nullptr, FALSE);
    }
  }
}

void setButtonGlyph(HWND hwnd, ButtonGlyph glyph) {
  DWORD_PTR ref = 0;
  if (GetWindowSubclass(hwnd, buttonSubclassProc, kButtonSubclassId, &ref) && ref) {
    auto* data = reinterpret_cast<ButtonData*>(ref);
    if (data->glyph != glyph) {
      data->glyph = glyph;
      InvalidateRect(hwnd, nullptr, FALSE);
    }
  }
}

void setButtonActive(HWND hwnd, bool active) {
  DWORD_PTR ref = 0;
  if (GetWindowSubclass(hwnd, buttonSubclassProc, kButtonSubclassId, &ref) && ref) {
    auto* data = reinterpret_cast<ButtonData*>(ref);
    if (data->active != active) {
      data->active = active;
      InvalidateRect(hwnd, nullptr, FALSE);
    }
  }
}

void attachToggleSwitch(HWND hwnd, bool initialChecked) {
  auto* data = new ToggleData{initialChecked};
  SetWindowSubclass(hwnd, toggleSubclassProc, kToggleSubclassId, reinterpret_cast<DWORD_PTR>(data));
}

bool toggleSwitchChecked(HWND hwnd) {
  return SendMessageW(hwnd, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

void setToggleSwitchChecked(HWND hwnd, bool checked) {
  SendMessageW(hwnd, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
}

bool flipToggleSwitch(HWND hwnd) {
  const bool next = !toggleSwitchChecked(hwnd);
  setToggleSwitchChecked(hwnd, next);
  return next;
}

void attachStyledCombo(HWND hwnd, UINT dpi) {
  auto* data = new ComboData{};
  SetWindowSubclass(hwnd, comboSubclassProc, kComboSubclassId, reinterpret_cast<DWORD_PTR>(data));
  updateComboMetrics(hwnd, dpi, scalePx(30, dpi));
}

void updateComboMetrics(HWND hwnd, UINT dpi, int targetClosedHeightPx) {
  const LRESULT currentField = SendMessageW(hwnd, CB_GETITEMHEIGHT, static_cast<WPARAM>(-1), 0);
  RECT r{};
  GetWindowRect(hwnd, &r);
  const int currentWindowH = r.bottom - r.top;
  int overhead = 0;
  if (currentField > 0 && currentWindowH > currentField && currentWindowH < currentField + scalePx(20, dpi)) {
    overhead = currentWindowH - static_cast<int>(currentField);
  } else {
    overhead = scalePx(6, dpi);
  }
  const int fieldH = std::max(scalePx(18, dpi), targetClosedHeightPx - overhead);
  SendMessageW(hwnd, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), fieldH);
  SendMessageW(hwnd, CB_SETITEMHEIGHT, 0, scalePx(28, dpi));
}

void applyComboDropdownDarkTheme(HWND combo) {
  COMBOBOXINFO info{sizeof(info)};
  if (GetComboBoxInfo(combo, &info) && info.hwndList) {
    SetWindowTheme(info.hwndList, L"DarkMode_Explorer", nullptr);
  }
}

std::wstring readControlText(HWND hwnd) {
  wchar_t cls[32]{};
  GetClassNameW(hwnd, cls, static_cast<int>(std::size(cls)));
  if (_wcsicmp(cls, L"ComboBox") == 0) {
    const LRESULT idx = SendMessageW(hwnd, CB_GETCURSEL, 0, 0);
    if (idx != CB_ERR) {
      const LRESULT len = SendMessageW(hwnd, CB_GETLBTEXTLEN, static_cast<WPARAM>(idx), 0);
      if (len >= 0) {
        std::wstring s(static_cast<size_t>(len) + 1, L'\0');
        const LRESULT copied = SendMessageW(hwnd, CB_GETLBTEXT, static_cast<WPARAM>(idx),
                                            reinterpret_cast<LPARAM>(s.data()));
        if (copied != CB_ERR) {
          s.resize(static_cast<size_t>(copied));
          return s;
        }
      }
    }
  }
  return getRawText(hwnd);
}

void attachStyledEdit(HWND edit, HWND notifyParent) {
  auto* data = new EditData{notifyParent};
  SetWindowSubclass(edit, editSubclassProc, kEditSubclassId, reinterpret_cast<DWORD_PTR>(data));
}

bool isEditHovered(HWND edit) {
  DWORD_PTR ref = 0;
  if (GetWindowSubclass(edit, editSubclassProc, kEditSubclassId, &ref) && ref) {
    return reinterpret_cast<EditData*>(ref)->hovered;
  }
  return false;
}

bool isEditFocused(HWND edit) {
  DWORD_PTR ref = 0;
  if (GetWindowSubclass(edit, editSubclassProc, kEditSubclassId, &ref) && ref) {
    return reinterpret_cast<EditData*>(ref)->focused;
  }
  return false;
}

void setEditReadOnly(HWND edit, bool readOnly) {
  SendMessageW(edit, EM_SETREADONLY, readOnly ? TRUE : FALSE, 0);
  LONG_PTR style = GetWindowLongPtrW(edit, GWL_STYLE);
  if (readOnly) {
    style &= ~WS_TABSTOP;
    if (GetFocus() == edit) {
      SetFocus(GetParent(edit));
    }
  } else {
    style |= WS_TABSTOP;
  }
  SetWindowLongPtrW(edit, GWL_STYLE, style);
  InvalidateRect(edit, nullptr, FALSE);
}

HWND createLogConsole(HWND parent, int controlId, HFONT monoFont) {
  static HMODULE richEditLib = LoadLibraryW(L"Msftedit.dll");
  const wchar_t* cls = richEditLib ? MSFTEDIT_CLASS : L"EDIT";
  HWND log = CreateWindowExW(
      0, cls, L"",
      WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL |
          WS_VSCROLL | WS_HSCROLL | WS_TABSTOP,
      0, 0, 100, 100, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(controlId)),
      GetModuleHandleW(nullptr), nullptr);
  if (!log) {
    return nullptr;
  }
  SendMessageW(log, WM_SETFONT, reinterpret_cast<WPARAM>(monoFont), TRUE);
  SetWindowTheme(log, L"DarkMode_Explorer", nullptr);
  if (richEditLib) {
    SendMessageW(log, EM_SETBKGNDCOLOR, 0, static_cast<LPARAM>(Palette::LogBg));
    SendMessageW(log, EM_EXLIMITTEXT, 0, 256 * 1024);
    CHARFORMAT2W cf{};
    cf.cbSize = sizeof(cf);
    cf.dwMask = CFM_COLOR;
    cf.crTextColor = Palette::LogText;
    SendMessageW(log, EM_SETCHARFORMAT, SCF_ALL, reinterpret_cast<LPARAM>(&cf));
  } else {
    SendMessageW(log, EM_SETLIMITTEXT, 256 * 1024, 0);
  }
  return log;
}

void layoutLogConsole(HWND log, int left, int top, int width, int height, UINT dpi) {
  MoveWindow(log, left, top, width, height, TRUE);
  RECT inner{scalePx(10, dpi), scalePx(6, dpi),
             std::max(scalePx(20, dpi), width - scalePx(10, dpi)),
             std::max(scalePx(14, dpi), height - scalePx(6, dpi))};
  SendMessageW(log, EM_SETRECT, 0, reinterpret_cast<LPARAM>(&inner));
}

namespace {
bool isRichEditControl(HWND log) {
  wchar_t cls[32]{};
  GetClassNameW(log, cls, static_cast<int>(std::size(cls)));
  return _wcsicmp(cls, L"RICHEDIT50W") == 0 || _wcsicmp(cls, L"RichEdit20W") == 0;
}

void appendRichSegment(HWND log, const wchar_t* text, size_t len, COLORREF color) {
  if (len == 0) {
    return;
  }
  std::wstring chunk(text, len);
  CHARRANGE endRange{-1, -1};
  SendMessageW(log, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&endRange));
  CHARFORMAT2W cf{};
  cf.cbSize = sizeof(cf);
  cf.dwMask = CFM_COLOR;
  cf.crTextColor = color;
  SendMessageW(log, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&cf));
  SendMessageW(log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(chunk.c_str()));
}
} // namespace

void appendRichLogBatch(HWND log, std::wstring_view batch, bool autoScroll, HFONT) {
  if (batch.empty() || !log) {
    return;
  }
  if (!isRichEditControl(log)) {
    const int length = GetWindowTextLengthW(log);
    if (length + static_cast<int>(batch.size()) > 220000) {
      SendMessageW(log, EM_SETSEL, 0, std::min(length, 110000));
      SendMessageW(log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(L""));
    }
    std::wstring owned(batch);
    SendMessageW(log, EM_SETSEL, static_cast<WPARAM>(-1), -1);
    SendMessageW(log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(owned.c_str()));
    return;
  }

  SendMessageW(log, WM_SETREDRAW, FALSE, 0);
  POINT savedScroll{};
  if (!autoScroll) {
    SendMessageW(log, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&savedScroll));
  }

  GETTEXTLENGTHEX gtl{GTL_DEFAULT, 1200};
  const LRESULT totalChars = SendMessageW(log, EM_GETTEXTLENGTHEX, reinterpret_cast<WPARAM>(&gtl), 0);
  if (totalChars > 0 && static_cast<size_t>(totalChars) + batch.size() > 220000) {
    CHARRANGE trimRange{0, std::min(static_cast<LONG>(totalChars), 110000L)};
    SendMessageW(log, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&trimRange));
    SendMessageW(log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(L""));
  }

  for (size_t pos = 0; pos < batch.size();) {
    const size_t nl = batch.find(L'\n', pos);
    const size_t lineEnd = (nl == batch.npos) ? batch.size() : nl + 1;
    std::wstring_view fullLine = batch.substr(pos, lineEnd - pos);
    std::wstring_view cleanLine = fullLine;
    while (!cleanLine.empty() && (cleanLine.back() == L'\n' || cleanLine.back() == L'\r')) {
      cleanLine.remove_suffix(1);
    }

    const LogTone tone = classifyLogLine(cleanLine);
    const COLORREF tagCol = logTagColor(tone);
    const COLORREF bodyCol = logTextColor(tone);

    size_t tagLen = 0;
    if (cleanLine.starts_with(L'[')) {
      const size_t closeBracket = cleanLine.find(L']', 1);
      if (closeBracket != cleanLine.npos && closeBracket <= 20) {
        tagLen = closeBracket + 1;
      }
    }

    if (tagLen > 0) {
      appendRichSegment(log, fullLine.data(), tagLen, tagCol);
      appendRichSegment(log, fullLine.data() + tagLen, fullLine.size() - tagLen, bodyCol);
    } else {
      appendRichSegment(log, fullLine.data(), fullLine.size(), bodyCol);
    }
    pos = lineEnd;
  }

  if (autoScroll) {
    CHARRANGE endRange{-1, -1};
    SendMessageW(log, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&endRange));
    SendMessageW(log, WM_VSCROLL, SB_BOTTOM, 0);
    SendMessageW(log, WM_HSCROLL, SB_LEFT, 0);
  } else {
    SendMessageW(log, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&savedScroll));
  }
  SendMessageW(log, WM_SETREDRAW, TRUE, 0);
  InvalidateRect(log, nullptr, FALSE);
}

void clearLogConsole(HWND log) {
  if (!log) {
    return;
  }
  SendMessageW(log, WM_SETREDRAW, FALSE, 0);
  SetWindowTextW(log, L"");
  SendMessageW(log, WM_SETREDRAW, TRUE, 0);
  InvalidateRect(log, nullptr, FALSE);
}

std::wstring readLogConsoleText(HWND log) {
  if (!log) {
    return {};
  }
  if (!isRichEditControl(log)) {
    return getRawText(log);
  }
  GETTEXTLENGTHEX gtl{GTL_USECRLF, 1200};
  const LRESULT len = SendMessageW(log, EM_GETTEXTLENGTHEX, reinterpret_cast<WPARAM>(&gtl), 0);
  if (len <= 0) {
    return {};
  }
  std::wstring out(static_cast<size_t>(len) + 1, L'\0');
  GETTEXTEX gt{};
  gt.cb = static_cast<DWORD>(out.size() * sizeof(wchar_t));
  gt.flags = GT_USECRLF;
  gt.codepage = 1200;
  const LRESULT copied = SendMessageW(log, EM_GETTEXTEX, reinterpret_cast<WPARAM>(&gt),
                                      reinterpret_cast<LPARAM>(out.data()));
  out.resize(static_cast<size_t>(std::max<LRESULT>(0, copied)));
  return out;
}

void handleOwnerMeasureItem(MEASUREITEMSTRUCT* mis, UINT dpi) {
  if (mis && mis->CtlType == ODT_COMBOBOX) {
    mis->itemHeight = static_cast<UINT>(scalePx(28, dpi));
  }
}

bool handleOwnerDrawItem(const DRAWITEMSTRUCT* dis, UINT dpi, HFONT bodyFont, HFONT boldFont) {
  if (!dis) {
    return false;
  }
  if (dis->CtlType == ODT_BUTTON) {
    DWORD_PTR ref = 0;
    if (GetWindowSubclass(dis->hwndItem, buttonSubclassProc, kButtonSubclassId, &ref) && ref) {
      drawStyledButton(dis, *reinterpret_cast<ButtonData*>(ref), dpi, bodyFont, boldFont);
      return true;
    }
    if (GetWindowSubclass(dis->hwndItem, toggleSubclassProc, kToggleSubclassId, &ref) && ref) {
      drawToggleSwitchItem(dis, *reinterpret_cast<ToggleData*>(ref), dpi, bodyFont);
      return true;
    }
    return false;
  }
  if (dis->CtlType == ODT_COMBOBOX) {
    if (dis->itemState & ODS_COMBOBOXEDIT) {
      DWORD_PTR ref = 0;
      ComboData fallback{};
      ComboData* data = &fallback;
      if (GetWindowSubclass(dis->hwndItem, comboSubclassProc, kComboSubclassId, &ref) && ref) {
        data = reinterpret_cast<ComboData*>(ref);
      }
      const RECT& r = dis->rcItem;
      drawComboBoxSurface(dis->hwndItem, *data, dis->hDC, r.right - r.left, r.bottom - r.top, dpi);
      return true;
    }
    const RECT rc = dis->rcItem;
    const bool selected = (dis->itemState & ODS_SELECTED) != 0;
    const COLORREF bg = selected ? Palette::PopupSelected : Palette::PopupBg;
    HBRUSH fill = CreateSolidBrush(bg);
    FillRect(dis->hDC, &rc, fill);
    DeleteObject(fill);
    if (selected) {
      RECT bar{rc.left, rc.top + scalePx(4, dpi), rc.left + scalePx(3, dpi), rc.bottom - scalePx(4, dpi)};
      HBRUSH accent = CreateSolidBrush(Palette::Accent);
      FillRect(dis->hDC, &bar, accent);
      DeleteObject(accent);
    }
    if (dis->itemID != static_cast<UINT>(-1)) {
      const LRESULT len = SendMessageW(dis->hwndItem, CB_GETLBTEXTLEN, dis->itemID, 0);
      if (len >= 0) {
        std::wstring text(static_cast<size_t>(len) + 1, L'\0');
        const LRESULT copied = SendMessageW(dis->hwndItem, CB_GETLBTEXT, dis->itemID,
                                            reinterpret_cast<LPARAM>(text.data()));
        if (copied != CB_ERR) {
          text.resize(static_cast<size_t>(copied));
          HFONT comboFont = reinterpret_cast<HFONT>(SendMessageW(dis->hwndItem, WM_GETFONT, 0, 0));
          HGDIOBJ oldFont = SelectObject(dis->hDC, comboFont ? comboFont : bodyFont);
          SetBkMode(dis->hDC, TRANSPARENT);
          SetTextColor(dis->hDC, selected ? Palette::TextPrimary : Palette::TextSecondary);
          RECT textRc{rc.left + scalePx(10, dpi), rc.top, rc.right - scalePx(8, dpi), rc.bottom};
          DrawTextW(dis->hDC, text.c_str(), static_cast<int>(text.size()), &textRc,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
          SelectObject(dis->hDC, oldFont);
        }
      }
    }
    return true;
  }
  return false;
}

} // namespace vcam::ui
