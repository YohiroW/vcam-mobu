#pragma once

#include <filesystem>

namespace vcam {

struct HudPrefs {
  double uiScale{1.0};
};

double clampHudUiScale(double scale);
std::filesystem::path defaultHudPrefsPath();
HudPrefs loadHudPrefs(const std::filesystem::path& path);
bool saveHudPrefs(const std::filesystem::path& path, const HudPrefs& prefs);

} // namespace vcam
