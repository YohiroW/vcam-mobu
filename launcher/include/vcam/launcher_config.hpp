#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace vcam {
struct LauncherConfig {
  uint16_t wsPort{8080};
  std::string friendlyName{"MobuVCam"};
  std::string encoder{"auto"};
  std::string source{"auto"};
  uint32_t fps{60};
  uint32_t bitrateMbps{10};
  bool enableHud{true};
  double hudScale{1.0};
  std::string controlPolicy{"queue"};
  std::string qualityPolicy{"operator"};
  uint32_t maxClients{8};
  bool autoRestartOnCrash{true};
  bool minimizeToTray{true};
  std::string mobuVersion{"2026"};
  std::string mobuInstallMode{"UserEnv"};
  std::string language{"auto"};
  bool operator==(const LauncherConfig&) const = default;
};

std::filesystem::path launcherDirectory();
std::filesystem::path defaultLauncherConfigPath();
LauncherConfig loadLauncherConfig(const std::filesystem::path& path);
bool saveLauncherConfig(const std::filesystem::path& path, const LauncherConfig& cfg);
bool validFriendlyName(std::string_view name);
bool validLanguagePreference(std::string_view lang);
std::string detectSystemLanguage();
std::string resolveLanguage(std::string_view pref);
std::wstring wideFromUtf8(std::string_view text);
std::wstring quoteWindowsArgument(std::wstring_view value);
std::wstring buildGatewayCommandLine(const std::filesystem::path& gatewayExe, const LauncherConfig& cfg,
                                     std::string_view stopEventName = {});
std::vector<std::string> enumerateLanIpv4Addresses();

struct GatewayLiveStatus {
  bool running{};
  std::string activeEncoder;
  bool dccConnected{};
  std::string captureInfo;
  uint32_t clients{};
  uint32_t viewers{};
  bool hasOperator{};
  uint16_t boundPort{};

  // Older gateways only emit per-player events. Current gateways report exact totals.
  bool receivedSessionSummary{};
  std::set<uint64_t> connectedPlayers;
  std::optional<uint64_t> operatorId;
};
void parseGatewayLogLine(std::string_view line, GatewayLiveStatus& status);
} // namespace vcam
