#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace vcam {

struct HudPrefs {
  double uiScale{1.0};
  std::string language{"auto"};
};

double clampHudUiScale(double scale);
bool isValidHudLanguage(std::string_view language);
std::string normalizeHudLanguage(std::string_view language);
std::string detectSystemLanguage();
std::string resolveHudLanguage(std::string_view language);
std::filesystem::path defaultHudPrefsPath();
HudPrefs loadHudPrefs(const std::filesystem::path& path);
bool saveHudPrefs(const std::filesystem::path& path, const HudPrefs& prefs);

} // namespace vcam
