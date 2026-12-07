#pragma once

#include <array>
#include <format>
#include <string>
#include <string_view>

namespace vcam::ui {

enum class UiLang { En, ZhCn };

struct LauncherStrings {
  const wchar_t* windowTitle;
  const wchar_t* headerTitle;
  const wchar_t* headerSubtitle;
  const wchar_t* headerActivePortFmt;

  const wchar_t* statusStopped;
  const wchar_t* statusRunning;
  const wchar_t* statusStarting;
  const wchar_t* statusRestarting;
  const wchar_t* statusStopping;

  const wchar_t* trayStateStopped;
  const wchar_t* trayStateRunning;
  const wchar_t* trayStateStarting;
  const wchar_t* trayStateRestarting;
  const wchar_t* trayStateStopping;
  const wchar_t* trayTipFmt;
  const wchar_t* trayShow;
  const wchar_t* trayStop;
  const wchar_t* trayStart;
  const wchar_t* trayExit;

  const wchar_t* noLanAddress;
  const wchar_t* btnCopy;
  const wchar_t* btnCopied;
  const wchar_t* btnStartGateway;
  const wchar_t* btnStopGateway;
  const wchar_t* btnStopping;

  const wchar_t* cardEncoder;
  const wchar_t* encoderInit;
  const wchar_t* encoderStandby;
  const wchar_t* encoderSubFmt;

  const wchar_t* cardDcc;
  const wchar_t* dccConnected;
  const wchar_t* dccLinkedSub;
  const wchar_t* dccOffline;
  const wchar_t* dccWaiting;
  const wchar_t* dccStopped;
  const wchar_t* tipStopped;
  const wchar_t* tipConnected;
  const wchar_t* tipWaiting;

  const wchar_t* cardClients;
  const wchar_t* clientsValFmt;
  const wchar_t* clientsSubUnlimitedFmt;
  const wchar_t* clientsSubMaxFmt;

  const wchar_t* cardOperator;
  const wchar_t* operatorActive;
  const wchar_t* operatorNone;
  const wchar_t* operatorSubFmt;

  const wchar_t* tabSettings;
  const wchar_t* tabSetup;
  const wchar_t* hintLocked;
  const wchar_t* hintAutoSaved;
  const wchar_t* hintCloseMobu;

  const wchar_t* fieldFriendlyName;
  const wchar_t* fieldWsPort;
  const wchar_t* fieldSource;
  const wchar_t* fieldEncoder;
  const wchar_t* fieldFps;
  const wchar_t* fieldBitrate;
  const wchar_t* fieldControl;
  const wchar_t* fieldQuality;
  const wchar_t* fieldClients;
  const wchar_t* fieldScale;

  const wchar_t* toggleHud;
  const wchar_t* toggleRestart;
  const wchar_t* toggleTray;
  const wchar_t* labelLanguage;
  std::array<const wchar_t*, 3> langOptions;

  std::array<const wchar_t*, 3> sourceOptions;
  std::array<const wchar_t*, 5> encoderOptions;
  std::array<const wchar_t*, 5> encoderShort;
  std::array<const wchar_t*, 3> controlOptions;
  std::array<const wchar_t*, 3> controlShort;
  std::array<const wchar_t*, 2> qualityOptions;
  std::array<const wchar_t*, 2> qualityShort;

  const wchar_t* fieldMobuVersion;
  const wchar_t* fieldInstallMode;
  std::array<const wchar_t*, 3> versionOptions;
  std::array<const wchar_t*, 2> modeOptions;

  const wchar_t* setupPluginHeading;
  const wchar_t* setupPluginDesc;
  const wchar_t* setupFirewallHeading;
  const wchar_t* setupFirewallDesc;
  const wchar_t* setupTargetLabel;
  const wchar_t* setupPortActiveFmt;
  const wchar_t* setupPortDynamic;

  const wchar_t* btnInstall;
  const wchar_t* btnUninstall;
  const wchar_t* btnFirewall;
  const wchar_t* btnLogFolder;

  const wchar_t* logTitle;
  const wchar_t* btnAutoScroll;
  const wchar_t* btnClear;
  const wchar_t* btnLogs;

  const wchar_t* logReady;
  const wchar_t* logFailedFmt;
  const wchar_t* opCreatePipe;
  const wchar_t* opSecurePipe;
  const wchar_t* opOpenStdin;
  const wchar_t* opCreateStopEvent;
  const wchar_t* opSetupJob;
  const wchar_t* opStartGateway;
  const wchar_t* opStartSupervised;
  const wchar_t* logGatewayLogOpenFail;
  const wchar_t* logExitedFmt;
  const wchar_t* logRestartingFmt;
  const wchar_t* logShutdownTimeout;

  const wchar_t* errSaveSettingsFmt;
  const wchar_t* errScriptMissingFmt;
  const wchar_t* errFirewallPort;
  const wchar_t* errStartSetupTool;
  const wchar_t* errOpenFolderFmt;

  const wchar_t* valFriendlyName;
  const wchar_t* valWsPort;
  const wchar_t* valFps;
  const wchar_t* valBitrate;
  const wchar_t* valClients;
  const wchar_t* valHudScale;
};

UiLang uiLangFromResolved(std::string_view resolved);
const LauncherStrings& launcherStrings(UiLang lang);

template <class... Args>
inline std::wstring formatW(std::wstring_view fmt, const Args&... args) {
  return std::vformat(fmt, std::make_wformat_args(args...));
}

} // namespace vcam::ui
