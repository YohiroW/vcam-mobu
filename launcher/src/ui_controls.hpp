#pragma once

#include <windows.h>
#include <string>
#include <string_view>

namespace vcam::ui {

enum class ButtonStyle {
  Primary,
  Danger,
  Secondary,
  AccentOutline,
  SuccessOutline,
  Ghost,
  GhostToggle,
  Tab
};

enum class ButtonGlyph {
  None,
  Play,
  Stop,
  Copy,
  Check,
  Plug,
  Trash,
  Shield,
  Folder,
  Scroll
};

void attachStyledButton(HWND hwnd, ButtonStyle style, ButtonGlyph glyph = ButtonGlyph::None);
void setButtonStyle(HWND hwnd, ButtonStyle style);
void setButtonGlyph(HWND hwnd, ButtonGlyph glyph);
void setButtonActive(HWND hwnd, bool active);

void attachToggleSwitch(HWND hwnd, bool initialChecked);
bool toggleSwitchChecked(HWND hwnd);
void setToggleSwitchChecked(HWND hwnd, bool checked);
bool flipToggleSwitch(HWND hwnd);

void attachStyledCombo(HWND hwnd, UINT dpi);
void updateComboMetrics(HWND hwnd, UINT dpi, int targetClosedHeightPx);
void applyComboDropdownDarkTheme(HWND combo);
std::wstring readControlText(HWND hwnd);

void attachStyledEdit(HWND edit, HWND notifyParent);
bool isEditHovered(HWND edit);
bool isEditFocused(HWND edit);
void setEditReadOnly(HWND edit, bool readOnly);

HWND createLogConsole(HWND parent, int controlId, HFONT monoFont);
void layoutLogConsole(HWND log, int left, int top, int width, int height, UINT dpi);
void appendRichLogBatch(HWND log, std::wstring_view batch, bool autoScroll, HFONT monoFont);
void clearLogConsole(HWND log);
std::wstring readLogConsoleText(HWND log);

void handleOwnerMeasureItem(MEASUREITEMSTRUCT* mis, UINT dpi);
bool handleOwnerDrawItem(const DRAWITEMSTRUCT* dis, UINT dpi, HFONT bodyFont, HFONT boldFont);

} // namespace vcam::ui
