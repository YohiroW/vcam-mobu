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
#include <thread>
#include <utility>

namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

enum Id {
  State = 100, Network, Copy, Telemetry, Capture, Settings, Port, Name, Encoder, Source, Fps, Bitrate,
  Control, Quality, Clients, Scale, Hud, Restart, Tray, Start, Stop, Setup, Version, Mode, Install,
  Uninstall, Firewall, Folder, LogTitle, Log, Show, Exit
};
constexpr int labelOffset = 1000;
constexpr UINT trayCallback = WM_APP + 1;

using vcam::wideFromUtf8;

std::wstring windowText(HWND control) {
  std::wstring s(static_cast<size_t>(GetWindowTextLengthW(control)) + 1, L'\0');
  const int count = GetWindowTextW(control, s.data(), static_cast<int>(s.size()));
  s.resize(count);
  return s;
}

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

private:
  const fs::path dir = vcam::launcherDirectory();
  const fs::path configPath = vcam::defaultLauncherConfigPath();
  const fs::path logDir = configPath.parent_path() / L"logs";
  vcam::LauncherConfig cfg = vcam::loadLauncherConfig(configPath);
  vcam::GatewayLiveStatus status;
  UINT dpi{96};
  HFONT body{}, heading{}, mono{};
  NOTIFYICONDATAW icon{};
  UINT taskbarCreated{RegisterWindowMessageW(L"TaskbarCreated")};
  bool iconAdded{}, closing{}, stopping{};
  unsigned restartAttempt{};
  Clock::time_point retryAt{}, deadline{}, started{}, nextNetworkRefresh{};
  Handle process, stopEvent, job;
  std::thread reader;
  std::mutex linesMutex;
  std::string pending;
  std::vector<std::string> addresses;
  uint16_t displayedPort{};

  HWND item(int id) const { return GetDlgItem(window, id); }
  int px(int logical) const { return MulDiv(logical, static_cast<int>(dpi), 96); }
  bool checked(int id) const { return IsDlgButtonChecked(window, id) == BST_CHECKED; }
  std::wstring text(int id) const { return windowText(item(id)); }
  void set(int id, const std::wstring& value) const { SetDlgItemTextW(window, id, value.c_str()); }
  void add(int id, const wchar_t* type, const wchar_t* title, DWORD style = 0, DWORD ex = 0);
  void field(int id, const wchar_t* title, const std::wstring& value,
             std::initializer_list<const wchar_t*> options = {});
  void create();
  void fonts();
  void layout();
  void render();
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
  void copyAddress();
};

void Launcher::add(int id, const wchar_t* type, const wchar_t* title, DWORD style, DWORD ex) {
  CreateWindowExW(ex, type, title, WS_CHILD | WS_VISIBLE | style, 0, 0, 1, 1, window,
                  reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
}

void Launcher::field(int id, const wchar_t* title, const std::wstring& value,
                     std::initializer_list<const wchar_t*> options) {
  add(id + labelOffset, L"STATIC", title);
  if (options.size() == 0) {
    add(id, L"EDIT", value.c_str(), WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE);
    return;
  }
  add(id, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL);
  for (auto* option : options) {
    SendDlgItemMessageW(window, id, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(option));
  }
  SendDlgItemMessageW(window, id, CB_SELECTSTRING, WPARAM(-1), reinterpret_cast<LPARAM>(value.c_str()));
}

void Launcher::create() {
  dpi = GetDpiForWindow(window);
  add(State, L"STATIC", L"Gateway stopped");
  add(Network, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL);
  add(Copy, L"BUTTON", L"Copy IP:Port", WS_TABSTOP);
  add(Telemetry, L"STATIC", L"");
  add(Capture, L"STATIC", L"", SS_ENDELLIPSIS);
  add(Settings, L"STATIC", L"Gateway settings");
  field(Port, L"WS port", std::to_wstring(cfg.wsPort));
  field(Name, L"Friendly name", wideFromUtf8(cfg.friendlyName));
  field(Encoder, L"Encoder", wideFromUtf8(cfg.encoder), {L"auto", L"nvenc", L"amf", L"qsv", L"sw"});
  field(Source, L"Video source", wideFromUtf8(cfg.source), {L"auto", L"mobu", L"pattern"});
  field(Fps, L"Frame rate (fps)", std::to_wstring(cfg.fps));
  field(Bitrate, L"Bitrate (Mbps)", std::to_wstring(cfg.bitrateMbps));
  field(Control, L"Control policy", wideFromUtf8(cfg.controlPolicy), {L"queue", L"lock", L"first-only"});
  field(Quality, L"Quality policy", wideFromUtf8(cfg.qualityPolicy), {L"operator", L"first"});
  field(Clients, L"Max clients (0 = unlimited)", std::to_wstring(cfg.maxClients));
  field(Scale, L"HUD scale", std::format(L"{:.2f}", cfg.hudScale));
  for (auto [id, title] : {std::pair{Hud, L"Enable HUD"}, {Restart, L"Auto-restart on crash"}, {Tray, L"Minimize to tray"}}) {
    add(id, L"BUTTON", title, BS_AUTOCHECKBOX | WS_TABSTOP);
  }
  CheckDlgButton(window, Hud, cfg.enableHud ? BST_CHECKED : BST_UNCHECKED);
  CheckDlgButton(window, Restart, cfg.autoRestartOnCrash ? BST_CHECKED : BST_UNCHECKED);
  CheckDlgButton(window, Tray, cfg.minimizeToTray ? BST_CHECKED : BST_UNCHECKED);
  add(Start, L"BUTTON", L"Start Gateway", WS_TABSTOP | BS_DEFPUSHBUTTON);
  add(Stop, L"BUTTON", L"Stop Gateway", WS_TABSTOP);
  add(Setup, L"STATIC", L"Setup tools");
  field(Version, L"MotionBuilder version", wideFromUtf8(cfg.mobuVersion), {L"2024", L"2026", L"All"});
  field(Mode, L"Install mode", cfg.mobuInstallMode == "System" ? L"System" : L"UserEnv (No Admin)",
        {L"UserEnv (No Admin)", L"System"});
  add(Install, L"BUTTON", L"Install MoBu Plugin", WS_TABSTOP);
  add(Uninstall, L"BUTTON", L"Uninstall MoBu Plugin", WS_TABSTOP);
  add(Firewall, L"BUTTON", L"Configure Windows Firewall", WS_TABSTOP);
  add(Folder, L"BUTTON", L"Open Log Folder", WS_TABSTOP);
  add(LogTitle, L"STATIC", L"Gateway log");
  add(Log, L"EDIT", L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL |
      WS_VSCROLL | WS_HSCROLL | WS_TABSTOP, WS_EX_CLIENTEDGE);
  SendDlgItemMessageW(window, Log, EM_SETLIMITTEXT, 256 * 1024, 0);
  fonts();
  icon.cbSize = sizeof(icon);
  icon.hWnd = window;
  icon.uID = 1;
  icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
  icon.uCallbackMessage = trayCallback;
  icon.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
  wcscpy_s(icon.szTip, L"Unreal VCam Launcher");
  iconAdded = Shell_NotifyIconW(NIM_ADD, &icon) != FALSE;
  refreshNetwork();
  render();
  SetTimer(window, 1, 150, nullptr);
}

void Launcher::fonts() {
  auto make = [&](const wchar_t* family, int size, int weight) {
    return CreateFontW(-px(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, family);
  };
  HFONT old[] = {body, heading, mono};
  body = make(L"Segoe UI", 14, FW_NORMAL);
  heading = make(L"Segoe UI", 18, FW_SEMIBOLD);
  mono = make(L"Consolas", 14, FW_NORMAL);
  for (HWND child = GetWindow(window, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
    int id = GetDlgCtrlID(child);
    HFONT font = body;
    if (id == State || id == Settings || id == Setup || id == LogTitle) {
      font = heading;
    } else if (id == Log) {
      font = mono;
    }
    SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
  }
  for (auto font : old) {
    DeleteObject(font);
  }
}

void Launcher::layout() {
  RECT rect{};
  GetClientRect(window, &rect);
  const int width = MulDiv(rect.right, 96, static_cast<int>(dpi));
  const int height = MulDiv(rect.bottom, 96, static_cast<int>(dpi));
  const int gap = 10, margin = 16, col = (width - 2 * margin - 3 * gap) / 4;
  auto x = [&](int n) { return margin + n * (col + gap); };
  auto place = [&](int id, int left, int top, int w, int h) {
    MoveWindow(item(id), px(left), px(top), px(w), px(h), TRUE);
  };
  auto cell = [&](int id, int column, int y, bool combo) {
    place(id + labelOffset, x(column), y, col, 19);
    place(id, x(column), y + 20, col, combo ? 175 : 25);
  };
  place(State, margin, 14, 2 * col, 26);
  place(Network, x(2), 14, col, 180);
  place(Copy, x(3), 12, col, 28);
  place(Telemetry, margin, 45, width - 2 * margin, 20);
  place(Capture, margin, 68, width - 2 * margin, 20);
  place(Settings, margin, 96, col * 2, 26);
  place(Start, x(2), 92, col, 30);
  place(Stop, x(3), 92, col, 30);
  cell(Port, 0, 134, false);    cell(Name, 1, 134, false);
  cell(Encoder, 2, 134, true);  cell(Source, 3, 134, true);
  cell(Fps, 0, 188, false);     cell(Bitrate, 1, 188, false);
  cell(Control, 2, 188, true);  cell(Quality, 3, 188, true);
  cell(Clients, 0, 242, false); cell(Scale, 1, 242, false);
  place(Hud, x(2), 262, col, 25);
  place(Restart, x(3), 239, col, 25);
  place(Tray, x(3), 264, col, 25);
  place(Setup, margin, 309, col * 2, 26);
  cell(Version, 0, 344, true); cell(Mode, 1, 344, true);
  place(Install, x(2), 361, col, 29);
  place(Uninstall, x(3), 361, col, 29);
  place(Firewall, x(0), 400, 2 * col + gap, 29);
  place(Folder, x(2), 400, 2 * col + gap, 29);
  place(LogTitle, margin, 446, width - 2 * margin, 26);
  place(Log, margin, 476, width - 2 * margin, std::max(35, height - 476 - margin));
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
    SendMessageW(item(Network), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"No LAN address"));
  }
  auto index = SendMessageW(item(Network), CB_FINDSTRINGEXACT, WPARAM(-1), reinterpret_cast<LPARAM>(previous.c_str()));
  SendMessageW(item(Network), CB_SETCURSEL, index == CB_ERR ? 0 : index, 0);
  EnableWindow(item(Copy), !addresses.empty() && port != 0);
}

void Launcher::render() {
  const bool retry = retryAt != Clock::time_point{};
  const wchar_t* state = L"Stopped";
  if (stopping) {
    state = L"Stopping";
  } else if (retry) {
    state = L"Restarting";
  } else if (process) {
    state = status.running ? L"Running" : L"Starting";
  }
  set(State, std::wstring(L"Gateway  ·  ") + state);
  set(Telemetry, std::format(L"Encoder: {}     DCC: {}     Clients: {}     Viewers: {}     Operator: {}",
      status.activeEncoder.empty() ? L"—" : wideFromUtf8(status.activeEncoder),
      status.dccConnected ? L"connected" : L"offline", status.clients, status.viewers, status.hasOperator ? L"yes" : L"no"));
  set(Capture, status.captureInfo.empty() ? L"" : L"Capture: " + wideFromUtf8(status.captureInfo));
  EnableWindow(item(Start), !process && !retry);
  EnableWindow(item(Stop), (process || retry) && !stopping);
  for (int id : {Port, Name, Encoder, Source, Fps, Bitrate, Control, Quality, Clients, Hud}) {
    EnableWindow(item(id), !process && !retry);
  }
  EnableWindow(item(Scale), !process && !retry && checked(Hud));
}

void Launcher::notify(const std::wstring& value) const {
  MessageBoxW(window, value.c_str(), L"Unreal VCam Launcher", MB_OK | MB_ICONWARNING);
}

void Launcher::append(const std::wstring& line) {
  auto edit = item(Log);
  int length = GetWindowTextLengthW(edit);
  if (length + line.size() > 220000) {
    SendMessageW(edit, EM_SETSEL, 0, std::min(length, 110000));
    SendMessageW(edit, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(L""));
  }
  SendMessageW(edit, EM_SETSEL, WPARAM(-1), -1);
  SendMessageW(edit, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(line.c_str()));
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
  render();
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
      notify(message);
      SetFocus(item(id));
    }
    return false;
  };
  auto number = [&](int id, auto& dst, double min, double max, const wchar_t* message) {
    using T = std::remove_reference_t<decltype(dst)>;
    const auto str = ascii(id);
    T value{};
    const auto [end, error] = std::from_chars(str.data(), str.data() + str.size(), value);
    if (error != std::errc{} || end != str.data() + str.size() || !std::isfinite(double(value)) ||
        value < min || value > max) {
      return invalid(id, message);
    }
    dst = value;
    return true;
  };
  next.friendlyName = ascii(Name);
  next.enableHud = checked(Hud);
  if (!vcam::validFriendlyName(next.friendlyName)) {
    return invalid(Name, L"Enter a nonempty friendly name using printable ASCII characters.");
  }
  if (!number(Port, next.wsPort, 0, 65535, L"Enter a WS port from 0 to 65535 (0 selects an available port).") ||
      !number(Fps, next.fps, 1, 240, L"Enter a frame rate from 1 to 240.") ||
      !number(Bitrate, next.bitrateMbps, 1, 100, L"Enter a bitrate from 1 to 100 Mbps.") ||
      !number(Clients, next.maxClients, 0, 64, L"Enter a client limit from 0 to 64.") ||
      (next.enableHud && !number(Scale, next.hudScale, 0.75, 1.5, L"Enter a HUD scale from 0.75 to 1.50."))) {
    return false;
  }
  next.hudScale = std::round(next.hudScale * 100) / 100;
  next.encoder = ascii(Encoder);
  next.source = ascii(Source);
  next.controlPolicy = ascii(Control);
  next.qualityPolicy = ascii(Quality);
  next.autoRestartOnCrash = checked(Restart);
  next.minimizeToTray = checked(Tray);
  next.mobuVersion = ascii(Version);
  next.mobuInstallMode = text(Mode) == L"System" ? "System" : "UserEnv";
  cfg = next;
  return true;
}

bool Launcher::save() {
  if (!readSettings(true)) {
    return false;
  }
  if (!vcam::saveLauncherConfig(configPath, cfg)) {
    notify(L"Could not save settings to " + configPath.wstring());
    return false;
  }
  return true;
}

void Launcher::launch() {
  retryAt = {};
  const auto exe = dir / L"vcam_gateway.exe";
  const auto eventName = std::format("Local\\UnrealVCamStop-{}-{}", GetCurrentProcessId(), GetTickCount64());
  SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
  Handle output, input, pipeRead;
  HANDLE r{}, w{};
  auto fail = [&](const wchar_t* operation) {
    append(std::format(L"[Launcher] {} failed (Windows error {}).\r\n", operation, GetLastError()));
    job.reset();
    stopEvent.reset();
    render();
  };
  if (!CreatePipe(&r, &w, &inherit, 0)) {
    fail(L"Creating the output pipe");
    return;
  }
  pipeRead.reset(r);
  output.reset(w);
  if (!SetHandleInformation(r, HANDLE_FLAG_INHERIT, 0)) {
    fail(L"Securing the output pipe");
    return;
  }
  HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (nul == INVALID_HANDLE_VALUE) {
    fail(L"Opening standard input");
    return;
  }
  input.reset(nul);
  stopEvent.reset(CreateEventW(nullptr, TRUE, FALSE, wideFromUtf8(eventName).c_str()));
  if (!stopEvent) {
    fail(L"Creating the stop event");
    return;
  }
  // Closing the job also releases any descendants left by a crashed gateway.
  job.reset(CreateJobObjectW(nullptr, nullptr));
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  if (!job || !SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
    fail(L"Setting up the gateway job");
    return;
  }
  std::error_code ec;
  fs::create_directories(logDir, ec);
  std::ofstream file(logDir / L"gateway.log", std::ios::binary | std::ios::app);
  if (!file) {
    append(L"[Launcher] Could not open gateway.log for writing.\r\n");
  }
  STARTUPINFOW si{sizeof(si)};
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdInput = input.get();
  si.hStdOutput = si.hStdError = output.get();
  PROCESS_INFORMATION pi{};
  auto args = vcam::buildGatewayCommandLine(exe, cfg, eventName);
  if (!CreateProcessW(exe.c_str(), args.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED,
                      nullptr, dir.c_str(), &si, &pi)) {
    fail(L"Starting vcam_gateway.exe");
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
    fail(L"Starting the supervised process");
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
  render();
}

void Launcher::stop() {
  retryAt = {};
  if (process && !stopping) {
    stopping = true;
    deadline = Clock::now() + 5s;
    SetEvent(stopEvent.get());
  }
  render();
  if (closing && !process) {
    DestroyWindow(window);
  }
}

void Launcher::tick() {
  drain();
  const auto now = Clock::now();
  if (process && WaitForSingleObject(process.get(), 0) == WAIT_OBJECT_0) {
    DWORD code{};
    GetExitCodeProcess(process.get(), &code);
    job.reset();
    reader.join();
    drain();
    process.reset();
    stopEvent.reset();
    status = {};
    append(std::format(L"[Launcher] Gateway exited with code {}.\r\n", code));
    if (!stopping && checked(Restart) && !closing) {
      constexpr std::array delays{1s, 2s, 5s};
      if (now - started >= 30s) {
        restartAttempt = 0;
      }
      const auto delay = delays[restartAttempt];
      restartAttempt = std::min(restartAttempt + 1, 2u);
      retryAt = now + delay;
      append(std::format(L"[Launcher] Restarting in {} s.\r\n", delay.count()));
    }
    stopping = false;
    refreshNetwork();
    render();
    if (closing) {
      DestroyWindow(window);
      return;
    }
  } else if (stopping && now >= deadline) {
    append(L"[Launcher] Shutdown timed out. Terminating the gateway.\r\n");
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
  if (!save()) {
    return;
  }
  fs::path scripts = dir / L"scripts";
  if (!fs::is_directory(scripts)) {
    scripts = dir.parent_path().parent_path() / L"scripts";
  }
  auto script = scripts / (id == Firewall ? L"configure_firewall.ps1" : L"install_mobu_plugin.ps1");
  if (!fs::is_regular_file(script)) {
    notify(L"Setup script could not be found at " + script.wstring());
    return;
  }
  std::wstring args = L"-NoProfile -NoExit -ExecutionPolicy Bypass -File " + vcam::quoteWindowsArgument(script.native());
  if (id == Firewall) {
    auto port = status.boundPort ? status.boundPort : cfg.wsPort;
    if (!port) {
      notify(L"Start the gateway to assign a port or enter a fixed WS port.");
      return;
    }
    args += L" -GatewayPath " + vcam::quoteWindowsArgument((dir / L"vcam_gateway.exe").native());
    args += L" -WsPort " + std::to_wstring(port);
  } else {
    args += L" -MobuVersion " + wideFromUtf8(cfg.mobuVersion) + L" -Mode " + wideFromUtf8(cfg.mobuInstallMode);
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
    notify(L"Windows could not start the setup tool. Check the script path and elevation prompt.");
  }
}

void Launcher::copyAddress() {
  const auto value = text(Network);
  const size_t bytes = (value.size() + 1) * sizeof(wchar_t);
  auto data = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (!data) {
    return;
  }
  auto ptr = GlobalLock(data);
  if (ptr) {
    memcpy(ptr, value.c_str(), bytes);
    GlobalUnlock(data);
    if (OpenClipboard(window)) {
      if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, data)) {
        data = nullptr;
      }
      CloseClipboard();
    }
  }
  GlobalFree(data);
}

void Launcher::restore() {
  ShowWindow(window, SW_RESTORE);
  SetForegroundWindow(window);
}

void Launcher::trayMenu() {
  HMENU menu = CreatePopupMenu();
  AppendMenuW(menu, MF_STRING, Show, L"Show Launcher");
  if (process || retryAt != Clock::time_point{}) {
    AppendMenuW(menu, MF_STRING | (stopping ? MF_GRAYED : 0), Stop, L"Stop Gateway");
  } else {
    AppendMenuW(menu, MF_STRING, Start, L"Start Gateway");
  }
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, Exit, L"Exit");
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
  if (id == Start && !process && save()) {
    restartAttempt = 0;
    launch();
  } else if (id == Stop) {
    stop();
  } else if (id == Exit) {
    SendMessageW(window, WM_CLOSE, 0, 0);
  } else if (id == Copy) {
    copyAddress();
  } else if (id == Show) {
    restore();
  } else if (id == Install || id == Uninstall || id == Firewall) {
    setupTool(id);
  } else if (id == Folder) {
    std::error_code ec;
    fs::create_directories(logDir, ec);
    if (ec || reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open", logDir.c_str(), nullptr, nullptr, SW_SHOW)) <= 32) {
      notify(L"Could not open " + logDir.wstring());
    }
  } else if (id == Hud || id == Restart || id == Tray) {
    if (id == Restart && !checked(Restart)) {
      retryAt = {};
    }
    render();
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
    case WM_COMMAND:
      command(LOWORD(wp), HIWORD(wp));
      return 0;
    case WM_TIMER:
      tick();
      return 0;
    case WM_GETMINMAXINFO: {
      auto* info = reinterpret_cast<MINMAXINFO*>(lp);
      info->ptMinTrackSize = {px(748), px(580)};
      return 0;
    }
    case WM_SIZE:
      if (wp == SIZE_MINIMIZED && checked(Tray) && iconAdded) {
        ShowWindow(window, SW_HIDE);
      } else if (wp != SIZE_MINIMIZED) {
        layout();
      }
      return 0;
    case WM_DPICHANGED: {
      dpi = HIWORD(wp);
      fonts();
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
          notify(L"Could not save settings to " + configPath.wstring());
        }
        closing = true;
        EnableWindow(window, FALSE);
        stop();
      }
      return 0;
    case WM_DESTROY:
      KillTimer(window, 1);
      Shell_NotifyIconW(NIM_DELETE, &icon);
      DeleteObject(body);
      DeleteObject(heading);
      DeleteObject(mono);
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
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
  if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
    SetProcessDPIAware();
  }
  INITCOMMONCONTROLSEX common{sizeof(common), ICC_STANDARD_CLASSES};
  InitCommonControlsEx(&common);
  WNDCLASSW wc{};
  wc.hInstance = instance;
  wc.lpszClassName = L"UnrealVCamLauncher";
  wc.lpfnWndProc = windowProc;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
  wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
  if (!RegisterClassW(&wc)) {
    return 1;
  }
  Launcher app;
  const int dpi = static_cast<int>(GetDpiForSystem());
  auto hwnd = CreateWindowExW(WS_EX_CONTROLPARENT, wc.lpszClassName, L"Unreal VCam Launcher",
      WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, MulDiv(840, dpi, 96),
      MulDiv(700, dpi, 96), nullptr, nullptr, instance, &app);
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
