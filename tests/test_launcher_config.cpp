#include "vcam/launcher_config.hpp"

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace vcam;
namespace {
void require(bool ok, const char* message) {
  if (!ok) {
    throw std::runtime_error(message);
  }
}

void checkConfig(const fs::path& path) {
  const LauncherConfig defaults;
  require(defaults.wsPort == 8080 && defaults.friendlyName == "MobuVCam" && defaults.encoder == "auto" &&
          defaults.source == "auto" && defaults.fps == 60 && defaults.bitrateMbps == 10 && defaults.enableHud &&
          defaults.hudScale == 1.0 && defaults.controlPolicy == "queue" && defaults.qualityPolicy == "operator" &&
          defaults.maxClients == 8 && defaults.autoRestartOnCrash && defaults.minimizeToTray &&
          defaults.mobuVersion == "2026" && defaults.mobuInstallMode == "UserEnv" &&
          defaults.language == "auto", "launcher defaults");
  require(loadLauncherConfig(path) == defaults, "missing file");
  LauncherConfig custom{0, "Stage A", "nvenc", "mobu", 48, 42, false, 1.13, "lock", "first", 0,
                        false, false, "All", "System", "zh-CN"};
  require(saveLauncherConfig(path, defaults) && saveLauncherConfig(path, custom), "atomic create and replace");
  require(loadLauncherConfig(path) == custom, "all fields round trip");
  for (const auto* year : {"2024", "2025", "2026"}) {
    custom.mobuVersion = year;
    require(saveLauncherConfig(path, custom) && loadLauncherConfig(path).mobuVersion == year,
            "MotionBuilder version round trip");
  }
  std::ofstream(path) << R"({"mobuVersion":"2027","friendlyName":"Stage A"})";
  const auto migrated = loadLauncherConfig(path);
  require(migrated.mobuVersion == "2026" && migrated.friendlyName == "Stage A", "retired MotionBuilder version");
  std::ofstream(path) << R"({"wsPort":99999,"fps":-2,"bitrateMbps":103,"maxClients":18446744073709551615,
                            "hudScale":1.126,"source":3,"encoder":"other","enableHud":"yes","friendlyName":"🦊","language":"fr"})";
  auto clamped = loadLauncherConfig(path);
  require(clamped.wsPort == 65535 && clamped.fps == 1 && clamped.bitrateMbps == 100 && clamped.maxClients == 64 &&
          clamped.hudScale == 1.13 && clamped.source == "auto" && clamped.encoder == "auto" &&
          clamped.enableHud && clamped.friendlyName == "MobuVCam" && clamped.language == "auto",
          "field validation and rounding");
  std::ofstream(path) << R"({"hudScale":4,"fps":999,"bitrateMbps":-1,"maxClients":-1})";
  clamped = loadLauncherConfig(path);
  require(clamped.hudScale == 1.5 && clamped.fps == 240 && clamped.bitrateMbps == 1 && clamped.maxClients == 0,
          "opposite bounds");
  std::ofstream(path) << R"({"hudScale":0})";
  require(loadLauncherConfig(path).hudScale == 0.75, "minimum HUD scale");
  std::ofstream(path) << "{!";
  require(loadLauncherConfig(path) == defaults, "malformed file");
}

std::vector<std::wstring> arguments(const std::wstring& command) {
  int count{};
  auto argv = CommandLineToArgvW(command.c_str(), &count);
  require(argv != nullptr, "Windows command line parser");
  std::vector<std::wstring> values(argv, argv + count);
  LocalFree(argv);
  return values;
}

void checkCommand() {
  const fs::path exe = LR"(D:\Motion Tools\网关\vcam_gateway.exe)";
  LauncherConfig cfg{8100, "Camera \"A\"\\", "sw", "pattern", 30, 72, true, 0.85, "first-only",
                     "first", 4, true, false, "2024", "System", "zh-CN"};
  const auto cmd = buildGatewayCommandLine(exe, cfg, R"(Local\shutdown A)");
  const std::vector<std::wstring> expected{exe.native(), L"--port", L"8100", L"--name", L"Camera \"A\"\\",
      L"--streamer", L"Camera \"A\"\\", L"--encoder", L"sw", L"--source", L"pattern", L"--fps", L"30",
      L"--bitrate", L"72000000", L"--hud-scale", L"0.85", L"--hud-lang", L"zh-CN",
      L"--control-policy", L"first-only", L"--quality-policy",
      L"first", L"--max-clients", L"4", L"--stop-event", LR"(Local\shutdown A)"};
  require(arguments(cmd) == expected, "Windows argv including quotes and trailing backslashes");
  cfg.enableHud = false;
  auto flags = arguments(buildGatewayCommandLine(exe, cfg));
  require(std::ranges::count(flags, L"--no-hud") == 1 && std::ranges::count(flags, L"--hud-scale") == 0 &&
          std::ranges::count(flags, L"--hud-lang") == 0 && std::ranges::count(flags, L"--stop-event") == 0,
          "optional flags");
  require(validLanguagePreference("auto") && validLanguagePreference("en") && validLanguagePreference("zh-CN") &&
          !validLanguagePreference("fr"), "language preference validator");
  require(resolveLanguage("en") == "en" && resolveLanguage("zh-CN") == "zh-CN" &&
          resolveLanguage("auto") == detectSystemLanguage(), "language resolution");
}

void checkTelemetry() {
  GatewayLiveStatus s;
  parseGatewayLogLine("[Encoder] Active MFT: 'NVENC' (hw=true, async=true)", s);
  parseGatewayLogLine("[Gateway] Ready! Name='Stage', StreamerId='Stage', WS Port=54121\r", s);
  parseGatewayLogLine("[IPC] DCC connected", s);
  parseGatewayLogLine("[Mobu] camera='VCam' Live 1920x1080", s);
  require(s.running && s.boundPort == 54121 && s.activeEncoder == "NVENC" && s.dccConnected &&
          s.captureInfo == "camera='VCam' Live 1920x1080", "ready and live capture");
  parseGatewayLogLine("[WS] Player 6 connected from A", s);
  parseGatewayLogLine("[WS] Player 7 connected from B", s);
  parseGatewayLogLine("[Control] Player 6 -> VCamGrantTransformControl(true)", s);
  parseGatewayLogLine("[Control] Player 7 -> VCamGrantTransformControl(false)", s);
  require(s.clients == 2 && s.viewers == 1 && s.hasOperator, "viewer denied control");
  parseGatewayLogLine("[WS] Player 6 disconnected", s);
  require(s.clients == 1 && s.viewers == 1 && !s.hasOperator, "operator leaves");
  parseGatewayLogLine("[Control] Promoted queued player 7 -> VCamGrantTransformControl(true)", s);
  require(s.hasOperator && s.viewers == 0, "queued control grant");
  parseGatewayLogLine("[Session] Clients=3 Viewers=2 Operator=true", s);
  parseGatewayLogLine("[WS] Player 9 connected from C", s);
  require(s.clients == 3 && s.viewers == 2 && s.hasOperator, "authoritative session summary");
  parseGatewayLogLine("[IPC] DCC disconnected", s);
  require(!s.dccConnected && s.captureInfo.empty(), "disconnected capture");
  parseGatewayLogLine("[Gateway] Shutting down...", s);
  require(!s.running && !s.clients && !s.boundPort, "shutdown");
}
} // namespace

int main() {
  const auto dir = fs::temp_directory_path() / (L"vcam-launcher-tests-" + std::to_wstring(GetCurrentProcessId()));
  int result = 0;
  try {
    checkConfig(dir / L"launcher.json");
    checkCommand();
    checkTelemetry();
    for (const auto& ip : enumerateLanIpv4Addresses()) {
      require(!ip.starts_with("127.") && !ip.starts_with("169.254."), "invalid LAN address");
    }
    std::cout << "Verified launcher settings, Windows argv, gateway telemetry and LAN addresses.\n";
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    result = 1;
  }
  fs::remove_all(dir);
  return result;
}
