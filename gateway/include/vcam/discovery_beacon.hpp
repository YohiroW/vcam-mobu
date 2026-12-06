#pragma once

#include "vcam/protocol.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace vcam {

struct DiscoveryBeaconConfig {
  Guid guid{};
  uint32_t wsPort{8080};
  std::string friendlyName{"MobuVCam"};
  std::atomic<bool>* readyFlag{nullptr};
  std::function<void(const std::string&)> logCallback;
};

/// Listens on UDP 0.0.0.0:6667, joins multicast group 230.0.0.3 on all active IPv4
/// interfaces, and unicasts Unreal VCam discovery responses back to requesters.
class DiscoveryBeacon {
public:
  DiscoveryBeacon() = default;
  ~DiscoveryBeacon();

  DiscoveryBeacon(const DiscoveryBeacon&) = delete;
  DiscoveryBeacon& operator=(const DiscoveryBeacon&) = delete;

  bool start(const DiscoveryBeaconConfig& cfg);
  void stop();

  std::vector<std::string> joinedAdapters() const;

private:
  void runLoop();
  void refreshMemberships();
  void log(const std::string& msg) const;

  DiscoveryBeaconConfig config_{};
  uintptr_t socketHandle_{~uintptr_t{0}};
  std::atomic<bool> running_{false};
  std::thread thread_;
  mutable std::mutex adaptersMutex_;
  std::vector<std::string> joinedAdapters_;
  bool wsaInitialized_{false};
};

} // namespace vcam
