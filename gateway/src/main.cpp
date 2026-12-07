#include "vcam/gateway_server.hpp"
#include "vcam/hud_prefs.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <chrono>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

std::atomic<bool> g_stopRequested{false};

BOOL WINAPI consoleCtrlHandler(DWORD ctrlType) {
  if (ctrlType == CTRL_C_EVENT || ctrlType == CTRL_CLOSE_EVENT || ctrlType == CTRL_BREAK_EVENT) {
    g_stopRequested.store(true, std::memory_order_release);
    return TRUE;
  }
  return FALSE;
}

void printUsage() {
  std::cout << "Usage: vcam_gateway [options]\n"
            << "  --port <port>         WebSocket signalling port (default: 8080)\n"
            << "  --name <ascii>        Discovery friendly name (default: MobuVCam)\n"
            << "  --streamer <ascii>    WebRTC streamer ID (default: MobuVCam)\n"
            << "  --encoder <backend>   auto | nvenc | amf | qsv | sw (default: auto)\n"
            << "  --source <source>     auto | mobu | pattern (default: auto)\n"
            << "  --ipc-pose-port <n>   Loopback UDP pose destination (default: 19850)\n"
            << "  --ipc-ctrl-port <n>   Loopback TCP control listener (default: 19851)\n"
            << "  --frame-shm <name>    Frame control mapping (default: " << vcam::kDefaultFrameShm << ")\n"
            << "  --no-hud              Stream video without the HUD\n"
            << "  --hud-dir <path>      Directory containing the built HUD index.html\n"
            << "  --hud-url <url>       Override the offscreen HUD entry URL\n"
            << "  --hud-scale <scale>   Initial HUD UI scale, 0.75..1.50 (default: saved scale or 1.00)\n"
            << "  --hud-lang <lang>     HUD language: auto | en | zh-CN (default: saved or auto)\n"
            << "  --control-policy <queue|lock|first-only>  Transform arbitration (default: queue)\n"
            << "  --quality-policy <operator|first>         Resize ownership (default: operator)\n"
            << "  --max-clients <n>     Maximum connected clients, 0 = unlimited (default: 8)\n"
            << "  --width <px>          Initial width (default: 1280)\n"
            << "  --height <px>         Initial height (default: 720)\n"
            << "  --fps <fps>           Target FPS (default: 60)\n"
            << "  --bitrate <bps>       Target H.264 bitrate bps (default: 10000000)\n"
            << "  --stop-event <name>   Shut down when this named Win32 event is signaled\n"
            << "  --duration <sec>      Exit after N seconds, 0 = run until Ctrl+C (default: 0)\n";
}

} // namespace

int wmain(int argc, wchar_t** wideArgv) {
  vcam::GatewayConfig cfg{};
  const wchar_t* stopEventName = nullptr;
  std::vector<std::string> argv;
  for (int i = 0; i < argc; ++i) {
    const int size = WideCharToMultiByte(CP_UTF8, 0, wideArgv[i], -1, nullptr, 0, nullptr, nullptr);
    auto& value = argv.emplace_back(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, wideArgv[i], -1, value.data(), size, nullptr, nullptr);
    value.pop_back();
  }

  for (int i = 1; i < argc; ++i) {
    const std::string_view arg(argv[i]);
    auto nextVal = [&](std::string_view flag) -> const char* {
      if (i + 1 >= argc) {
        std::cerr << "Missing value for " << flag << "\n";
        std::exit(2);
      }
      return argv[++i].c_str();
    };

    if (arg == "--help" || arg == "-h") {
      printUsage();
      return 0;
    } else if (arg == "--stop-event") {
      nextVal(arg);
      stopEventName = wideArgv[i];
      if (!*stopEventName) {
        std::cerr << "Empty --stop-event name\n";
        return 2;
      }
    } else if (arg == "--port") {
      cfg.wsPort = static_cast<uint16_t>(std::stoul(nextVal(arg)));
    } else if (arg == "--name") {
      cfg.friendlyName = nextVal(arg);
    } else if (arg == "--streamer") {
      cfg.streamerId = nextVal(arg);
    } else if (arg == "--source") {
      const std::string_view source = nextVal(arg);
      if (source == "auto") {
        cfg.source = vcam::VideoSource::Auto;
      } else if (source == "mobu") {
        cfg.source = vcam::VideoSource::Mobu;
      } else if (source == "pattern") {
        cfg.source = vcam::VideoSource::Pattern;
      } else {
        std::cerr << "Invalid --source value. Use auto|mobu|pattern\n";
        return 2;
      }
    } else if (arg == "--ipc-pose-port" || arg == "--ipc-ctrl-port") {
      const std::string_view value = nextVal(arg);
      uint16_t port{};
      const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), port);
      if (error != std::errc{} || end != value.data() + value.size() || port == 0) {
        std::cerr << "Invalid port for " << arg << " (expected 1..65535)\n";
        return 2;
      }
      if (arg == "--ipc-pose-port") {
        cfg.ipcPosePort = port;
      } else {
        cfg.ipcCtrlPort = port;
      }
    } else if (arg == "--frame-shm") {
      cfg.frameShm = nextVal(arg);
    } else if (arg == "--no-hud") {
      cfg.enableHud = false;
    } else if (arg == "--hud-dir") {
      cfg.hudDir = nextVal(arg);
    } else if (arg == "--hud-url") {
      cfg.hudUrl = nextVal(arg);
    } else if (arg == "--hud-scale") {
      const std::string_view value = nextVal(arg);
      double scale{};
      const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), scale);
      if (error != std::errc{} || end != value.data() + value.size() ||
          !std::isfinite(scale) || scale < 0.75 || scale > 1.50) {
        std::cerr << "Invalid --hud-scale value (expected 0.75..1.50)\n";
        return 2;
      }
      cfg.hudScaleOverride = scale;
    } else if (arg == "--hud-lang") {
      const std::string_view value = nextVal(arg);
      if (!vcam::isValidHudLanguage(value)) {
        std::cerr << "Invalid --hud-lang value. Use auto|en|zh-CN\n";
        return 2;
      }
      cfg.hudLanguageOverride = std::string(value);
    } else if (arg == "--encoder") {
      const auto backend = vcam::parseEncoderBackend(nextVal(arg));
      if (!backend.has_value()) {
        std::cerr << "Invalid --encoder value. Use auto|nvenc|amf|qsv|sw\n";
        return 2;
      }
      cfg.encoderBackend = *backend;
    } else if (arg == "--control-policy") {
      const auto policy = vcam::parseControlPolicy(nextVal(arg));
      if (!policy) {
        std::cerr << "Invalid --control-policy value. Use queue|lock|first-only\n";
        return 2;
      }
      cfg.controlPolicy = *policy;
    } else if (arg == "--quality-policy") {
      const auto policy = vcam::parseQualityPolicy(nextVal(arg));
      if (!policy) {
        std::cerr << "Invalid --quality-policy value. Use operator|first\n";
        return 2;
      }
      cfg.qualityPolicy = *policy;
    } else if (arg == "--max-clients") {
      const std::string_view value = nextVal(arg);
      const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), cfg.maxClients);
      if (error != std::errc{} || end != value.data() + value.size()) {
        std::cerr << "Invalid --max-clients value. Use a nonnegative 32-bit integer\n";
        return 2;
      }
    } else if (arg == "--width") {
      cfg.width = static_cast<uint32_t>(std::stoul(nextVal(arg)));
    } else if (arg == "--height") {
      cfg.height = static_cast<uint32_t>(std::stoul(nextVal(arg)));
    } else if (arg == "--fps") {
      cfg.fps = static_cast<uint32_t>(std::stoul(nextVal(arg)));
    } else if (arg == "--bitrate") {
      cfg.bitrateBps = static_cast<uint32_t>(std::stoul(nextVal(arg)));
    } else if (arg == "--duration") {
      cfg.durationSec = static_cast<uint32_t>(std::stoul(nextVal(arg)));
    } else {
      std::cerr << "Unknown argument: " << arg << "\n";
      printUsage();
      return 2;
    }
  }

  SetConsoleCtrlHandler(consoleCtrlHandler, TRUE);
  std::unique_ptr<void, decltype(&CloseHandle)> stopEvent(nullptr, CloseHandle);
  if (stopEventName) {
    stopEvent.reset(CreateEventW(nullptr, TRUE, FALSE, stopEventName));
    if (!stopEvent) {
      std::cerr << "Cannot open --stop-event (Win32 error " << GetLastError() << ")\n";
      return 2;
    }
  }

  vcam::GatewayServer server;
  if (!server.start(cfg)) {
    server.stop();
    vcam::shutdownHudRuntime();
    return 1;
  }

  const auto startTime = std::chrono::steady_clock::now();
  while (!g_stopRequested.load(std::memory_order_acquire)) {
    if (stopEvent && WaitForSingleObject(stopEvent.get(), 0) == WAIT_OBJECT_0) {
      break;
    }
    if (cfg.durationSec > 0) {
      const auto elapsed = std::chrono::steady_clock::now() - startTime;
      if (elapsed >= std::chrono::seconds(cfg.durationSec)) {
        break;
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }

  std::cout << "[Gateway] Shutting down...\n";
  server.stop();
  vcam::shutdownHudRuntime();
  return 0;
}
