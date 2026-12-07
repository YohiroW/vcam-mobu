#include "vcam/hud_prefs.hpp"

#include <nlohmann/json.hpp>
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <fstream>

namespace vcam {
namespace fs = std::filesystem;

double clampHudUiScale(double scale) {
  if (!std::isfinite(scale)) {
    return 1.0;
  }
  return std::round(std::clamp(scale, 0.75, 1.50) * 100) / 100;
}

bool isValidHudLanguage(std::string_view language) {
  return language == "auto" || language == "en" || language == "zh-CN";
}

std::string normalizeHudLanguage(std::string_view language) {
  return isValidHudLanguage(language) ? std::string(language) : "auto";
}

std::string detectSystemLanguage() {
  const LANGID langId = GetUserDefaultUILanguage();
  return PRIMARYLANGID(langId) == LANG_CHINESE ? "zh-CN" : "en";
}

std::string resolveHudLanguage(std::string_view language) {
  if (language == "en" || language == "zh-CN") {
    return std::string(language);
  }
  return detectSystemLanguage();
}

fs::path defaultHudPrefsPath() {
  wchar_t* value = nullptr;
  _wdupenv_s(&value, nullptr, L"LOCALAPPDATA");
  fs::path localAppData = value ? value : L"";
  std::free(value);
  if (!localAppData.empty()) {
    return localAppData / L"UnrealVCam" / L"hud_prefs.json";
  }
  wchar_t executable[32768]{};
  const auto length = GetModuleFileNameW(nullptr, executable, static_cast<DWORD>(std::size(executable)));
  return fs::path(std::wstring_view(executable, length)).parent_path() / L"hud_prefs.json";
}

HudPrefs loadHudPrefs(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    return {};
  }
  const auto json = nlohmann::json::parse(file, nullptr, false);
  if (!json.contains("version") || json["version"] != 1 ||
      !json.contains("uiScale") || !json["uiScale"].is_number()) {
    return {};
  }
  const double scale = json["uiScale"];
  if (!std::isfinite(scale) || scale < 0.75 || scale > 1.50) {
    return {};
  }
  HudPrefs prefs{clampHudUiScale(scale), "auto"};
  if (const auto it = json.find("language"); it != json.end() && it->is_string()) {
    prefs.language = normalizeHudLanguage(it->get_ref<const std::string&>());
  }
  return prefs;
}

bool saveHudPrefs(const fs::path& path, const HudPrefs& prefs) {
  std::error_code error;
  if (!path.parent_path().empty()) {
    fs::create_directories(path.parent_path(), error);
    if (error) {
      return false;
    }
  }

  // Each writer owns a sibling file, including concurrent gateway processes.
  static std::atomic_uint64_t sequence{};
  auto temp = path;
  temp += L"." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(++sequence) + L".tmp";
  std::ofstream file(temp, std::ios::binary | std::ios::trunc);
  if (!file) {
    return false;
  }
  file << nlohmann::json{{"version", 1},
                         {"uiScale", clampHudUiScale(prefs.uiScale)},
                         {"language", normalizeHudLanguage(prefs.language)}}
              .dump()
       << '\n';
  file.close();
  if (file && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    return true;
  }
  fs::remove(temp, error);
  return false;
}

} // namespace vcam
