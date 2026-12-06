#include "vcam/discovery_beacon.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <format>

namespace vcam {
namespace {

SOCKET toSocket(uintptr_t h) noexcept {
  return static_cast<SOCKET>(h);
}

std::vector<IN_ADDR> enumerateActiveIpv4Interfaces() {
  std::vector<IN_ADDR> addrs;

  ULONG bufSize = 16 * 1024;
  std::vector<uint8_t> buffer(bufSize);
  ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;

  ULONG rc = GetAdaptersAddresses(
      AF_INET, flags, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &bufSize);
  if (rc == ERROR_BUFFER_OVERFLOW) {
    buffer.resize(bufSize);
    rc = GetAdaptersAddresses(
        AF_INET, flags, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &bufSize);
  }
  if (rc != NO_ERROR) {
    return addrs;
  }

  for (auto* adapter = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); adapter != nullptr;
       adapter = adapter->Next) {
    if (adapter->OperStatus != IfOperStatusUp || adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
      continue;
    }
    for (auto* uni = adapter->FirstUnicastAddress; uni != nullptr; uni = uni->Next) {
      if (uni->Address.lpSockaddr && uni->Address.lpSockaddr->sa_family == AF_INET) {
        const auto* sin = reinterpret_cast<const sockaddr_in*>(uni->Address.lpSockaddr);
        // Skip APIPA link-local 169.254.x.x if possible, but keep ordinary LAN interfaces.
        const uint32_t hostOrder = ntohl(sin->sin_addr.s_addr);
        if ((hostOrder & 0xFFFF0000u) == 0xA9FE0000u) {
          continue;
        }
        addrs.push_back(sin->sin_addr);
      }
    }
  }
  return addrs;
}

std::string formatIpv4(IN_ADDR addr) {
  char buf[INET_ADDRSTRLEN]{};
  if (inet_ntop(AF_INET, &addr, buf, sizeof(buf)) == nullptr) {
    return "0.0.0.0";
  }
  return std::string(buf);
}

} // namespace

DiscoveryBeacon::~DiscoveryBeacon() {
  stop();
}

void DiscoveryBeacon::log(const std::string& msg) const {
  if (config_.logCallback) {
    config_.logCallback(msg);
  }
}

bool DiscoveryBeacon::start(const DiscoveryBeaconConfig& cfg) {
  stop();
  config_ = cfg;

  // Validate ASCII friendly name up front.
  if (!buildDiscoveryResponse(config_.guid, config_.wsPort, true, config_.friendlyName).has_value()) {
    log("[Discovery] Invalid friendly name; must be non-empty ASCII.");
    return false;
  }

  WSADATA wsa{};
  if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
    log("[Discovery] WSAStartup failed.");
    return false;
  }
  wsaInitialized_ = true;

  SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (sock == INVALID_SOCKET) {
    log(std::format("[Discovery] socket() failed: {}", WSAGetLastError()));
    stop();
    return false;
  }
  socketHandle_ = static_cast<uintptr_t>(sock);

  BOOL reuse = TRUE;
  setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

  sockaddr_in bindAddr{};
  bindAddr.sin_family = AF_INET;
  bindAddr.sin_addr.s_addr = htonl(INADDR_ANY);
  bindAddr.sin_port = htons(kDiscoveryPort);
  if (bind(sock, reinterpret_cast<const sockaddr*>(&bindAddr), sizeof(bindAddr)) == SOCKET_ERROR) {
    log(std::format("[Discovery] bind(0.0.0.0:{}) failed: {}", kDiscoveryPort, WSAGetLastError()));
    stop();
    return false;
  }

  refreshMemberships();

  running_.store(true, std::memory_order_release);
  thread_ = std::thread([this]() { runLoop(); });
  return true;
}

void DiscoveryBeacon::stop() {
  running_.store(false, std::memory_order_release);

  if (thread_.joinable()) {
    thread_.join();
  }
  if (socketHandle_ != ~uintptr_t{0}) {
    closesocket(toSocket(socketHandle_));
    socketHandle_ = ~uintptr_t{0};
  }
  if (wsaInitialized_) {
    WSACleanup();
    wsaInitialized_ = false;
  }
  std::lock_guard lock(adaptersMutex_);
  joinedAdapters_.clear();
}

std::vector<std::string> DiscoveryBeacon::joinedAdapters() const {
  std::lock_guard lock(adaptersMutex_);
  return joinedAdapters_;
}

void DiscoveryBeacon::refreshMemberships() {
  const SOCKET sock = toSocket(socketHandle_);
  ip_mreq membership{};
  inet_pton(AF_INET, std::string(kDiscoveryMulticastGroup).c_str(), &membership.imr_multiaddr);
  auto interfaces = enumerateActiveIpv4Interfaces();
  if (interfaces.empty()) {
    interfaces.push_back(IN_ADDR{});
  }
  auto joined = joinedAdapters();
  std::erase_if(joined, [&](const std::string& ip) {
    inet_pton(AF_INET, ip.c_str(), &membership.imr_interface);
    if (std::ranges::find(interfaces, membership.imr_interface.s_addr,
                          [](IN_ADDR addr) { return addr.s_addr; }) != interfaces.end()) {
      return false;
    }
    setsockopt(sock, IPPROTO_IP, IP_DROP_MEMBERSHIP, reinterpret_cast<const char*>(&membership),
               sizeof(membership));
    return true;
  });
  auto join = [&](IN_ADDR addr) {
    const auto ip = formatIpv4(addr);
    if (std::ranges::find(joined, ip) != joined.end()) {
      return;
    }
    membership.imr_interface = addr;
    if (setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, reinterpret_cast<const char*>(&membership),
                   sizeof(membership)) == 0 || WSAGetLastError() == WSAEADDRINUSE) {
      joined.push_back(ip);
    }
  };
  for (const auto addr : interfaces) {
    join(addr);
  }
  if (joined.empty() && interfaces.front().s_addr != INADDR_ANY) {
    join(IN_ADDR{});
  }
  if (joined.empty()) {
    log("[Discovery] No IPv4 multicast membership. Retrying in five seconds.");
  }
  std::lock_guard lock(adaptersMutex_);
  joinedAdapters_ = std::move(joined);
}

void DiscoveryBeacon::runLoop() {
  SOCKET sock = toSocket(socketHandle_);
  std::array<uint8_t, 512> buf{};
  auto nextRefresh = std::chrono::steady_clock::now() + std::chrono::seconds(5);

  while (running_.load(std::memory_order_acquire)) {
    const auto now = std::chrono::steady_clock::now();
    if (now >= nextRefresh) {
      refreshMemberships();
      nextRefresh = now + std::chrono::seconds(5);
    }
    fd_set readSet;
    FD_ZERO(&readSet);
    FD_SET(sock, &readSet);

    timeval tv{};
    tv.tv_sec = 0;
    tv.tv_usec = 100'000;

    const int ready = select(0, &readSet, nullptr, nullptr, &tv);
    if (ready <= 0) {
      continue;
    }

    sockaddr_in sender{};
    int senderLen = sizeof(sender);
    const int n = recvfrom(sock, reinterpret_cast<char*>(buf.data()), static_cast<int>(buf.size()),
                           0, reinterpret_cast<sockaddr*>(&sender), &senderLen);
    if (n <= 0) {
      continue;
    }

    const std::span<const uint8_t> pkt(buf.data(), static_cast<size_t>(n));
    if (!isValidDiscoveryRequest(pkt)) {
      continue;
    }

    const bool isReady =
        (config_.readyFlag != nullptr) ? config_.readyFlag->load(std::memory_order_acquire) : true;
    const auto reply =
        buildDiscoveryResponse(config_.guid, config_.wsPort, isReady, config_.friendlyName);
    if (!reply.has_value()) {
      continue;
    }

    const int sent = sendto(sock, reinterpret_cast<const char*>(reply->data()),
                            static_cast<int>(reply->size()), 0,
                            reinterpret_cast<const sockaddr*>(&sender), senderLen);
    if (sent == SOCKET_ERROR) {
      log(std::format("[Discovery] sendto failed: {}", WSAGetLastError()));
    } else {
      log(std::format("[Discovery] Replied to {}:{} (req v{}, ready={})",
                      formatIpv4(sender.sin_addr), ntohs(sender.sin_port), pkt[6], isReady ? 1 : 0));
    }
  }
}

} // namespace vcam
