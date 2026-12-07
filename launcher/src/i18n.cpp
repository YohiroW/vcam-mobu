#include "i18n.hpp"

namespace vcam::ui {
namespace {

constexpr LauncherStrings kEnStrings{
    .windowTitle = L"Unreal VCam Launcher",
    .headerTitle = L"Unreal VCam",
    .headerSubtitle = L"MotionBuilder Virtual Camera Gateway",
    .headerActivePortFmt = L"{}  \u00b7  Port {} active",

    .statusStopped = L"STOPPED",
    .statusRunning = L"RUNNING",
    .statusStarting = L"STARTING",
    .statusRestarting = L"RESTARTING",
    .statusStopping = L"STOPPING",

    .trayStateStopped = L"Stopped",
    .trayStateRunning = L"Running",
    .trayStateStarting = L"Starting",
    .trayStateRestarting = L"Restarting",
    .trayStateStopping = L"Stopping",
    .trayTipFmt = L"Unreal VCam Launcher \u2014 {}",
    .trayShow = L"Show Launcher",
    .trayStop = L"Stop Gateway",
    .trayStart = L"Start Gateway",
    .trayExit = L"Exit",

    .noLanAddress = L"No LAN address",
    .btnCopy = L"Copy",
    .btnCopied = L"Copied",
    .btnStartGateway = L"Start Gateway",
    .btnStopGateway = L"Stop Gateway",
    .btnStopping = L"Stopping...",

    .cardEncoder = L"ENCODER",
    .encoderInit = L"Initializing...",
    .encoderStandby = L"Standby",
    .encoderSubFmt = L"{} \u00b7 {} fps \u00b7 {} Mbps",

    .cardDcc = L"DCC BRIDGE",
    .dccConnected = L"Connected",
    .dccLinkedSub = L"MotionBuilder linked",
    .dccOffline = L"Offline",
    .dccWaiting = L"Waiting for MotionBuilder",
    .dccStopped = L"Gateway stopped",
    .tipStopped = L"Gateway stopped",
    .tipConnected = L"MotionBuilder IPC connected",
    .tipWaiting = L"Waiting for MotionBuilder plug-in IPC connection",

    .cardClients = L"CLIENTS",
    .clientsValFmt = L"{} connected",
    .clientsSubUnlimitedFmt = L"{} viewers \u00b7 unlimited",
    .clientsSubMaxFmt = L"{} viewers \u00b7 max {}",

    .cardOperator = L"OPERATOR",
    .operatorActive = L"Active",
    .operatorNone = L"None",
    .operatorSubFmt = L"Ctrl: {} \u00b7 Qual: {}",

    .tabSettings = L"Gateway Settings",
    .tabSetup = L"Setup & MotionBuilder",
    .hintLocked = L"Settings locked while gateway is active",
    .hintAutoSaved = L"Auto-saved on start & exit",
    .hintCloseMobu = L"Close MotionBuilder before plug-in changes",

    .fieldFriendlyName = L"Friendly Name",
    .fieldWsPort = L"WS Port",
    .fieldSource = L"Video Source",
    .fieldEncoder = L"Encoder",
    .fieldFps = L"Frame Rate (fps)",
    .fieldBitrate = L"Bitrate (Mbps)",
    .fieldControl = L"Control Policy",
    .fieldQuality = L"Quality Policy",
    .fieldClients = L"Max Clients (0=\u221e)",
    .fieldScale = L"HUD Scale",

    .toggleHud = L"Enable Web HUD",
    .toggleRestart = L"Auto-restart on crash",
    .toggleTray = L"Minimize to system tray",
    .labelLanguage = L"Language",
    .langOptions = {L"Follow System", L"简体中文", L"English"},

    .sourceOptions = {L"auto", L"mobu", L"pattern"},
    .encoderOptions = {L"auto", L"nvenc", L"amf", L"qsv", L"sw"},
    .encoderShort = {L"auto", L"nvenc", L"amf", L"qsv", L"sw"},
    .controlOptions = {L"queue", L"lock", L"first-only"},
    .controlShort = {L"queue", L"lock", L"first-only"},
    .qualityOptions = {L"operator", L"first"},
    .qualityShort = {L"operator", L"first"},

    .fieldMobuVersion = L"MotionBuilder Version",
    .fieldInstallMode = L"Install Mode",
    .versionOptions = {L"2024", L"2025", L"2026", L"All installed"},
    .modeOptions = {L"UserEnv (No Admin)", L"System"},

    .setupPluginHeading = L"MotionBuilder Plug-in",
    .setupPluginDesc = L"UserEnv installs under your profile. Use System for side-by-side MotionBuilder versions.",
    .setupFirewallHeading = L"Firewall & Diagnostics",
    .setupFirewallDesc = L"Allow UDP discovery (230.0.0.3:6667) and WebSocket signalling for vcam_gateway.exe.",
    .setupTargetLabel = L"Target Rule & Storage",
    .setupPortActiveFmt = L"WS Port {}  \u00b7  Config in %LOCALAPPDATA%\\UnrealVCam",
    .setupPortDynamic = L"WS Port: dynamic (start gateway or set fixed port)",

    .btnInstall = L"Install MoBu Plug-in",
    .btnUninstall = L"Uninstall Plug-in",
    .btnFirewall = L"Configure Firewall",
    .btnLogFolder = L"Open Log Folder",

    .logTitle = L"GATEWAY LOG",
    .btnAutoScroll = L"Auto-scroll",
    .btnClear = L"Clear",
    .btnLogs = L"Logs",

    .logReady = L"[Launcher] Ready. Configure settings above or click Start Gateway.\r\n",
    .logFailedFmt = L"[Launcher] {} failed (Windows error {}).\r\n",
    .opCreatePipe = L"Creating the output pipe",
    .opSecurePipe = L"Securing the output pipe",
    .opOpenStdin = L"Opening standard input",
    .opCreateStopEvent = L"Creating the stop event",
    .opSetupJob = L"Setting up the gateway job",
    .opStartGateway = L"Starting vcam_gateway.exe",
    .opStartSupervised = L"Starting the supervised process",
    .logGatewayLogOpenFail = L"[Launcher] Could not open gateway.log for writing.\r\n",
    .logExitedFmt = L"[Launcher] Gateway exited with code {}.\r\n",
    .logRestartingFmt = L"[Launcher] Restarting in {} s.\r\n",
    .logShutdownTimeout = L"[Launcher] Shutdown timed out. Terminating the gateway.\r\n",

    .errSaveSettingsFmt = L"Could not save settings to {}",
    .errScriptMissingFmt = L"Setup script could not be found at {}",
    .errFirewallPort = L"Start the gateway to assign a port or enter a fixed WS port.",
    .errStartSetupTool = L"Windows could not start the setup tool. Check the script path and elevation prompt.",
    .errOpenFolderFmt = L"Could not open {}",

    .valFriendlyName = L"Friendly name must be non-empty ASCII",
    .valWsPort = L"WS port must be 0\u201365535",
    .valFps = L"Frame rate must be 1\u2013240 fps",
    .valBitrate = L"Bitrate must be 1\u2013100 Mbps",
    .valClients = L"Max clients must be 0\u201364",
    .valHudScale = L"HUD scale must be 0.75\u20131.50",
};

constexpr LauncherStrings kZhCnStrings{
    .windowTitle = L"Unreal VCam 启动器",
    .headerTitle = L"Unreal VCam",
    .headerSubtitle = L"MotionBuilder 虚拟相机网关",
    .headerActivePortFmt = L"{}  \u00b7  端口 {} 运行中",

    .statusStopped = L"已停止",
    .statusRunning = L"运行中",
    .statusStarting = L"启动中",
    .statusRestarting = L"重启中",
    .statusStopping = L"停止中",

    .trayStateStopped = L"已停止",
    .trayStateRunning = L"运行中",
    .trayStateStarting = L"启动中",
    .trayStateRestarting = L"重启中",
    .trayStateStopping = L"停止中",
    .trayTipFmt = L"Unreal VCam 启动器 \u2014 {}",
    .trayShow = L"显示启动器",
    .trayStop = L"停止网关",
    .trayStart = L"启动网关",
    .trayExit = L"退出",

    .noLanAddress = L"无可用局域网地址",
    .btnCopy = L"复制",
    .btnCopied = L"已复制",
    .btnStartGateway = L"启动网关",
    .btnStopGateway = L"停止网关",
    .btnStopping = L"正在停止...",

    .cardEncoder = L"编码器",
    .encoderInit = L"初始化中...",
    .encoderStandby = L"待机",
    .encoderSubFmt = L"{} \u00b7 {} fps \u00b7 {} Mbps",

    .cardDcc = L"DCC 桥接",
    .dccConnected = L"已连接",
    .dccLinkedSub = L"MotionBuilder 已连接",
    .dccOffline = L"离线",
    .dccWaiting = L"等待 MotionBuilder 连接",
    .dccStopped = L"网关已停止",
    .tipStopped = L"网关已停止",
    .tipConnected = L"MotionBuilder IPC 已连接",
    .tipWaiting = L"等待 MotionBuilder 插件 IPC 连接",

    .cardClients = L"客户端",
    .clientsValFmt = L"{} 台已连接",
    .clientsSubUnlimitedFmt = L"{} 位观看 \u00b7 不限",
    .clientsSubMaxFmt = L"{} 位观看 \u00b7 上限 {}",

    .cardOperator = L"主控端",
    .operatorActive = L"控制中",
    .operatorNone = L"无",
    .operatorSubFmt = L"控制: {} \u00b7 画质: {}",

    .tabSettings = L"网关设置",
    .tabSetup = L"安装与 MotionBuilder",
    .hintLocked = L"网关运行中，参数已锁定",
    .hintAutoSaved = L"启动与退出时自动保存",
    .hintCloseMobu = L"变更插件前请先关闭 MotionBuilder",

    .fieldFriendlyName = L"设备名称",
    .fieldWsPort = L"WS 端口",
    .fieldSource = L"视频源",
    .fieldEncoder = L"编码器",
    .fieldFps = L"帧率 (fps)",
    .fieldBitrate = L"码率 (Mbps)",
    .fieldControl = L"控制权策略",
    .fieldQuality = L"画质策略",
    .fieldClients = L"最大连接数 (0=\u221e)",
    .fieldScale = L"HUD 缩放",

    .toggleHud = L"启用 Web HUD",
    .toggleRestart = L"崩溃自动重启",
    .toggleTray = L"最小化到系统托盘",
    .labelLanguage = L"界面语言",
    .langOptions = {L"跟随系统", L"简体中文", L"English"},

    .sourceOptions = {L"自动 (auto)", L"MotionBuilder (mobu)", L"测试图案 (pattern)"},
    .encoderOptions = {L"自动 (auto)", L"NVIDIA NVENC", L"AMD AMF", L"Intel QSV", L"软件编码 (sw)"},
    .encoderShort = {L"自动", L"NVENC", L"AMF", L"QSV", L"软件"},
    .controlOptions = {L"排队接管 (queue)", L"锁定当前 (lock)", L"仅首个 (first-only)"},
    .controlShort = {L"排队", L"锁定", L"仅首端"},
    .qualityOptions = {L"跟随主控 (operator)", L"首个连接 (first)"},
    .qualityShort = {L"主控", L"首端"},

    .fieldMobuVersion = L"MotionBuilder 版本",
    .fieldInstallMode = L"安装模式",
    .versionOptions = {L"2024", L"2025", L"2026", L"所有已安装版本"},
    .modeOptions = {L"用户目录 (免管理员)", L"系统目录 (需管理员)"},

    .setupPluginHeading = L"MotionBuilder 插件",
    .setupPluginDesc = L"用户目录模式无需管理员权限。同时使用多个 MotionBuilder 版本时，请选系统目录。",
    .setupFirewallHeading = L"防火墙与诊断",
    .setupFirewallDesc = L"为 vcam_gateway.exe 放行 UDP 发现端口 (230.0.0.3:6667) 与 WebSocket 信令端口。",
    .setupTargetLabel = L"目标规则与配置位置",
    .setupPortActiveFmt = L"WS 端口 {}  \u00b7  配置位于 %LOCALAPPDATA%\\UnrealVCam",
    .setupPortDynamic = L"WS 端口：动态分配（请先启动网关或设置固定端口）",

    .btnInstall = L"安装 MoBu 插件",
    .btnUninstall = L"卸载插件",
    .btnFirewall = L"配置防火墙",
    .btnLogFolder = L"打开日志目录",

    .logTitle = L"网关日志",
    .btnAutoScroll = L"自动滚动",
    .btnClear = L"清空",
    .btnLogs = L"日志",

    .logReady = L"[Launcher] 已就绪。请在上方配置参数或点击“启动网关”。\r\n",
    .logFailedFmt = L"[Launcher] {}失败 (Windows 错误 {})。\r\n",
    .opCreatePipe = L"创建输出管道",
    .opSecurePipe = L"保护输出管道",
    .opOpenStdin = L"打开标准输入",
    .opCreateStopEvent = L"创建停止事件",
    .opSetupJob = L"配置网关作业对象",
    .opStartGateway = L"启动 vcam_gateway.exe",
    .opStartSupervised = L"启动受管进程",
    .logGatewayLogOpenFail = L"[Launcher] 无法打开 gateway.log 进行写入。\r\n",
    .logExitedFmt = L"[Launcher] 网关已退出，退出码 {}。\r\n",
    .logRestartingFmt = L"[Launcher] 将在 {} 秒后重启。\r\n",
    .logShutdownTimeout = L"[Launcher] 停止网关超时，正在强制终止。\r\n",

    .errSaveSettingsFmt = L"无法将设置保存到 {}",
    .errScriptMissingFmt = L"未找到安装脚本：{}",
    .errFirewallPort = L"请先启动网关以分配端口，或输入固定的 WS 端口。",
    .errStartSetupTool = L"Windows 无法启动安装工具。请检查脚本路径及管理员授权提示。",
    .errOpenFolderFmt = L"无法打开 {}",

    .valFriendlyName = L"设备名称必须为非空 ASCII 字符",
    .valWsPort = L"WS 端口必须在 0\u201365535 之间",
    .valFps = L"帧率必须在 1\u2013240 fps 之间",
    .valBitrate = L"码率必须在 1\u2013100 Mbps 之间",
    .valClients = L"最大连接数必须在 0\u201364 之间",
    .valHudScale = L"HUD 缩放必须在 0.75\u20131.50 之间",
};

} // namespace

UiLang uiLangFromResolved(std::string_view resolved) {
  return resolved == "zh-CN" ? UiLang::ZhCn : UiLang::En;
}

const LauncherStrings& launcherStrings(UiLang lang) {
  return lang == UiLang::ZhCn ? kZhCnStrings : kEnStrings;
}

} // namespace vcam::ui
