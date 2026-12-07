#include "i18n.hpp"
#include "resource.h"
#include "ui_controls.hpp"
#include "ui_theme.hpp"
#include "vcam/launcher_config.hpp"

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {
namespace fs = std::filesystem;
namespace ui = vcam::ui;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

enum Id {
  Network = 101,
  Copy,
  PrimaryAction,
  TabSettings,
  TabSetup,
  Port,
  Name,
  Encoder,
  Source,
  Fps,
  Bitrate,
  Control,
  Quality,
  Clients,
  Scale,
  Hud,
  Restart,
  Tray,
  Language,
  Version,
  Mode,
  Install,
  Uninstall,
  Firewall,
  Folder,
  LogAutoScroll,
  LogCopy,
  LogClear,
  LogFolder,
  Log,
  TrayStart,
  TrayStop,
  Show,
  Exit
};

constexpr std::array<const char*, 3> kSourceKeys{"auto", "mobu", "pattern"};
constexpr std::array<const char*, 5> kEncoderKeys{"auto", "nvenc", "amf", "qsv", "sw"};
constexpr std::array<const char*, 3> kControlKeys{"queue", "lock", "first-only"};
constexpr std::array<const char*, 2> kQualityKeys{"operator", "first"};
constexpr std::array<const char*, 4> kVersionKeys{"2024", "2025", "2026", "All"};
constexpr std::array<const char*, 2> kModeKeys{"UserEnv", "System"};
constexpr std::array<const char*, 3> kLanguageKeys{"auto", "zh-CN", "en"};

template <size_t N>
int keyIndex(const std::array<const char*, N>& keys, std::string_view value) {
  for (size_t i = 0; i < N; ++i) {
    if (keys[i] == value) {
      return static_cast<int>(i);
    }
  }
  return 0;
}

template <size_t N>
std::string comboSelectedKey(HWND cb, const std::array<const char*, N>& keys) {
  const LRESULT idx = SendMessageW(cb, CB_GETCURSEL, 0, 0);
  if (idx >= 0 && static_cast<size_t>(idx) < N) {
    return keys[static_cast<size_t>(idx)];
  }
  return keys[0];
}

template <size_t N>
void setComboOptions(HWND cb, const std::array<const wchar_t*, N>& labels, int selectedIndex) {
  SendMessageW(cb, CB_RESETCONTENT, 0, 0);
  for (const wchar_t* label : labels) {
    SendMessageW(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
  }
  const int clamped = (selectedIndex >= 0 && selectedIndex < static_cast<int>(N)) ? selectedIndex : 0;
  SendMessageW(cb, CB_SETCURSEL, static_cast<WPARAM>(clamped), 0);
  InvalidateRect(cb, nullptr, FALSE);
}

constexpr UINT trayCallback = WM_APP + 1;
using vcam::wideFromUtf8;

class Handle {
public:
  Handle() = default;
  ~Handle() { reset(); }
  Handle(const Handle&) = delete;
  Handle(Handle&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}
  Handle& operator=(const Handle&) = delete;
  HANDLE get() const { return handle_; }
  explicit operator bool() const { return handle_ != nullptr; }
  void reset(HANDLE h = nullptr) {
    if (handle_) {
      CloseHandle(handle_);
    }
    handle_ = h;
  }

private:
  HANDLE handle_{};
};

class Launcher {
public:
  HWND window{};
  LRESULT message(UINT msg, WPARAM wp, LPARAM lp);
  const wchar_t* initialWindowTitle() const { return tr().windowTitle; }

private:
  enum class GatewayPhase { Stopped, Starting, Running, Restarting, Stopping };

  struct FieldBox {
    int id{};
    const wchar_t* label{};
    bool isCombo{};
    RECT boxRect{};
  };

  struct LayoutMetrics {
    RECT headerCard{};
    RECT telemetryCards[4]{};
    RECT workspaceCard{};
    RECT workspaceHeader{};
    RECT infoBanner{};
    RECT languageLabelRect{};
    RECT logCard{};
    RECT logWell{};
    int workspaceDividerX{};
    int workspaceHintLeftX{};
    int logTitleRightX{};
    int setupLeftX{};
    int setupRightX{};
    int setupColW{};
    int settingsDividerY{};
  };

  const fs::path dir = vcam::launcherDirectory();
  const fs::path configPath = vcam::defaultLauncherConfigPath();
  const fs::path logDir = configPath.parent_path() / L"logs";
  vcam::LauncherConfig cfg = vcam::loadLauncherConfig(configPath);
  vcam::GatewayLiveStatus status;
  ui::UiLang activeLang{ui::uiLangFromResolved(vcam::resolveLanguage(cfg.language))};
  UINT dpi{96};

  HFONT fontBody{}, fontBodyBold{}, fontTitle{}, fontMicro{}, fontValue{}, fontMono{}, fontInputMono{};
  HBRUSH brushInput{}, brushInputHover{}, brushInputLocked{}, brushPopup{};

  NOTIFYICONDATAW icon{};
  HICON trayIconIdle{}, trayIconStarting{}, trayIconRunning{};
  ui::TrayStatusTone currentTrayTone{ui::TrayStatusTone::Idle};
  std::wstring currentTrayTip;
  UINT taskbarCreated{RegisterWindowMessageW(L"TaskbarCreated")};
  bool iconAdded{}, closing{}, stopping{};

  int activeTab{0};
  bool autoScroll{true};
  int invalidFieldId{0};
  std::wstring validationMessage;

  unsigned restartAttempt{};
  Clock::time_point retryAt{}, deadline{}, started{}, nextNetworkRefresh{};
  Clock::time_point copyFeedbackUntil{}, logCopyFeedbackUntil{};

  Handle process, stopEvent, job;
  std::thread reader;
  std::mutex linesMutex;
  std::string pending;
  std::vector<std::string> addresses;
  uint16_t displayedPort{};

  HWND tooltip{};
  std::wstring lastTooltipText;

  LayoutMetrics layoutCache{};
  std::array<FieldBox, 10> settingsFields{{
      {Name, L"Friendly Name", false, {}},
      {Port, L"WS Port", false, {}},
      {Source, L"Video Source", true, {}},
      {Encoder, L"Encoder", true, {}},
      {Fps, L"Frame Rate (fps)", false, {}},
      {Bitrate, L"Bitrate (Mbps)", false, {}},
      {Control, L"Control Policy", true, {}},
      {Quality, L"Quality Policy", true, {}},
      {Clients, L"Max Clients (0=\u221e)", false, {}},
      {Scale, L"HUD Scale", false, {}},
  }};
  std::array<FieldBox, 2> setupFields{{
      {Version, L"MotionBuilder Version", true, {}},
      {Mode, L"Install Mode", true, {}},
  }};

  HWND item(int id) const { return GetDlgItem(window, id); }
  int px(int logical) const { return MulDiv(logical, static_cast<int>(dpi), 96); }
  bool checked(int id) const { return ui::toggleSwitchChecked(item(id)); }
  std::wstring text(int id) const { return ui::readControlText(item(id)); }
  const ui::LauncherStrings& tr() const { return ui::launcherStrings(activeLang); }
  int measureTextPx(HFONT font, std::wstring_view value) const;
  GatewayPhase currentPhase() const;

  void addButton(int id, const wchar_t* title, ui::ButtonStyle style, ui::ButtonGlyph glyph = ui::ButtonGlyph::None,
                 bool tabStop = true);
  void addToggle(int id, const wchar_t* title, bool initialValue);
  void addEdit(int id, const std::wstring& value);
  void addCombo(int id);

  void create();
  void applyLanguage(bool initial = false);
  void createResources();
  void destroyResources();
  void loadTrayIcons();
  void destroyTrayIcons();
  void applyFonts();
  void computeAndApplyLayout();
  void paint(HDC hdc, const RECT& client);
  void paintHeader(Gdiplus::Graphics& g, HDC hdc);
  void paintTelemetry(Gdiplus::Graphics& g, HDC hdc);
  void paintWorkspace(Gdiplus::Graphics& g, HDC hdc);
  void paintLogCard(Gdiplus::Graphics& g, HDC hdc);

  void updateControlsState();
  void updateTrayState();
  void updateTooltipText();
  void switchTab(int tab);
  void refreshNetwork();
  void notify(const std::wstring& value) const;
  void append(const std::wstring& line);
  void drain();
  bool readSettings(bool report);
  bool save();
  void launch();
  void stop();
  void tick();
  void command(int id, int notification);
  void setupTool(int id);
  void trayMenu();
  void restore();
  bool copyStringToClipboard(const std::wstring& value) const;
  void copyAddress();
  void copyLog();
};

Launcher::GatewayPhase Launcher::currentPhase() const {
  if (stopping) {
    return GatewayPhase::Stopping;
  }
  if (retryAt != Clock::time_point{}) {
    return GatewayPhase::Restarting;
  }
  if (process) {
    return status.running ? GatewayPhase::Running : GatewayPhase::Starting;
  }
  return GatewayPhase::Stopped;
}

void Launcher::addButton(int id, const wchar_t* title, ui::ButtonStyle style, ui::ButtonGlyph glyph, bool tabStop) {
  const DWORD flags = WS_CHILD | WS_VISIBLE | BS_OWNERDRAW | (tabStop ? WS_TABSTOP : 0);
  HWND hwnd = CreateWindowExW(0, L"BUTTON", title, flags, 0, 0, 1, 1, window,
                              reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
  ui::attachStyledButton(hwnd, style, glyph);
}

void Launcher::addToggle(int id, const wchar_t* title, bool initialValue) {
  HWND hwnd = CreateWindowExW(0, L"BUTTON", title, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 1, 1,
                              window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                              GetModuleHandleW(nullptr), nullptr);
  ui::attachToggleSwitch(hwnd, initialValue);
}

void Launcher::addEdit(int id, const std::wstring& value) {
  HWND hwnd = CreateWindowExW(0, L"EDIT", value.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                              0, 0, 1, 1, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                              GetModuleHandleW(nullptr), nullptr);
  ui::attachStyledEdit(hwnd, window);
}

void Launcher::addCombo(int id) {
  HWND hwnd = CreateWindowExW(
      0, L"COMBOBOX", L"",
      WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL,
      0, 0, 1, 1, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
  ui::attachStyledCombo(hwnd, dpi);
}

int Launcher::measureTextPx(HFONT font, std::wstring_view value) const {
  if (value.empty() || !window) {
    return 0;
  }
  HDC hdc = GetDC(window);
  if (!hdc) {
    return 0;
  }
  HGDIOBJ old = SelectObject(hdc, font ? font : fontBody);
  SIZE sz{};
  GetTextExtentPoint32W(hdc, value.data(), static_cast<int>(value.size()), &sz);
  SelectObject(hdc, old);
  ReleaseDC(window, hdc);
  return MulDiv(sz.cx, 96, static_cast<int>(dpi));
}

void Launcher::createResources() {
  destroyResources();
  const bool preferCjk = (activeLang == ui::UiLang::ZhCn);
  const wchar_t* uiFamily = ui::selectUiFontFamily(preferCjk);
  const wchar_t* displayFamily = ui::selectDisplayFontFamily(preferCjk);
  const wchar_t* monoFamily = ui::selectMonoFontFamily();

  auto makeFont = [&](const wchar_t* family, int sizePx, int weight) {
    return CreateFontW(-px(sizePx), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, family);
  };

  fontBody = makeFont(uiFamily, 13, FW_NORMAL);
  fontBodyBold = makeFont(uiFamily, 13, FW_SEMIBOLD);
  fontTitle = makeFont(displayFamily, 16, FW_SEMIBOLD);
  fontMicro = makeFont(uiFamily, 11, FW_SEMIBOLD);
  fontValue = makeFont(uiFamily, 14, FW_SEMIBOLD);
  fontMono = makeFont(monoFamily, 12, FW_NORMAL);
  fontInputMono = makeFont(monoFamily, 13, FW_NORMAL);

  brushInput = CreateSolidBrush(ui::Palette::InputBg);
  brushInputHover = CreateSolidBrush(ui::Palette::InputHover);
  brushInputLocked = CreateSolidBrush(ui::Palette::InputLocked);
  brushPopup = CreateSolidBrush(ui::Palette::PopupBg);
}

void Launcher::destroyResources() {
  for (HFONT* f : {&fontBody, &fontBodyBold, &fontTitle, &fontMicro, &fontValue, &fontMono, &fontInputMono}) {
    if (*f) {
      DeleteObject(*f);
      *f = nullptr;
    }
  }
  for (HBRUSH* b : {&brushInput, &brushInputHover, &brushInputLocked, &brushPopup}) {
    if (*b) {
      DeleteObject(*b);
      *b = nullptr;
    }
  }
}

void Launcher::loadTrayIcons() {
  destroyTrayIcons();
  const int iconSize = GetSystemMetricsForDpi(SM_CXSMICON, dpi);
  trayIconIdle = ui::createTrayStatusIcon(iconSize, ui::TrayStatusTone::Idle);
  trayIconStarting = ui::createTrayStatusIcon(iconSize, ui::TrayStatusTone::Starting);
  trayIconRunning = ui::createTrayStatusIcon(iconSize, ui::TrayStatusTone::Running);
}

void Launcher::destroyTrayIcons() {
  for (HICON* h : {&trayIconIdle, &trayIconStarting, &trayIconRunning}) {
    if (*h) {
      DestroyIcon(*h);
      *h = nullptr;
    }
  }
}

void Launcher::applyFonts() {
  createResources();
  for (HWND child = GetWindow(window, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
    const int id = GetDlgCtrlID(child);
    HFONT f = fontBody;
    if (id == Log) {
      f = fontMono;
    } else if (id == Network || id == Port || id == Fps || id == Bitrate || id == Clients || id == Scale) {
      f = fontInputMono;
    } else if (id == PrimaryAction) {
      f = fontBodyBold;
    }
    SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
  }
  for (int id : {Network, Source, Encoder, Control, Quality, Language, Version, Mode}) {
    if (HWND cb = item(id)) {
      const int h = (id == Network) ? px(32) : (id == Language ? px(28) : px(30));
      ui::updateComboMetrics(cb, dpi, h);
    }
  }
}

void Launcher::create() {
  dpi = GetDpiForWindow(window);
  if (!dpi) {
    dpi = 96;
  }
  ui::applyDarkWindowFrame(window);
  createResources();
  loadTrayIcons();

  // Header controls
  addCombo(Network);
  addButton(Copy, L"", ui::ButtonStyle::Secondary, ui::ButtonGlyph::Copy);
  addButton(PrimaryAction, L"", ui::ButtonStyle::Primary, ui::ButtonGlyph::Play);

  // Workspace tabs
  addButton(TabSettings, L"", ui::ButtonStyle::Tab, ui::ButtonGlyph::None);
  ui::setButtonActive(item(TabSettings), true);
  addButton(TabSetup, L"", ui::ButtonStyle::Tab, ui::ButtonGlyph::None);

  // Tab 0: Gateway Settings
  addEdit(Name, wideFromUtf8(cfg.friendlyName));
  addEdit(Port, std::to_wstring(cfg.wsPort));
  addCombo(Source);
  addCombo(Encoder);
  addEdit(Fps, std::to_wstring(cfg.fps));
  addEdit(Bitrate, std::to_wstring(cfg.bitrateMbps));
  addCombo(Control);
  addCombo(Quality);
  addEdit(Clients, std::to_wstring(cfg.maxClients));
  addEdit(Scale, std::format(L"{:.2f}", cfg.hudScale));

  addToggle(Hud, L"", cfg.enableHud);
  addToggle(Restart, L"", cfg.autoRestartOnCrash);
  addToggle(Tray, L"", cfg.minimizeToTray);
  addCombo(Language);

  // Tab 1: Setup & MotionBuilder
  addCombo(Version);
  addCombo(Mode);
  addButton(Install, L"", ui::ButtonStyle::AccentOutline, ui::ButtonGlyph::Plug);
  addButton(Uninstall, L"", ui::ButtonStyle::Secondary, ui::ButtonGlyph::Trash);
  addButton(Firewall, L"", ui::ButtonStyle::AccentOutline, ui::ButtonGlyph::Shield);
  addButton(Folder, L"", ui::ButtonStyle::Secondary, ui::ButtonGlyph::Folder);

  // Log toolbar & console
  addButton(LogAutoScroll, L"", ui::ButtonStyle::GhostToggle, ui::ButtonGlyph::Scroll);
  ui::setButtonActive(item(LogAutoScroll), autoScroll);
  addButton(LogCopy, L"", ui::ButtonStyle::Ghost, ui::ButtonGlyph::Copy);
  addButton(LogClear, L"", ui::ButtonStyle::Ghost, ui::ButtonGlyph::Trash);
  addButton(LogFolder, L"", ui::ButtonStyle::Ghost, ui::ButtonGlyph::Folder);
  ui::createLogConsole(window, Log, fontMono);

  // Tooltip for DCC Bridge telemetry card
  tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
                            WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                            CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                            window, nullptr, GetModuleHandleW(nullptr), nullptr);
  if (tooltip) {
    SetWindowTheme(tooltip, L"DarkMode_Explorer", nullptr);
    SendMessageW(tooltip, TTM_SETMAXTIPWIDTH, 0, px(420));
    TOOLINFOW ti{sizeof(ti)};
    ti.uFlags = TTF_SUBCLASS;
    ti.hwnd = window;
    ti.uId = 1;
    ti.lpszText = const_cast<wchar_t*>(L"");
    SendMessageW(tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
  }

  icon.cbSize = sizeof(icon);
  icon.hWnd = window;
  icon.uID = 1;
  icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
  icon.uCallbackMessage = trayCallback;
  currentTrayTone = ui::TrayStatusTone::Idle;
  icon.hIcon = trayIconIdle ? trayIconIdle : LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_VCAM_APP));
  iconAdded = Shell_NotifyIconW(NIM_ADD, &icon) != FALSE;

  applyLanguage(true);
  switchTab(0);
  refreshNetwork();
  append(tr().logReady);
  SetTimer(window, 1, 150, nullptr);
}

void Launcher::applyLanguage(bool initial) {
  activeLang = ui::uiLangFromResolved(vcam::resolveLanguage(cfg.language));
  const auto& s = tr();

  SetWindowTextW(window, s.windowTitle);

  settingsFields[0].label = s.fieldFriendlyName;
  settingsFields[1].label = s.fieldWsPort;
  settingsFields[2].label = s.fieldSource;
  settingsFields[3].label = s.fieldEncoder;
  settingsFields[4].label = s.fieldFps;
  settingsFields[5].label = s.fieldBitrate;
  settingsFields[6].label = s.fieldControl;
  settingsFields[7].label = s.fieldQuality;
  settingsFields[8].label = s.fieldClients;
  settingsFields[9].label = s.fieldScale;
  setupFields[0].label = s.fieldMobuVersion;
  setupFields[1].label = s.fieldInstallMode;

  SetWindowTextW(item(Copy), copyFeedbackUntil != Clock::time_point{} ? s.btnCopied : s.btnCopy);
  SetWindowTextW(item(TabSettings), s.tabSettings);
  SetWindowTextW(item(TabSetup), s.tabSetup);
  SetWindowTextW(item(Hud), s.toggleHud);
  SetWindowTextW(item(Restart), s.toggleRestart);
  SetWindowTextW(item(Tray), s.toggleTray);
  SetWindowTextW(item(Install), s.btnInstall);
  SetWindowTextW(item(Uninstall), s.btnUninstall);
  SetWindowTextW(item(Firewall), s.btnFirewall);
  SetWindowTextW(item(Folder), s.btnLogFolder);
  SetWindowTextW(item(LogAutoScroll), s.btnAutoScroll);
  SetWindowTextW(item(LogCopy), logCopyFeedbackUntil != Clock::time_point{} ? s.btnCopied : s.btnCopy);
  SetWindowTextW(item(LogClear), s.btnClear);
  SetWindowTextW(item(LogFolder), s.btnLogs);

  auto comboIndex = [&](int id, int initialIdx) {
    if (initial) {
      return initialIdx;
    }
    const LRESULT cur = SendMessageW(item(id), CB_GETCURSEL, 0, 0);
    return cur == CB_ERR ? initialIdx : static_cast<int>(cur);
  };
  setComboOptions(item(Source), s.sourceOptions, comboIndex(Source, keyIndex(kSourceKeys, cfg.source)));
  setComboOptions(item(Encoder), s.encoderOptions, comboIndex(Encoder, keyIndex(kEncoderKeys, cfg.encoder)));
  setComboOptions(item(Control), s.controlOptions, comboIndex(Control, keyIndex(kControlKeys, cfg.controlPolicy)));
  setComboOptions(item(Quality), s.qualityOptions, comboIndex(Quality, keyIndex(kQualityKeys, cfg.qualityPolicy)));
  setComboOptions(item(Version), s.versionOptions, comboIndex(Version, keyIndex(kVersionKeys, cfg.mobuVersion)));
  setComboOptions(item(Mode), s.modeOptions, comboIndex(Mode, keyIndex(kModeKeys, cfg.mobuInstallMode)));
  setComboOptions(item(Language), s.langOptions, keyIndex(kLanguageKeys, cfg.language));

  if (!initial && addresses.empty()) {
    SendMessageW(item(Network), CB_RESETCONTENT, 0, 0);
    SendMessageW(item(Network), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s.noLanAddress));
    SendMessageW(item(Network), CB_SETCURSEL, 0, 0);
    InvalidateRect(item(Network), nullptr, FALSE);
  }
  if (!initial) {
    invalidFieldId = 0;
    validationMessage.clear();
  }

  applyFonts();
  computeAndApplyLayout();
  currentTrayTip.clear();
  lastTooltipText.clear();
  updateControlsState();
}

void Launcher::computeAndApplyLayout() {
  RECT client{};
  GetClientRect(window, &client);
  const int w = MulDiv(client.right, 96, static_cast<int>(dpi));
  const int h = MulDiv(client.bottom, 96, static_cast<int>(dpi));
  if (w <= 0 || h <= 0) {
    return;
  }

  const auto& s = tr();
  const int margin = 16;
  const int gap = 10;
  const int innerW = std::max(300, w - 2 * margin);
  auto toRect = [&](int left, int top, int width, int height) -> RECT {
    return RECT{px(left), px(top), px(left + width), px(top + height)};
  };
  auto place = [&](int id, int left, int top, int width, int height) {
    MoveWindow(item(id), px(left), px(top), px(width), px(height), TRUE);
  };
  auto placeEdit = [&](int id, const RECT& boxRect) {
    const int padX = px(10);
    const int editH = px(18);
    const int editY = boxRect.top + ((boxRect.bottom - boxRect.top) - editH) / 2;
    MoveWindow(item(id), boxRect.left + padX, editY, std::max<int>(10, (boxRect.right - boxRect.left) - 2 * padX),
               editH, TRUE);
  };
  auto buttonWidth = [&](HFONT font, std::wstring_view label, int extra, int minW) {
    return std::max(minW, measureTextPx(font, label) + extra);
  };

  // 1. Hero Header Card
  const int headerY = 14;
  const int headerH = 64;
  layoutCache.headerCard = toRect(margin, headerY, innerW, headerH);
  const int actionW = std::max({buttonWidth(fontBodyBold, s.btnStartGateway, 46, 132),
                                buttonWidth(fontBodyBold, s.btnStopGateway, 46, 132),
                                buttonWidth(fontBodyBold, s.btnStopping, 46, 132)});
  const int copyW = std::max(buttonWidth(fontBody, s.btnCopy, 38, 78),
                             buttonWidth(fontBody, s.btnCopied, 38, 78));
  const int netW = std::clamp(innerW - (268 + copyW + actionW), 168, 220);
  const int rightEdge = margin + innerW - 14;
  const int actionX = rightEdge - actionW;
  const int copyX = actionX - 8 - copyW;
  const int netX = copyX - 8 - netW;
  place(Network, netX, headerY + 16, netW, 180);
  place(Copy, copyX, headerY + 16, copyW, 32);
  place(PrimaryAction, actionX, headerY + 16, actionW, 32);

  // 2. Telemetry Strip
  const int teleY = 88;
  const int teleH = 62;
  const int cardW = (innerW - 3 * gap) / 4;
  for (int i = 0; i < 4; ++i) {
    const int cx = margin + i * (cardW + gap);
    const int cw = (i == 3) ? (margin + innerW - cx) : cardW;
    layoutCache.telemetryCards[i] = toRect(cx, teleY, cw, teleH);
  }
  if (tooltip) {
    TOOLINFOW ti{sizeof(ti)};
    ti.hwnd = window;
    ti.uId = 1;
    ti.rect = layoutCache.telemetryCards[1];
    SendMessageW(tooltip, TTM_NEWTOOLRECTW, 0, reinterpret_cast<LPARAM>(&ti));
  }

  // 3. Workspace Card
  const int wsY = 160;
  const int wsH = 228;
  layoutCache.workspaceCard = toRect(margin, wsY, innerW, wsH);
  layoutCache.workspaceHeader = toRect(margin, wsY, innerW, 40);
  const int tabSettingsW = buttonWidth(fontBodyBold, s.tabSettings, 28, 108);
  const int tabSetupW = buttonWidth(fontBodyBold, s.tabSetup, 28, 148);
  place(TabSettings, margin + 12, wsY + 4, tabSettingsW, 34);
  place(TabSetup, margin + 12 + tabSettingsW + 6, wsY + 4, tabSetupW, 34);
  layoutCache.workspaceHintLeftX = px(margin + 12 + tabSettingsW + 6 + tabSetupW + 12);

  // Tab 0: 5x2 grid + bottom toggle bar & language selector
  const int padX = 16;
  const int colGap = 10;
  const int colW = (innerW - 2 * padX - 4 * colGap) / 5;
  for (int idx = 0; idx < 10; ++idx) {
    const int row = idx / 5;
    const int col = idx % 5;
    const int cx = margin + padX + col * (colW + colGap);
    const int cw = (col == 4) ? (margin + innerW - padX - cx) : colW;
    const int boxY = wsY + 71 + row * 60;
    settingsFields[idx].boxRect = toRect(cx, boxY, cw, 30);
    if (settingsFields[idx].isCombo) {
      place(settingsFields[idx].id, cx, boxY, cw, 180);
    } else {
      placeEdit(settingsFields[idx].id, settingsFields[idx].boxRect);
    }
  }
  layoutCache.settingsDividerY = px(wsY + 175);
  const int toggleY = wsY + 186;
  const int langComboW = 124;
  const int langComboX = margin + innerW - padX - langComboW;
  const int langLblW = std::max(44, measureTextPx(fontBody, s.labelLanguage) + 4);
  const int langLblX = langComboX - 8 - langLblW;
  layoutCache.languageLabelRect = toRect(langLblX, toggleY, langLblW, 28);
  place(Language, langComboX, toggleY, langComboW, 180);

  auto toggleWidth = [&](const wchar_t* title) {
    return 40 + measureTextPx(fontBody, title) + 12;
  };
  const int hudW = toggleWidth(s.toggleHud);
  const int restartW = toggleWidth(s.toggleRestart);
  const int trayW = std::min(toggleWidth(s.toggleTray),
                             std::max(100, langLblX - 10 - (margin + padX + hudW + 12 + restartW + 12)));
  place(Hud, margin + padX, toggleY, hudW, 28);
  place(Restart, margin + padX + hudW + 12, toggleY, restartW, 28);
  place(Tray, margin + padX + hudW + 12 + restartW + 12, toggleY, trayW, 28);

  // Tab 1: Setup & MotionBuilder two-column grid
  const int halfW = (innerW - 2 * padX - 28) / 2;
  const int leftX = margin + padX;
  const int rightX = margin + innerW - padX - halfW;
  layoutCache.workspaceDividerX = px(margin + innerW / 2);
  layoutCache.setupLeftX = px(leftX);
  layoutCache.setupRightX = px(rightX);
  layoutCache.setupColW = px(halfW);

  const int subColW = (halfW - 10) / 2;
  setupFields[0].boxRect = toRect(leftX, wsY + 133, subColW, 30);
  setupFields[1].boxRect = toRect(leftX + subColW + 10, wsY + 133, halfW - subColW - 10, 30);
  place(Version, leftX, wsY + 133, subColW, 180);
  place(Mode, leftX + subColW + 10, wsY + 133, halfW - subColW - 10, 180);
  place(Install, leftX, wsY + 178, subColW, 32);
  place(Uninstall, leftX + subColW + 10, wsY + 178, halfW - subColW - 10, 32);

  layoutCache.infoBanner = toRect(rightX, wsY + 133, halfW, 30);
  const int rightBtnW = (halfW - 10) / 2;
  place(Firewall, rightX, wsY + 178, rightBtnW, 32);
  place(Folder, rightX + rightBtnW + 10, wsY + 178, halfW - rightBtnW - 10, 32);

  // 4. Live Log Console Card
  const int logY = 398;
  const int logH = std::max(130, h - logY - 14);
  layoutCache.logCard = toRect(margin, logY, innerW, logH);
  const int logRight = margin + innerW - 12;
  const int logFolderW = buttonWidth(fontBody, s.btnLogs, 34, 68);
  const int logClearW = buttonWidth(fontBody, s.btnClear, 34, 68);
  const int logCopyW = std::max(buttonWidth(fontBody, s.btnCopy, 34, 72),
                                buttonWidth(fontBody, s.btnCopied, 34, 72));
  const int logAutoW = buttonWidth(fontBody, s.btnAutoScroll, 34, 88);
  const int logAutoX = logRight - logFolderW - 6 - logClearW - 6 - logCopyW - 6 - logAutoW;
  place(LogFolder, logRight - logFolderW, logY + 6, logFolderW, 26);
  place(LogClear, logRight - logFolderW - 6 - logClearW, logY + 6, logClearW, 26);
  place(LogCopy, logRight - logFolderW - 6 - logClearW - 6 - logCopyW, logY + 6, logCopyW, 26);
  place(LogAutoScroll, logAutoX, logY + 6, logAutoW, 26);
  layoutCache.logTitleRightX = px(logAutoX - 8);

  layoutCache.logWell = toRect(margin + 12, logY + 40, innerW - 24, std::max(72, logH - 52));
  ui::layoutLogConsole(item(Log), layoutCache.logWell.left + px(2), layoutCache.logWell.top + px(2),
                       std::max<int>(40, (layoutCache.logWell.right - layoutCache.logWell.left) - px(4)),
                       std::max<int>(40, (layoutCache.logWell.bottom - layoutCache.logWell.top) - px(4)), dpi);

  for (int id : {Network, Source, Encoder, Control, Quality, Language, Version, Mode}) {
    if (HWND cb = item(id)) {
      const int ch = (id == Network) ? px(32) : (id == Language ? px(28) : px(30));
      ui::updateComboMetrics(cb, dpi, ch);
    }
  }
  RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void Launcher::switchTab(int tab) {
  activeTab = (tab == 1) ? 1 : 0;
  ui::setButtonActive(item(TabSettings), activeTab == 0);
  ui::setButtonActive(item(TabSetup), activeTab == 1);

  const int show0 = (activeTab == 0) ? SW_SHOW : SW_HIDE;
  const int show1 = (activeTab == 1) ? SW_SHOW : SW_HIDE;
  for (const auto& f : settingsFields) {
    ShowWindow(item(f.id), show0);
  }
  for (int id : {Hud, Restart, Tray, Language}) {
    ShowWindow(item(id), show0);
  }
  for (const auto& f : setupFields) {
    ShowWindow(item(f.id), show1);
  }
  for (int id : {Install, Uninstall, Firewall, Folder}) {
    ShowWindow(item(id), show1);
  }
  InvalidateRect(window, nullptr, FALSE);
}

void Launcher::updateControlsState() {
  const auto& s = tr();
  const GatewayPhase phase = currentPhase();
  const bool locked = (phase != GatewayPhase::Stopped);

  if (phase == GatewayPhase::Stopping) {
    SetWindowTextW(item(PrimaryAction), s.btnStopping);
    ui::setButtonStyle(item(PrimaryAction), ui::ButtonStyle::Danger);
    ui::setButtonGlyph(item(PrimaryAction), ui::ButtonGlyph::Stop);
    EnableWindow(item(PrimaryAction), FALSE);
  } else if (locked) {
    SetWindowTextW(item(PrimaryAction), s.btnStopGateway);
    ui::setButtonStyle(item(PrimaryAction), ui::ButtonStyle::Danger);
    ui::setButtonGlyph(item(PrimaryAction), ui::ButtonGlyph::Stop);
    EnableWindow(item(PrimaryAction), TRUE);
  } else {
    SetWindowTextW(item(PrimaryAction), s.btnStartGateway);
    ui::setButtonStyle(item(PrimaryAction), ui::ButtonStyle::Primary);
    ui::setButtonGlyph(item(PrimaryAction), ui::ButtonGlyph::Play);
    EnableWindow(item(PrimaryAction), TRUE);
  }

  for (const auto& f : settingsFields) {
    if (f.id == Scale) {
      const bool scaleLocked = locked || !checked(Hud);
      ui::setEditReadOnly(item(Scale), scaleLocked);
    } else if (f.isCombo) {
      EnableWindow(item(f.id), !locked);
    } else {
      ui::setEditReadOnly(item(f.id), locked);
    }
  }
  EnableWindow(item(Hud), !locked);

  updateTrayState();
  updateTooltipText();
  InvalidateRect(window, nullptr, FALSE);
}

void Launcher::updateTrayState() {
  const auto& s = tr();
  const GatewayPhase phase = currentPhase();
  ui::TrayStatusTone nextTone = ui::TrayStatusTone::Idle;
  const wchar_t* stateLabel = s.trayStateStopped;
  if (phase == GatewayPhase::Running) {
    nextTone = ui::TrayStatusTone::Running;
    stateLabel = s.trayStateRunning;
  } else if (phase == GatewayPhase::Starting) {
    nextTone = ui::TrayStatusTone::Starting;
    stateLabel = s.trayStateStarting;
  } else if (phase == GatewayPhase::Restarting) {
    nextTone = ui::TrayStatusTone::Starting;
    stateLabel = s.trayStateRestarting;
  } else if (phase == GatewayPhase::Stopping) {
    nextTone = ui::TrayStatusTone::Starting;
    stateLabel = s.trayStateStopping;
  }

  std::wstring nextTip = ui::formatW(s.trayTipFmt, stateLabel);
  if (phase == GatewayPhase::Running && !addresses.empty()) {
    nextTip += std::format(L" ({}:{})", wideFromUtf8(addresses.front()),
                           status.boundPort ? status.boundPort : cfg.wsPort);
  }
  if (nextTip.size() >= 127) {
    nextTip.resize(126);
  }

  if (iconAdded && (nextTone != currentTrayTone || nextTip != currentTrayTip)) {
    currentTrayTone = nextTone;
    currentTrayTip = nextTip;
    HICON hIcon = trayIconIdle;
    if (nextTone == ui::TrayStatusTone::Running) hIcon = trayIconRunning;
    else if (nextTone == ui::TrayStatusTone::Starting) hIcon = trayIconStarting;
    if (hIcon) {
      icon.hIcon = hIcon;
    }
    wcsncpy_s(icon.szTip, currentTrayTip.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &icon);
  }
}

void Launcher::updateTooltipText() {
  if (!tooltip) {
    return;
  }
  const auto& s = tr();
  std::wstring next;
  if (!status.captureInfo.empty()) {
    next = wideFromUtf8(status.captureInfo);
  } else if (currentPhase() == GatewayPhase::Stopped) {
    next = s.tipStopped;
  } else if (status.dccConnected) {
    next = s.tipConnected;
  } else {
    next = s.tipWaiting;
  }
  if (next == lastTooltipText) {
    return;
  }
  lastTooltipText = next;
  TOOLINFOW ti{sizeof(ti)};
  ti.hwnd = window;
  ti.uId = 1;
  ti.lpszText = const_cast<wchar_t*>(lastTooltipText.c_str());
  SendMessageW(tooltip, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&ti));
}

void Launcher::paint(HDC hdc, const RECT& client) {
  const int w = client.right - client.left;
  const int h = client.bottom - client.top;
  if (w <= 0 || h <= 0) {
    return;
  }

  HDC memDc = CreateCompatibleDC(hdc);
  HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
  HGDIOBJ oldBmp = SelectObject(memDc, bmp);

  HBRUSH bg = CreateSolidBrush(ui::Palette::Canvas);
  FillRect(memDc, &client, bg);
  DeleteObject(bg);

  {
    Gdiplus::Graphics g(memDc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);

    paintHeader(g, memDc);
    paintTelemetry(g, memDc);
    paintWorkspace(g, memDc);
    paintLogCard(g, memDc);
  }

  BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
  SelectObject(memDc, oldBmp);
  DeleteObject(bmp);
  DeleteDC(memDc);
}

void Launcher::paintHeader(Gdiplus::Graphics& g, HDC hdc) {
  const auto& s = tr();
  const RECT& card = layoutCache.headerCard;
  const float r = ui::scaleF(10.0f, dpi);
  ui::fillAndStrokeRoundedRect(
      g, Gdiplus::RectF(static_cast<float>(card.left), static_cast<float>(card.top),
                        static_cast<float>(card.right - card.left), static_cast<float>(card.bottom - card.top)),
      r, ui::toGdiPlus(ui::Palette::Card), ui::toGdiPlus(ui::Palette::BorderSubtle), 1.0f);

  const float emblemSz = ui::scaleF(36.0f, dpi);
  const float emblemX = static_cast<float>(card.left + px(14));
  const float emblemY = static_cast<float>(card.top) + (static_cast<float>(card.bottom - card.top) - emblemSz) * 0.5f;
  ui::drawViewfinderEmblem(g, emblemX, emblemY, emblemSz, true);

  const int textX = card.left + px(60);
  const wchar_t* title = s.headerTitle;
  HGDIOBJ oldFont = SelectObject(hdc, fontTitle);
  SetBkMode(hdc, TRANSPARENT);
  SetTextColor(hdc, ui::Palette::TextPrimary);
  SIZE titleSz{};
  GetTextExtentPoint32W(hdc, title, static_cast<int>(wcslen(title)), &titleSz);
  RECT titleRc{textX, card.top + px(11), textX + titleSz.cx + px(4), card.top + px(33)};
  DrawTextW(hdc, title, -1, &titleRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

  // Status Pill right beside title
  const GatewayPhase phase = currentPhase();
  const wchar_t* badgeText = s.statusStopped;
  COLORREF pillBg = ui::Palette::CardSubtle;
  COLORREF pillBorder = ui::Palette::BorderControl;
  COLORREF pillInk = ui::Palette::TextMuted;
  COLORREF dotCol = ui::Palette::Slate;
  if (phase == GatewayPhase::Running) {
    badgeText = s.statusRunning;
    pillBg = ui::Palette::SuccessTint;
    pillBorder = ui::Palette::SuccessBorder;
    pillInk = ui::Palette::SuccessText;
    dotCol = ui::Palette::Success;
  } else if (phase == GatewayPhase::Starting) {
    badgeText = s.statusStarting;
    pillBg = ui::Palette::WarningTint;
    pillBorder = ui::Palette::WarningBorder;
    pillInk = ui::Palette::WarningText;
    dotCol = ui::Palette::Warning;
  } else if (phase == GatewayPhase::Restarting) {
    badgeText = s.statusRestarting;
    pillBg = ui::Palette::WarningTint;
    pillBorder = ui::Palette::WarningBorder;
    pillInk = ui::Palette::WarningText;
    dotCol = ui::Palette::Warning;
  } else if (phase == GatewayPhase::Stopping) {
    badgeText = s.statusStopping;
    pillBg = ui::Palette::DangerTint;
    pillBorder = ui::Palette::DangerBorder;
    pillInk = ui::Palette::DangerText;
    dotCol = ui::Palette::DangerHover;
  }

  SelectObject(hdc, fontMicro);
  SIZE badgeSz{};
  GetTextExtentPoint32W(hdc, badgeText, static_cast<int>(wcslen(badgeText)), &badgeSz);
  const int pillX = textX + titleSz.cx + px(10);
  const int pillH = px(20);
  const int pillY = card.top + px(12);
  const int pillW = badgeSz.cx + px(24);
  RECT netRect{};
  GetWindowRect(item(Network), &netRect);
  MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&netRect), 2);

  if (pillX + pillW + px(10) < netRect.left) {
    const Gdiplus::RectF pillRf(static_cast<float>(pillX), static_cast<float>(pillY),
                                static_cast<float>(pillW), static_cast<float>(pillH));
    ui::fillAndStrokeRoundedRect(g, pillRf, static_cast<float>(pillH) * 0.5f,
                                 ui::toGdiPlus(pillBg), ui::toGdiPlus(pillBorder), 1.0f);
    const float d = ui::scaleF(6.0f, dpi);
    Gdiplus::SolidBrush dotBrush(ui::toGdiPlus(dotCol));
    g.FillEllipse(&dotBrush, static_cast<float>(pillX + px(8)),
                  static_cast<float>(pillY) + (static_cast<float>(pillH) - d) * 0.5f, d, d);
    SetTextColor(hdc, pillInk);
    RECT badgeRc{pillX + px(17), pillY, pillX + pillW - px(6), pillY + pillH};
    DrawTextW(hdc, badgeText, -1, &badgeRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
  }

  // Subtitle
  SelectObject(hdc, fontMicro);
  SetTextColor(hdc, ui::Palette::TextMuted);
  std::wstring sub = s.headerSubtitle;
  if (phase == GatewayPhase::Running && status.boundPort) {
    sub = ui::formatW(s.headerActivePortFmt, wideFromUtf8(cfg.friendlyName), status.boundPort);
  }
  RECT subRc{textX, card.top + px(36), std::max<int>(textX + 20, netRect.left - px(12)), card.top + px(54)};
  DrawTextW(hdc, sub.c_str(), static_cast<int>(sub.size()), &subRc,
            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

  SelectObject(hdc, oldFont);
}

void Launcher::paintTelemetry(Gdiplus::Graphics& g, HDC hdc) {
  const auto& s = tr();
  const GatewayPhase phase = currentPhase();
  const bool active = (phase == GatewayPhase::Running || phase == GatewayPhase::Starting);

  struct CardContent {
    const wchar_t* label{};
    std::wstring value;
    std::wstring sub;
    COLORREF valueColor{ui::Palette::TextPrimary};
    bool hasDot{false};
    COLORREF dotColor{ui::Palette::Slate};
  };

  std::array<CardContent, 4> cards;

  // Card 1: Encoder
  cards[0].label = s.cardEncoder;
  if (!status.activeEncoder.empty()) {
    cards[0].value = wideFromUtf8(status.activeEncoder);
    cards[0].valueColor = ui::Palette::Teal;
  } else {
    cards[0].value = active ? s.encoderInit : s.encoderStandby;
    cards[0].valueColor = active ? ui::Palette::WarningText : ui::Palette::TextSecondary;
  }
  cards[0].sub = ui::formatW(s.encoderSubFmt, s.encoderShort[keyIndex(kEncoderKeys, cfg.encoder)],
                             cfg.fps, cfg.bitrateMbps);

  // Card 2: DCC Bridge
  cards[1].label = s.cardDcc;
  cards[1].hasDot = true;
  if (status.dccConnected) {
    cards[1].value = s.dccConnected;
    cards[1].valueColor = ui::Palette::SuccessText;
    cards[1].dotColor = ui::Palette::Success;
    cards[1].sub = status.captureInfo.empty() ? s.dccLinkedSub : wideFromUtf8(status.captureInfo);
  } else {
    cards[1].value = s.dccOffline;
    cards[1].valueColor = ui::Palette::TextSecondary;
    cards[1].dotColor = active ? ui::Palette::Warning : ui::Palette::Slate;
    cards[1].sub = active ? s.dccWaiting : s.dccStopped;
  }

  // Card 3: Clients
  cards[2].label = s.cardClients;
  cards[2].value = ui::formatW(s.clientsValFmt, status.clients);
  cards[2].valueColor = (status.clients > 0) ? ui::Palette::AccentSoft : ui::Palette::TextPrimary;
  cards[2].sub = (cfg.maxClients == 0)
                     ? ui::formatW(s.clientsSubUnlimitedFmt, status.viewers)
                     : ui::formatW(s.clientsSubMaxFmt, status.viewers, cfg.maxClients);

  // Card 4: Operator
  cards[3].label = s.cardOperator;
  cards[3].hasDot = true;
  if (status.hasOperator) {
    cards[3].value = s.operatorActive;
    cards[3].valueColor = ui::Palette::AccentSoft;
    cards[3].dotColor = ui::Palette::Accent;
  } else {
    cards[3].value = s.operatorNone;
    cards[3].valueColor = ui::Palette::TextSecondary;
    cards[3].dotColor = ui::Palette::Slate;
  }
  cards[3].sub = ui::formatW(s.operatorSubFmt,
                             s.controlShort[keyIndex(kControlKeys, cfg.controlPolicy)],
                             s.qualityShort[keyIndex(kQualityKeys, cfg.qualityPolicy)]);

  HGDIOBJ oldFont = SelectObject(hdc, fontMicro);
  SetBkMode(hdc, TRANSPARENT);
  const float r = ui::scaleF(8.0f, dpi);

  for (int i = 0; i < 4; ++i) {
    const RECT& rc = layoutCache.telemetryCards[i];
    ui::fillAndStrokeRoundedRect(
        g, Gdiplus::RectF(static_cast<float>(rc.left), static_cast<float>(rc.top),
                          static_cast<float>(rc.right - rc.left), static_cast<float>(rc.bottom - rc.top)),
        r, ui::toGdiPlus(ui::Palette::Card), ui::toGdiPlus(ui::Palette::BorderSubtle), 1.0f);

    const int left = rc.left + px(12);
    const int right = rc.right - px(10);

    SelectObject(hdc, fontMicro);
    SetTextColor(hdc, ui::Palette::TextMuted);
    RECT lblRc{left, rc.top + px(7), right, rc.top + px(21)};
    DrawTextW(hdc, cards[i].label, -1, &lblRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    int valLeft = left;
    if (cards[i].hasDot) {
      const float dotD = ui::scaleF(6.5f, dpi);
      const float dotY = static_cast<float>(rc.top + px(22)) + (ui::scaleF(18.0f, dpi) - dotD) * 0.5f;
      Gdiplus::SolidBrush dotBrush(ui::toGdiPlus(cards[i].dotColor));
      g.FillEllipse(&dotBrush, static_cast<float>(left), dotY, dotD, dotD);
      valLeft += px(12);
    }

    SelectObject(hdc, fontValue);
    SetTextColor(hdc, cards[i].valueColor);
    RECT valRc{valLeft, rc.top + px(21), right, rc.top + px(40)};
    DrawTextW(hdc, cards[i].value.c_str(), static_cast<int>(cards[i].value.size()), &valRc,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

    SelectObject(hdc, fontMicro);
    SetTextColor(hdc, ui::Palette::TextMuted);
    RECT subRc{left, rc.top + px(41), right, rc.bottom - px(5)};
    DrawTextW(hdc, cards[i].sub.c_str(), static_cast<int>(cards[i].sub.size()), &subRc,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
  }
  SelectObject(hdc, oldFont);
}

void Launcher::paintWorkspace(Gdiplus::Graphics& g, HDC hdc) {
  const auto& s = tr();
  const RECT& card = layoutCache.workspaceCard;
  const float r = ui::scaleF(10.0f, dpi);
  ui::fillAndStrokeRoundedRect(
      g, Gdiplus::RectF(static_cast<float>(card.left), static_cast<float>(card.top),
                        static_cast<float>(card.right - card.left), static_cast<float>(card.bottom - card.top)),
      r, ui::toGdiPlus(ui::Palette::Card), ui::toGdiPlus(ui::Palette::BorderSubtle), 1.0f);

  // Header bottom hairline
  Gdiplus::Pen hair(ui::toGdiPlus(ui::Palette::BorderSubtle), 1.0f);
  const float hdrBottom = static_cast<float>(layoutCache.workspaceHeader.bottom);
  g.DrawLine(&hair, static_cast<float>(card.left + 1), hdrBottom, static_cast<float>(card.right - 1), hdrBottom);

  // Header right status / validation badge
  HGDIOBJ oldFont = SelectObject(hdc, fontMicro);
  SetBkMode(hdc, TRANSPARENT);
  const bool locked = (currentPhase() != GatewayPhase::Stopped);
  std::wstring headerHint;
  COLORREF hintColor = ui::Palette::TextMuted;
  if (!validationMessage.empty()) {
    headerHint = validationMessage;
    hintColor = ui::Palette::DangerText;
  } else if (locked) {
    headerHint = s.hintLocked;
    hintColor = ui::Palette::WarningText;
  } else if (activeTab == 0) {
    headerHint = s.hintAutoSaved;
  } else {
    headerHint = s.hintCloseMobu;
  }
  SetTextColor(hdc, hintColor);
  RECT hintRc{layoutCache.workspaceHintLeftX, card.top + px(6), card.right - px(14),
              layoutCache.workspaceHeader.bottom - px(4)};
  DrawTextW(hdc, headerHint.c_str(), static_cast<int>(headerHint.size()), &hintRc,
            DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

  if (activeTab == 0) {
    const float fieldR = ui::scaleF(6.0f, dpi);
    for (const auto& f : settingsFields) {
      SelectObject(hdc, fontMicro);
      SetTextColor(hdc, (invalidFieldId == f.id) ? ui::Palette::DangerText : ui::Palette::TextMuted);
      RECT lblRc{f.boxRect.left, f.boxRect.top - px(19), f.boxRect.right, f.boxRect.top - px(2)};
      DrawTextW(hdc, f.label, -1, &lblRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

      if (!f.isCombo) {
        HWND edit = item(f.id);
        const bool isLocked = (GetWindowLongPtrW(edit, GWL_STYLE) & ES_READONLY) != 0;
        const bool hovered = !isLocked && ui::isEditHovered(edit);
        const bool focused = !isLocked && ui::isEditFocused(edit);
        const bool invalid = (invalidFieldId == f.id);

        const COLORREF fill = isLocked ? ui::Palette::InputLocked
                                       : (hovered ? ui::Palette::InputHover : ui::Palette::InputBg);
        const COLORREF border = invalid ? ui::Palette::DangerText
                                        : (isLocked ? ui::Palette::BorderSubtle
                                                    : (focused ? ui::Palette::Accent
                                                               : (hovered ? ui::Palette::BorderHover
                                                                          : ui::Palette::BorderControl)));
        const float strokeW = (focused || invalid) ? ui::scaleF(1.3f, dpi) : 1.0f;
        ui::fillAndStrokeRoundedRect(
            g, Gdiplus::RectF(static_cast<float>(f.boxRect.left) + 0.5f, static_cast<float>(f.boxRect.top) + 0.5f,
                              static_cast<float>(f.boxRect.right - f.boxRect.left) - 1.0f,
                              static_cast<float>(f.boxRect.bottom - f.boxRect.top) - 1.0f),
            fieldR, ui::toGdiPlus(fill), ui::toGdiPlus(border), strokeW);
      }
    }

    // Divider above toggles
    g.DrawLine(&hair, static_cast<float>(card.left + px(16)), static_cast<float>(layoutCache.settingsDividerY),
               static_cast<float>(card.right - px(16)), static_cast<float>(layoutCache.settingsDividerY));

    SelectObject(hdc, fontBody);
    SetTextColor(hdc, ui::Palette::TextSecondary);
    RECT langRc = layoutCache.languageLabelRect;
    DrawTextW(hdc, s.labelLanguage, -1, &langRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
  } else {
    // Tab 1: Setup & MotionBuilder
    g.DrawLine(&hair, static_cast<float>(layoutCache.workspaceDividerX), static_cast<float>(card.top + px(54)),
               static_cast<float>(layoutCache.workspaceDividerX), static_cast<float>(card.bottom - px(14)));

    const int leftX = layoutCache.setupLeftX;
    const int rightX = layoutCache.setupRightX;
    const int colW = layoutCache.setupColW;

    SelectObject(hdc, fontValue);
    SetTextColor(hdc, ui::Palette::TextPrimary);
    RECT lHead{leftX, card.top + px(54), leftX + colW, card.top + px(74)};
    DrawTextW(hdc, s.setupPluginHeading, -1, &lHead, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    RECT rHead{rightX, card.top + px(54), rightX + colW, card.top + px(74)};
    DrawTextW(hdc, s.setupFirewallHeading, -1, &rHead, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    SelectObject(hdc, fontMicro);
    SetTextColor(hdc, ui::Palette::TextMuted);
    RECT lDesc{leftX, card.top + px(76), leftX + colW, card.top + px(112)};
    DrawTextW(hdc, s.setupPluginDesc, -1, &lDesc, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
    RECT rDesc{rightX, card.top + px(76), rightX + colW, card.top + px(112)};
    DrawTextW(hdc, s.setupFirewallDesc, -1, &rDesc, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);

    for (const auto& f : setupFields) {
      RECT lblRc{f.boxRect.left, f.boxRect.top - px(19), f.boxRect.right, f.boxRect.top - px(2)};
      DrawTextW(hdc, f.label, -1, &lblRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    }

    // Right column info banner aligned cleanly with left combos
    const RECT& banner = layoutCache.infoBanner;
    RECT bannerLbl{banner.left, banner.top - px(19), banner.right, banner.top - px(2)};
    DrawTextW(hdc, s.setupTargetLabel, -1, &bannerLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    ui::fillAndStrokeRoundedRect(
        g, Gdiplus::RectF(static_cast<float>(banner.left) + 0.5f, static_cast<float>(banner.top) + 0.5f,
                          static_cast<float>(banner.right - banner.left) - 1.0f,
                          static_cast<float>(banner.bottom - banner.top) - 1.0f),
        ui::scaleF(6.0f, dpi), ui::toGdiPlus(ui::Palette::InputLocked),
        ui::toGdiPlus(ui::Palette::BorderSubtle), 1.0f);

    const uint16_t targetPort = status.boundPort ? status.boundPort : cfg.wsPort;
    std::wstring portText = targetPort
                                ? ui::formatW(s.setupPortActiveFmt, targetPort)
                                : s.setupPortDynamic;
    SelectObject(hdc, fontBody);
    SetTextColor(hdc, ui::Palette::TextSecondary);
    RECT bannerTextRc{banner.left + px(10), banner.top, banner.right - px(10), banner.bottom};
    DrawTextW(hdc, portText.c_str(), static_cast<int>(portText.size()), &bannerTextRc,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
  }
  SelectObject(hdc, oldFont);
}

void Launcher::paintLogCard(Gdiplus::Graphics& g, HDC hdc) {
  const auto& s = tr();
  const RECT& card = layoutCache.logCard;
  const float r = ui::scaleF(10.0f, dpi);
  ui::fillAndStrokeRoundedRect(
      g, Gdiplus::RectF(static_cast<float>(card.left), static_cast<float>(card.top),
                        static_cast<float>(card.right - card.left), static_cast<float>(card.bottom - card.top)),
      r, ui::toGdiPlus(ui::Palette::Card), ui::toGdiPlus(ui::Palette::BorderSubtle), 1.0f);

  const bool running = (currentPhase() == GatewayPhase::Running);
  const float dotD = ui::scaleF(6.5f, dpi);
  const float dotX = static_cast<float>(card.left + px(14));
  const float dotY = static_cast<float>(card.top + px(19)) - dotD * 0.5f;
  Gdiplus::SolidBrush dotBrush(ui::toGdiPlus(running ? ui::Palette::Success : ui::Palette::Slate));
  g.FillEllipse(&dotBrush, dotX, dotY, dotD, dotD);

  HGDIOBJ oldFont = SelectObject(hdc, fontMicro);
  SetBkMode(hdc, TRANSPARENT);
  SetTextColor(hdc, ui::Palette::TextSecondary);
  RECT titleRc{card.left + px(26), card.top + px(6),
               std::max<LONG>(card.left + px(80), layoutCache.logTitleRightX), card.top + px(32)};
  DrawTextW(hdc, s.logTitle, -1, &titleRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
  SelectObject(hdc, oldFont);

  const RECT& well = layoutCache.logWell;
  ui::fillAndStrokeRoundedRect(
      g, Gdiplus::RectF(static_cast<float>(well.left) + 0.5f, static_cast<float>(well.top) + 0.5f,
                        static_cast<float>(well.right - well.left) - 1.0f,
                        static_cast<float>(well.bottom - well.top) - 1.0f),
      ui::scaleF(6.0f, dpi), ui::toGdiPlus(ui::Palette::LogBg), ui::toGdiPlus(ui::Palette::BorderLog), 1.0f);
}

void Launcher::refreshNetwork() {
  nextNetworkRefresh = Clock::now() + 15s;
  const auto ips = vcam::enumerateLanIpv4Addresses();
  const auto port = status.boundPort ? status.boundPort : cfg.wsPort;
  if (addresses == ips && displayedPort == port && SendMessageW(item(Network), CB_GETCOUNT, 0, 0) > 0) {
    return;
  }
  const auto previous = text(Network);
  addresses = ips;
  displayedPort = port;
  SendMessageW(item(Network), CB_RESETCONTENT, 0, 0);
  for (const auto& ip : addresses) {
    const auto address = std::format(L"{}:{}", wideFromUtf8(ip), port);
    SendMessageW(item(Network), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(address.c_str()));
  }
  if (addresses.empty()) {
    SendMessageW(item(Network), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(tr().noLanAddress));
  }
  auto index = SendMessageW(item(Network), CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
                            reinterpret_cast<LPARAM>(previous.c_str()));
  SendMessageW(item(Network), CB_SETCURSEL, index == CB_ERR ? 0 : index, 0);
  EnableWindow(item(Copy), !addresses.empty() && port != 0);
  InvalidateRect(item(Network), nullptr, FALSE);
  updateTrayState();
}

void Launcher::notify(const std::wstring& value) const {
  MessageBoxW(window, value.c_str(), tr().windowTitle, MB_OK | MB_ICONWARNING);
}

void Launcher::append(const std::wstring& line) {
  ui::appendRichLogBatch(item(Log), line, autoScroll, fontMono);
}

void Launcher::drain() {
  std::string batch;
  {
    std::lock_guard lock(linesMutex);
    batch.swap(pending);
  }
  if (batch.empty()) {
    return;
  }
  std::wstring display;
  for (size_t start = 0; start < batch.size();) {
    const size_t end = batch.find('\n', start);
    auto line = std::string_view(batch).substr(start, end - start);
    if (line.ends_with('\r')) {
      line.remove_suffix(1);
    }
    vcam::parseGatewayLogLine(line, status);
    display += wideFromUtf8(line) + L"\r\n";
    if (end == batch.npos) {
      break;
    }
    start = end + 1;
  }
  append(display);
  updateControlsState();
  if (status.boundPort && status.boundPort != displayedPort) {
    refreshNetwork();
  }
}

bool Launcher::readSettings(bool report) {
  auto next = cfg;
  auto ascii = [&](int id) {
    auto value = text(id);
    if (std::ranges::any_of(value, [](wchar_t c) { return c > 127; })) {
      return std::string{};
    }
    std::string result;
    std::ranges::transform(value, std::back_inserter(result), [](wchar_t c) { return static_cast<char>(c); });
    return result;
  };
  auto invalid = [&](int id, const wchar_t* message) {
    if (report) {
      invalidFieldId = id;
      validationMessage = message;
      if (activeTab != 0) {
        switchTab(0);
      }
      SetFocus(item(id));
      SendMessageW(item(id), EM_SETSEL, 0, -1);
      InvalidateRect(window, nullptr, FALSE);
    }
    return false;
  };
  auto number = [&](int id, auto& dst, double minVal, double maxVal, const wchar_t* message) {
    using T = std::remove_reference_t<decltype(dst)>;
    const auto str = ascii(id);
    T value{};
    const auto [end, error] = std::from_chars(str.data(), str.data() + str.size(), value);
    if (error != std::errc{} || end != str.data() + str.size() || !std::isfinite(double(value)) ||
        value < minVal || value > maxVal) {
      return invalid(id, message);
    }
    dst = value;
    return true;
  };

  const auto& s = tr();
  next.friendlyName = ascii(Name);
  next.enableHud = checked(Hud);
  if (!vcam::validFriendlyName(next.friendlyName)) {
    return invalid(Name, s.valFriendlyName);
  }
  if (!number(Port, next.wsPort, 0, 65535, s.valWsPort) ||
      !number(Fps, next.fps, 1, 240, s.valFps) ||
      !number(Bitrate, next.bitrateMbps, 1, 100, s.valBitrate) ||
      !number(Clients, next.maxClients, 0, 64, s.valClients) ||
      (next.enableHud && !number(Scale, next.hudScale, 0.75, 1.5, s.valHudScale))) {
    return false;
  }
  next.hudScale = std::round(next.hudScale * 100) / 100;
  next.encoder = comboSelectedKey(item(Encoder), kEncoderKeys);
  next.source = comboSelectedKey(item(Source), kSourceKeys);
  next.controlPolicy = comboSelectedKey(item(Control), kControlKeys);
  next.qualityPolicy = comboSelectedKey(item(Quality), kQualityKeys);
  next.autoRestartOnCrash = checked(Restart);
  next.minimizeToTray = checked(Tray);
  next.language = comboSelectedKey(item(Language), kLanguageKeys);
  next.mobuVersion = comboSelectedKey(item(Version), kVersionKeys);
  next.mobuInstallMode = comboSelectedKey(item(Mode), kModeKeys);
  cfg = next;
  if (report) {
    invalidFieldId = 0;
    validationMessage.clear();
  }
  return true;
}

bool Launcher::save() {
  if (!readSettings(true)) {
    return false;
  }
  if (!vcam::saveLauncherConfig(configPath, cfg)) {
    notify(ui::formatW(tr().errSaveSettingsFmt, configPath.wstring()));
    return false;
  }
  return true;
}

void Launcher::launch() {
  const auto& s = tr();
  retryAt = {};
  const auto exe = dir / L"vcam_gateway.exe";
  const auto eventName = std::format("Local\\UnrealVCamStop-{}-{}", GetCurrentProcessId(), GetTickCount64());
  SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
  Handle output, input, pipeRead;
  HANDLE r{}, w{};
  auto fail = [&](const wchar_t* operation) {
    append(ui::formatW(s.logFailedFmt, operation, GetLastError()));
    job.reset();
    stopEvent.reset();
    updateControlsState();
  };
  if (!CreatePipe(&r, &w, &inherit, 0)) {
    fail(s.opCreatePipe);
    return;
  }
  pipeRead.reset(r);
  output.reset(w);
  if (!SetHandleInformation(r, HANDLE_FLAG_INHERIT, 0)) {
    fail(s.opSecurePipe);
    return;
  }
  HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (nul == INVALID_HANDLE_VALUE) {
    fail(s.opOpenStdin);
    return;
  }
  input.reset(nul);
  stopEvent.reset(CreateEventW(nullptr, TRUE, FALSE, wideFromUtf8(eventName).c_str()));
  if (!stopEvent) {
    fail(s.opCreateStopEvent);
    return;
  }
  // Closing the job also releases any descendants left by a crashed gateway.
  job.reset(CreateJobObjectW(nullptr, nullptr));
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  if (!job || !SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
    fail(s.opSetupJob);
    return;
  }
  std::error_code ec;
  fs::create_directories(logDir, ec);
  std::ofstream file(logDir / L"gateway.log", std::ios::binary | std::ios::app);
  if (!file) {
    append(s.logGatewayLogOpenFail);
  }
  STARTUPINFOW si{sizeof(si)};
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdInput = input.get();
  si.hStdOutput = si.hStdError = output.get();
  PROCESS_INFORMATION pi{};
  auto args = vcam::buildGatewayCommandLine(exe, cfg, eventName);
  if (!CreateProcessW(exe.c_str(), args.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED,
                      nullptr, dir.c_str(), &si, &pi)) {
    fail(s.opStartGateway);
    return;
  }
  Handle primary;
  primary.reset(pi.hThread);
  process.reset(pi.hProcess);
  if (!AssignProcessToJobObject(job.get(), process.get()) || ResumeThread(primary.get()) == DWORD(-1)) {
    const auto error = GetLastError();
    TerminateProcess(process.get(), 1);
    process.reset();
    SetLastError(error);
    fail(s.opStartSupervised);
    return;
  }
  reader = std::thread([this, pipe = std::move(pipeRead), log = std::move(file)]() mutable {
    std::string partial;
    char buffer[8192];
    DWORD count{};
    while (ReadFile(pipe.get(), buffer, sizeof(buffer), &count, nullptr) && count) {
      log.write(buffer, count).flush();
      partial.append(buffer, count);
      auto end = partial.rfind('\n');
      if (end != partial.npos) {
        std::lock_guard lock(linesMutex);
        pending.append(partial, 0, end + 1);
        partial.erase(0, end + 1);
      }
    }
    if (!partial.empty()) {
      std::lock_guard lock(linesMutex);
      pending += partial + '\n';
    }
  });
  status = {};
  started = Clock::now();
  refreshNetwork();
  updateControlsState();
}

void Launcher::stop() {
  retryAt = {};
  if (process && !stopping) {
    stopping = true;
    deadline = Clock::now() + 5s;
    SetEvent(stopEvent.get());
  }
  updateControlsState();
  if (closing && !process) {
    DestroyWindow(window);
  }
}

void Launcher::tick() {
  const auto& s = tr();
  drain();
  const auto now = Clock::now();
  if (copyFeedbackUntil != Clock::time_point{} && now >= copyFeedbackUntil) {
    copyFeedbackUntil = {};
    SetWindowTextW(item(Copy), s.btnCopy);
    ui::setButtonStyle(item(Copy), ui::ButtonStyle::Secondary);
    ui::setButtonGlyph(item(Copy), ui::ButtonGlyph::Copy);
  }
  if (logCopyFeedbackUntil != Clock::time_point{} && now >= logCopyFeedbackUntil) {
    logCopyFeedbackUntil = {};
    SetWindowTextW(item(LogCopy), s.btnCopy);
    ui::setButtonStyle(item(LogCopy), ui::ButtonStyle::Ghost);
    ui::setButtonGlyph(item(LogCopy), ui::ButtonGlyph::Copy);
  }

  if (process && WaitForSingleObject(process.get(), 0) == WAIT_OBJECT_0) {
    DWORD code{};
    GetExitCodeProcess(process.get(), &code);
    job.reset();
    reader.join();
    drain();
    process.reset();
    stopEvent.reset();
    status = {};
    append(ui::formatW(s.logExitedFmt, code));
    if (!stopping && checked(Restart) && !closing) {
      constexpr std::array delays{1s, 2s, 5s};
      if (now - started >= 30s) {
        restartAttempt = 0;
      }
      const auto delay = delays[restartAttempt];
      restartAttempt = std::min(restartAttempt + 1, 2u);
      retryAt = now + delay;
      append(ui::formatW(s.logRestartingFmt, delay.count()));
    }
    stopping = false;
    refreshNetwork();
    updateControlsState();
    if (closing) {
      DestroyWindow(window);
      return;
    }
  } else if (stopping && now >= deadline) {
    append(s.logShutdownTimeout);
    TerminateProcess(process.get(), 1);
    deadline = Clock::time_point::max();
  } else if (retryAt != Clock::time_point{} && now >= retryAt) {
    launch();
  }
  if (now >= nextNetworkRefresh) {
    refreshNetwork();
  }
}

void Launcher::setupTool(int id) {
  const auto& s = tr();
  if (!save()) {
    return;
  }
  fs::path scripts = dir / L"scripts";
  if (!fs::is_directory(scripts)) {
    scripts = dir.parent_path().parent_path() / L"scripts";
  }
  auto script = scripts / (id == Firewall ? L"configure_firewall.ps1" : L"install_mobu_plugin.ps1");
  if (!fs::is_regular_file(script)) {
    notify(ui::formatW(s.errScriptMissingFmt, script.wstring()));
    return;
  }
  std::wstring args = L"-NoProfile -NoExit -ExecutionPolicy Bypass -File " + vcam::quoteWindowsArgument(script.native());
  if (id == Firewall) {
    auto port = status.boundPort ? status.boundPort : cfg.wsPort;
    if (!port) {
      notify(s.errFirewallPort);
      return;
    }
    args += L" -GatewayPath " + vcam::quoteWindowsArgument((dir / L"vcam_gateway.exe").native());
    args += L" -WsPort " + std::to_wstring(port);
  } else {
    args += L" -MobuVersion " + wideFromUtf8(cfg.mobuVersion) + L" -Mode " + wideFromUtf8(cfg.mobuInstallMode);
    if (cfg.mobuVersion == "All") {
      args += L" -MaxAutoDetectYear 2026";
    }
    if (id == Uninstall) {
      args += L" -Uninstall";
    }
  }
  wchar_t system[MAX_PATH]{};
  GetSystemDirectoryW(system, MAX_PATH);
  const auto ps = fs::path(system) / L"WindowsPowerShell/v1.0/powershell.exe";
  const bool elevate = id == Firewall || cfg.mobuInstallMode == "System";
  if (reinterpret_cast<INT_PTR>(ShellExecuteW(window, elevate ? L"runas" : L"open", ps.c_str(),
                                              args.c_str(), dir.c_str(), SW_SHOWNORMAL)) <= 32) {
    notify(s.errStartSetupTool);
  }
}

bool Launcher::copyStringToClipboard(const std::wstring& value) const {
  if (value.empty()) {
    return false;
  }
  const size_t bytes = (value.size() + 1) * sizeof(wchar_t);
  auto data = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (!data) {
    return false;
  }
  bool ok = false;
  if (auto ptr = GlobalLock(data)) {
    memcpy(ptr, value.c_str(), bytes);
    GlobalUnlock(data);
    if (OpenClipboard(window)) {
      if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, data)) {
        data = nullptr;
        ok = true;
      }
      CloseClipboard();
    }
  }
  GlobalFree(data);
  return ok;
}

void Launcher::copyAddress() {
  if (copyStringToClipboard(text(Network))) {
    copyFeedbackUntil = Clock::now() + 1800ms;
    SetWindowTextW(item(Copy), tr().btnCopied);
    ui::setButtonStyle(item(Copy), ui::ButtonStyle::SuccessOutline);
    ui::setButtonGlyph(item(Copy), ui::ButtonGlyph::Check);
  }
}

void Launcher::copyLog() {
  if (copyStringToClipboard(ui::readLogConsoleText(item(Log)))) {
    logCopyFeedbackUntil = Clock::now() + 1800ms;
    SetWindowTextW(item(LogCopy), tr().btnCopied);
    ui::setButtonStyle(item(LogCopy), ui::ButtonStyle::SuccessOutline);
    ui::setButtonGlyph(item(LogCopy), ui::ButtonGlyph::Check);
  }
}

void Launcher::restore() {
  ShowWindow(window, SW_RESTORE);
  SetForegroundWindow(window);
}

void Launcher::trayMenu() {
  const auto& s = tr();
  HMENU menu = CreatePopupMenu();
  AppendMenuW(menu, MF_STRING, Show, s.trayShow);
  if (process || retryAt != Clock::time_point{}) {
    AppendMenuW(menu, MF_STRING | (stopping ? MF_GRAYED : 0), TrayStop, s.trayStop);
  } else {
    AppendMenuW(menu, MF_STRING, TrayStart, s.trayStart);
  }
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, Exit, s.trayExit);
  POINT pt{};
  GetCursorPos(&pt);
  SetForegroundWindow(window);
  int choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, window, nullptr);
  DestroyMenu(menu);
  PostMessageW(window, WM_NULL, 0, 0);
  if (choice) {
    command(choice, 0);
  }
}

void Launcher::command(int id, int notification) {
  if (closing) {
    return;
  }
  if (id == PrimaryAction) {
    if (process || retryAt != Clock::time_point{}) {
      stop();
    } else if (save()) {
      restartAttempt = 0;
      launch();
    }
  } else if (id == TrayStart && !process && save()) {
    restartAttempt = 0;
    launch();
  } else if (id == TrayStop) {
    stop();
  } else if (id == TabSettings) {
    switchTab(0);
  } else if (id == TabSetup) {
    switchTab(1);
  } else if (id == Exit) {
    SendMessageW(window, WM_CLOSE, 0, 0);
  } else if (id == Copy) {
    copyAddress();
  } else if (id == LogCopy) {
    copyLog();
  } else if (id == LogClear) {
    ui::clearLogConsole(item(Log));
  } else if (id == LogAutoScroll) {
    autoScroll = !autoScroll;
    ui::setButtonActive(item(LogAutoScroll), autoScroll);
    if (autoScroll) {
      SendMessageW(item(Log), WM_VSCROLL, SB_BOTTOM, 0);
    }
  } else if (id == Show) {
    restore();
  } else if (id == Install || id == Uninstall || id == Firewall) {
    setupTool(id);
  } else if (id == Folder || id == LogFolder) {
    std::error_code ec;
    fs::create_directories(logDir, ec);
    if (ec || reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open", logDir.c_str(), nullptr, nullptr, SW_SHOW)) <= 32) {
      notify(ui::formatW(tr().errOpenFolderFmt, logDir.wstring()));
    }
  } else if (id == Hud || id == Restart || id == Tray) {
    ui::flipToggleSwitch(item(id));
    if (id == Restart && !checked(Restart)) {
      retryAt = {};
    }
    if (id == Hud && invalidFieldId == Scale) {
      invalidFieldId = 0;
      validationMessage.clear();
    }
    readSettings(false);
    updateControlsState();
  } else if (notification == CBN_DROPDOWN) {
    ui::applyComboDropdownDarkTheme(item(id));
  } else if (notification == CBN_SELCHANGE) {
    InvalidateRect(item(id), nullptr, FALSE);
    if (id == Language) {
      const auto nextLang = comboSelectedKey(item(Language), kLanguageKeys);
      if (!readSettings(false)) {
        cfg.language = nextLang;
      }
      vcam::saveLauncherConfig(configPath, cfg);
      applyLanguage();
    } else if (id != Network) {
      readSettings(false);
      InvalidateRect(window, nullptr, FALSE);
    }
  } else if (notification == EN_CHANGE) {
    if (invalidFieldId != 0) {
      invalidFieldId = 0;
      validationMessage.clear();
      InvalidateRect(window, nullptr, FALSE);
    }
  } else if (id == Port && notification == EN_KILLFOCUS && readSettings(false)) {
    refreshNetwork();
  }
}

LRESULT Launcher::message(UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == taskbarCreated) {
    iconAdded = Shell_NotifyIconW(NIM_ADD, &icon) != FALSE;
    if (!iconAdded && !IsWindowVisible(window)) {
      restore();
    }
    return 0;
  }
  switch (msg) {
    case WM_CREATE:
      create();
      return 0;
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      HDC hdc = BeginPaint(window, &ps);
      RECT client{};
      GetClientRect(window, &client);
      paint(hdc, client);
      EndPaint(window, &ps);
      return 0;
    }
    case WM_MEASUREITEM:
      ui::handleOwnerMeasureItem(reinterpret_cast<MEASUREITEMSTRUCT*>(lp), dpi);
      return TRUE;
    case WM_DRAWITEM:
      if (ui::handleOwnerDrawItem(reinterpret_cast<const DRAWITEMSTRUCT*>(lp), dpi, fontBody, fontBodyBold)) {
        return TRUE;
      }
      break;
    case WM_CTLCOLOREDIT: {
      HDC hdc = reinterpret_cast<HDC>(wp);
      HWND edit = reinterpret_cast<HWND>(lp);
      const bool hovered = ui::isEditHovered(edit);
      SetTextColor(hdc, ui::Palette::TextPrimary);
      SetBkColor(hdc, hovered ? ui::Palette::InputHover : ui::Palette::InputBg);
      return reinterpret_cast<LRESULT>(hovered ? brushInputHover : brushInput);
    }
    case WM_CTLCOLORSTATIC: {
      HWND ctrl = reinterpret_cast<HWND>(lp);
      if (ctrl == item(Log)) {
        break;
      }
      if ((GetWindowLongPtrW(ctrl, GWL_STYLE) & ES_READONLY) != 0) {
        HDC hdc = reinterpret_cast<HDC>(wp);
        SetTextColor(hdc, ui::Palette::TextLocked);
        SetBkColor(hdc, ui::Palette::InputLocked);
        return reinterpret_cast<LRESULT>(brushInputLocked);
      }
      break;
    }
    case WM_CTLCOLORLISTBOX: {
      HDC hdc = reinterpret_cast<HDC>(wp);
      SetTextColor(hdc, ui::Palette::TextPrimary);
      SetBkColor(hdc, ui::Palette::PopupBg);
      return reinterpret_cast<LRESULT>(brushPopup);
    }
    case DM_GETDEFID: {
      if (HWND focused = GetFocus()) {
        wchar_t cls[32]{};
        GetClassNameW(focused, cls, static_cast<int>(std::size(cls)));
        if (_wcsicmp(cls, L"Button") == 0) {
          return MAKELRESULT(GetDlgCtrlID(focused), DC_HASDEFID);
        }
      }
      return 0;
    }
    case WM_COMMAND:
      command(LOWORD(wp), HIWORD(wp));
      return 0;
    case WM_TIMER:
      tick();
      return 0;
    case WM_GETMINMAXINFO: {
      auto* info = reinterpret_cast<MINMAXINFO*>(lp);
      info->ptMinTrackSize = {px(820), px(600)};
      return 0;
    }
    case WM_SIZE:
      if (wp == SIZE_MINIMIZED && checked(Tray) && iconAdded) {
        ShowWindow(window, SW_HIDE);
      } else if (wp != SIZE_MINIMIZED) {
        computeAndApplyLayout();
      }
      return 0;
    case WM_DPICHANGED: {
      dpi = HIWORD(wp);
      applyFonts();
      loadTrayIcons();
      currentTrayTip.clear();
      updateTrayState();
      auto* rect = reinterpret_cast<RECT*>(lp);
      SetWindowPos(window, nullptr, rect->left, rect->top, rect->right - rect->left,
                   rect->bottom - rect->top, SWP_NOZORDER | SWP_NOACTIVATE);
      return 0;
    }
    case trayCallback:
      if (lp == WM_LBUTTONDBLCLK) {
        restore();
      } else if (lp == WM_RBUTTONUP) {
        trayMenu();
      }
      return 0;
    case WM_CLOSE:
      if (!closing) {
        if (readSettings(false) && !vcam::saveLauncherConfig(configPath, cfg)) {
          notify(ui::formatW(tr().errSaveSettingsFmt, configPath.wstring()));
        }
        closing = true;
        EnableWindow(window, FALSE);
        stop();
      }
      return 0;
    case WM_DESTROY:
      KillTimer(window, 1);
      if (iconAdded) {
        Shell_NotifyIconW(NIM_DELETE, &icon);
      }
      destroyTrayIcons();
      destroyResources();
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(window, msg, wp, lp);
}

LRESULT CALLBACK windowProc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
  auto* app = reinterpret_cast<Launcher*>(GetWindowLongPtrW(window, GWLP_USERDATA));
  if (msg == WM_NCCREATE) {
    app = static_cast<Launcher*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
    app->window = window;
    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
  }
  return app ? app->message(msg, wp, lp) : DefWindowProcW(window, msg, wp, lp);
}

class GdiplusSession {
public:
  GdiplusSession() {
    Gdiplus::GdiplusStartupInput input;
    ok_ = (Gdiplus::GdiplusStartup(&token_, &input, nullptr) == Gdiplus::Ok);
  }
  ~GdiplusSession() {
    if (ok_) {
      Gdiplus::GdiplusShutdown(token_);
    }
  }
  GdiplusSession(const GdiplusSession&) = delete;
  GdiplusSession& operator=(const GdiplusSession&) = delete;

private:
  ULONG_PTR token_{};
  bool ok_{false};
};

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
  if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
    SetProcessDPIAware();
  }
  ui::enableDarkAppChrome();
  GdiplusSession gdiplus;

  INITCOMMONCONTROLSEX common{sizeof(common), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES};
  InitCommonControlsEx(&common);

  WNDCLASSEXW wc{sizeof(wc)};
  wc.hInstance = instance;
  wc.lpszClassName = L"UnrealVCamLauncher";
  wc.lpfnWndProc = windowProc;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_VCAM_APP));
  wc.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_VCAM_APP), IMAGE_ICON,
                                             GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
  wc.hbrBackground = nullptr;
  if (!RegisterClassExW(&wc)) {
    return 1;
  }

  Launcher app;
  const int dpi = static_cast<int>(GetDpiForSystem());
  HWND hwnd = CreateWindowExW(
      WS_EX_CONTROLPARENT, wc.lpszClassName, app.initialWindowTitle(),
      WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
      MulDiv(920, dpi, 96), MulDiv(720, dpi, 96), nullptr, nullptr, instance, &app);
  if (!hwnd) {
    return 1;
  }
  ShowWindow(hwnd, show);
  MSG msg{};
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    if (!IsDialogMessageW(hwnd, &msg)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }
  return static_cast<int>(msg.wParam);
}
