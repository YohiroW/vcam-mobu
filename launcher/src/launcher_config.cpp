#include "vcam/launcher_config.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <format>
#include <fstream>

namespace vcam {
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {
Json configJson(const LauncherConfig& c) {
  return {{"wsPort", c.wsPort}, {"friendlyName", c.friendlyName}, {"encoder", c.encoder},
          {"source", c.source}, {"fps", c.fps}, {"bitrateMbps", c.bitrateMbps}, {"enableHud", c.enableHud},
          {"hudScale", c.hudScale}, {"controlPolicy", c.controlPolicy}, {"qualityPolicy", c.qualityPolicy},
          {"maxClients", c.maxClients}, {"autoRestartOnCrash", c.autoRestartOnCrash},
          {"minimizeToTray", c.minimizeToTray}, {"mobuVersion", c.mobuVersion},
          {"mobuInstallMode", c.mobuInstallMode}, {"language", c.language}};
}

LauncherConfig readConfig(const Json& json) {
  LauncherConfig cfg;
  if (!json.is_object()) {
    return cfg;
  }
  auto number = [&](const char* key, auto& field, int low, int high) {
    auto it = json.find(key);
    if (it != json.end() && it->is_number_integer()) {
      const double bounded = std::clamp(it->get<double>(), double(low), double(high));
      field = static_cast<std::remove_reference_t<decltype(field)>>(bounded);
    }
  };
  auto flag = [&](const char* key, bool& field) {
    auto it = json.find(key);
    if (it != json.end() && it->is_boolean()) {
      field = it->get<bool>();
    }
  };
  auto choice = [&](const char* key, std::string& field, std::initializer_list<std::string_view> choices) {
    auto it = json.find(key);
    if (it != json.end() && it->is_string()) {
      const auto& value = it->get_ref<const std::string&>();
      if (std::ranges::find(choices, value) != choices.end()) {
        field = value;
      }
    }
  };
  number("wsPort", cfg.wsPort, 0, 65535);
  number("fps", cfg.fps, 1, 240);
  number("bitrateMbps", cfg.bitrateMbps, 1, 100);
  number("maxClients", cfg.maxClients, 0, 64);
  auto name = json.find("friendlyName");
  if (name != json.end() && name->is_string() && validFriendlyName(name->get_ref<const std::string&>())) {
    cfg.friendlyName = name->get<std::string>();
  }
  auto scale = json.find("hudScale");
  if (scale != json.end() && scale->is_number() && std::isfinite(scale->get<double>())) {
    cfg.hudScale = std::round(std::clamp(scale->get<double>(), 0.75, 1.5) * 100) / 100;
  }
  choice("encoder", cfg.encoder, {"auto", "nvenc", "amf", "qsv", "sw"});
  choice("source", cfg.source, {"auto", "mobu", "pattern"});
  choice("controlPolicy", cfg.controlPolicy, {"queue", "lock", "first-only"});
  choice("qualityPolicy", cfg.qualityPolicy, {"operator", "first"});
  choice("mobuVersion", cfg.mobuVersion, {"2024", "2025", "2026", "All"});
  choice("mobuInstallMode", cfg.mobuInstallMode, {"UserEnv", "System"});
  choice("language", cfg.language, {"auto", "en", "zh-CN"});
  flag("enableHud", cfg.enableHud);
  flag("autoRestartOnCrash", cfg.autoRestartOnCrash);
  flag("minimizeToTray", cfg.minimizeToTray);
  return cfg;
}

template<class T> bool consumeNumber(std::string_view& text, T& value) {
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc{}) {
    return false;
  }
  text.remove_prefix(static_cast<size_t>(end - text.data()));
  return true;
}

bool consume(std::string_view& text, std::string_view prefix) {
  if (!text.starts_with(prefix)) {
    return false;
  }
  text.remove_prefix(prefix.size());
  return true;
}

void parsePlayerEvent(std::string_view line, GatewayLiveStatus& status) {
  uint64_t id{};
  if (consume(line, "[WS] Player ") && consumeNumber(line, id)) {
    if (line.starts_with(" connected from ")) {
      status.connectedPlayers.insert(id);
    } else if (line == " disconnected" || line == " unsubscribed" || line.starts_with(" error:")) {
      status.connectedPlayers.erase(id);
      if (status.operatorId == id) {
        status.operatorId.reset();
      }
    }
  } else if ((consume(line, "[Control] Player ") || consume(line, "[Control] Promoted queued player ")) &&
             consumeNumber(line, id)) {
    if (line == " -> VCamGrantTransformControl(true)") {
      status.operatorId = id;
    } else if (line == " -> VCamGrantTransformControl(false)" && status.operatorId == id) {
      status.operatorId.reset();
    }
  }
  status.clients = static_cast<uint32_t>(status.connectedPlayers.size());
  status.hasOperator = status.operatorId.has_value();
  status.viewers = status.clients - (status.clients && status.hasOperator ? 1u : 0u);
}
} // namespace

bool validFriendlyName(std::string_view name) {
  return !name.empty() && std::ranges::all_of(name, [](unsigned char c) { return c >= 32 && c < 127; });
}

bool validLanguagePreference(std::string_view lang) {
  return lang == "auto" || lang == "en" || lang == "zh-CN";
}

std::string detectSystemLanguage() {
  const LANGID langId = GetUserDefaultUILanguage();
  return PRIMARYLANGID(langId) == LANG_CHINESE ? "zh-CN" : "en";
}

std::string resolveLanguage(std::string_view pref) {
  if (pref == "en" || pref == "zh-CN") {
    return std::string(pref);
  }
  return detectSystemLanguage();
}

fs::path launcherDirectory() {
  wchar_t exe[32768]{};
  GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
  return fs::path(exe).parent_path();
}

fs::path defaultLauncherConfigPath() {
  wchar_t* value = nullptr;
  _wdupenv_s(&value, nullptr, L"LOCALAPPDATA");
  fs::path dir = value ? value : L"";
  std::free(value);
  return (dir.empty() ? launcherDirectory() : dir / L"UnrealVCam") / L"launcher_config.json";
}

LauncherConfig loadLauncherConfig(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    return {};
  }
  return readConfig(Json::parse(file, nullptr, false));
}

bool saveLauncherConfig(const fs::path& path, const LauncherConfig& c) {
  const auto validated = readConfig(configJson(c));
  std::error_code error;
  if (!path.parent_path().empty()) {
    fs::create_directories(path.parent_path(), error);
    if (error) {
      return false;
    }
  }
  static std::atomic_uint64_t sequence{};
  auto temp = path;
  temp += std::format(L".{}.{}.tmp", GetCurrentProcessId(), ++sequence);
  std::ofstream file(temp, std::ios::binary);
  if (!file) {
    return false;
  }
  file << configJson(validated).dump(2) << '\n';
  file.close();
  if (file && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    return true;
  }
  fs::remove(temp, error);
  return false;
}

std::wstring wideFromUtf8(std::string_view text) {
  const int size = static_cast<int>(text.size());
  const int count = MultiByteToWideChar(CP_UTF8, 0, text.data(), size, nullptr, 0);
  std::wstring result(count, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), size, result.data(), count);
  return result;
}

std::wstring quoteWindowsArgument(std::wstring_view value) {
  if (!value.empty() && value.find_first_of(L" \t\n\v\"") == value.npos) {
    return std::wstring(value);
  }
  std::wstring result = L"\"";
  size_t slashes = 0;
  for (wchar_t ch : value) {
    if (ch == L'\\') {
      ++slashes;
      continue;
    }
    result.append(ch == L'"' ? slashes * 2 + 1 : slashes, L'\\');
    result += ch;
    slashes = 0;
  }
  result.append(slashes * 2, L'\\');
  return result + L'"';
}

std::wstring buildGatewayCommandLine(const fs::path& gatewayExe, const LauncherConfig& cfg,
                                     std::string_view stopEventName) {
  auto argument = [](std::string_view text) {
    return quoteWindowsArgument(wideFromUtf8(text));
  };
  std::wstring cmd = quoteWindowsArgument(gatewayExe.native());
  const auto name = argument(cfg.friendlyName);
  cmd += std::format(L" --port {} --name {} --streamer {} --encoder {} --source {} --fps {} --bitrate {}",
                     cfg.wsPort, name, name, argument(cfg.encoder), argument(cfg.source), cfg.fps, cfg.bitrateMbps * 1000000u);
  cmd += cfg.enableHud
             ? std::format(L" --hud-scale {:.2f} --hud-lang {}", cfg.hudScale, argument(cfg.language))
             : L" --no-hud";
  cmd += std::format(L" --control-policy {} --quality-policy {} --max-clients {}",
                     argument(cfg.controlPolicy), argument(cfg.qualityPolicy), cfg.maxClients);
  if (!stopEventName.empty()) {
    cmd += L" --stop-event " + argument(stopEventName);
  }
  return cmd;
}

std::vector<std::string> enumerateLanIpv4Addresses() {
  std::vector<std::string> result;
  ULONG bytes = 15000;
  std::vector<unsigned char> storage;
  ULONG rc = ERROR_BUFFER_OVERFLOW;
  for (int attempt = 0; rc == ERROR_BUFFER_OVERFLOW && attempt < 3; ++attempt) {
    storage.resize(bytes);
    rc = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                              nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(storage.data()), &bytes);
  }
  if (rc != NO_ERROR) {
    return result;
  }
  for (auto* adapter = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(storage.data()); adapter; adapter = adapter->Next) {
    if (adapter->OperStatus != IfOperStatusUp || adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
      continue;
    }
    for (auto* addr = adapter->FirstUnicastAddress; addr; addr = addr->Next) {
      auto* socket = addr->Address.lpSockaddr;
      if (!socket || socket->sa_family != AF_INET) {
        continue;
      }
      const auto& ip = reinterpret_cast<sockaddr_in*>(socket)->sin_addr;
      const auto& octets = ip.S_un.S_un_b;
      if (octets.s_b1 == 127 || (octets.s_b1 == 169 && octets.s_b2 == 254)) {
        continue;
      }
      char buffer[INET_ADDRSTRLEN]{};
      if (InetNtopA(AF_INET, &ip, buffer, sizeof(buffer)) && std::ranges::find(result, buffer) == result.end()) {
        result.emplace_back(buffer);
      }
    }
  }
  return result;
}

void parseGatewayLogLine(std::string_view line, GatewayLiveStatus& status) {
  if (line.ends_with('\r')) {
    line.remove_suffix(1);
  }
  if (consume(line, "[Encoder] Active MFT: ")) {
    if (consume(line, "'")) {
      line = line.substr(0, line.rfind("' ("));
    }
    status.activeEncoder = line;
  } else if (line.starts_with("[Gateway] Ready!")) {
    const auto pos = line.rfind("WS Port=");
    if (pos != line.npos) {
      auto port = line.substr(pos + 8);
      status.running = consumeNumber(port, status.boundPort);
    }
  } else if (line == "[Gateway] Shutting down...") {
    status = {};
  } else if (line == "[IPC] DCC connected") {
    status.dccConnected = true;
  } else if (line == "[IPC] DCC disconnected") {
    status.dccConnected = false;
    status.captureInfo.clear();
  } else if (consume(line, "[Mobu] ")) {
    status.captureInfo = line;
  } else if (consume(line, "[Session] Clients=")) {
    uint32_t clients{}, viewers{};
    if (consumeNumber(line, clients) && consume(line, " Viewers=") && consumeNumber(line, viewers) &&
        consume(line, " Operator=") && (line == "true" || line == "false")) {
      status.clients = clients;
      status.viewers = viewers;
      status.hasOperator = line == "true";
      status.receivedSessionSummary = true;
    }
  } else if (!status.receivedSessionSummary && (line.starts_with("[WS]") || line.starts_with("[Control]"))) {
    parsePlayerEvent(line, status);
  }
}
} // namespace vcam
