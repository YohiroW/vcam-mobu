#include <winsock2.h>
#include "vcam/ipc_protocol.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>
#include <utility>

namespace vcam {

static_assert(std::endian::native == std::endian::little);
static_assert(sizeof(IpcPosePacket) == sizeof(PoseBytes));
static_assert(offsetof(IpcPosePacket, seq) == 8 && offsetof(IpcPosePacket, ueMatrixRowMajor) == 24);
static_assert(offsetof(IpcPosePacket, axisScale) == 152 && offsetof(IpcPosePacket, joystickLook) == 184);

PoseBytes serializePosePacket(const IpcPosePacket& packet) noexcept {
  return std::bit_cast<PoseBytes>(packet);
}

std::optional<IpcPosePacket> deserializePosePacket(std::span<const uint8_t> bytes) noexcept {
  if (bytes.size() != sizeof(IpcPosePacket)) {
    return {};
  }
  IpcPosePacket p;
  std::memcpy(&p, bytes.data(), sizeof(p));
  const auto finite = [](const auto& values) {
    return std::ranges::all_of(values, [](float v) { return std::isfinite(v); });
  };
  if (p.magic != kPoseMagic || p.version != 1 || (p.flags & ~0x0f) != 0 ||
      !std::isfinite(p.timestampSec) || !finite(p.ueMatrixRowMajor) || !finite(p.mobuOpticalColMajor) ||
      !finite(p.axisScale) || !std::isfinite(p.posCutoff) || !std::isfinite(p.rotCutoff) ||
      !finite(p.joystickMove) || !finite(p.joystickLook)) {
    return {};
  }
  return p;
}

namespace {
class Winsock {
public:
  Winsock() {
    WSADATA data{};
    ready = WSAStartup(MAKEWORD(2, 2), &data) == 0;
  }
  ~Winsock() {
    if (ready) {
      WSACleanup();
    }
  }
  bool ready{};
};

void closeSocket(SOCKET& sock) {
  if (sock != INVALID_SOCKET) {
    closesocket(std::exchange(sock, INVALID_SOCKET));
  }
}

sockaddr_in loopback(uint16_t port) {
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = htons(port);
  return addr;
}

bool bindLoopback(SOCKET sock, uint16_t& port) {
  BOOL exclusive = TRUE;
  auto addr = loopback(port);
  int len = sizeof(addr);
  if (setsockopt(sock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<char*>(&exclusive),
                 sizeof(exclusive)) != 0 ||
      bind(sock, reinterpret_cast<sockaddr*>(&addr), len) != 0 ||
      getsockname(sock, reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
    return false;
  }
  port = ntohs(addr.sin_port);
  return true;
}
} // namespace

struct UdpSocketState {
  Winsock wsa;
  std::mutex mutex;
  SOCKET sock{INVALID_SOCKET};
  uint16_t port{};
  ~UdpSocketState() { closeSocket(sock); }
  bool open(uint16_t requestedPort, bool receiver) {
    std::lock_guard lock(mutex);
    closeSocket(sock);
    port = 0;
    if (!wsa.ready) {
      return false;
    }
    sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    u_long nonblocking = 1;
    if (sock == INVALID_SOCKET || ioctlsocket(sock, FIONBIO, &nonblocking) != 0 ||
        (receiver && !bindLoopback(sock, requestedPort))) {
      closeSocket(sock);
      return false;
    }
    port = requestedPort;
    return true;
  }
  void close() {
    std::lock_guard lock(mutex);
    closeSocket(sock);
    port = 0;
  }
};

UdpPoseSender::UdpPoseSender() : state_(std::make_unique<UdpSocketState>()) {}
UdpPoseSender::~UdpPoseSender() = default;
bool UdpPoseSender::open(uint16_t port) { return state_->open(port, false); }
void UdpPoseSender::close() { state_->close(); }
bool UdpPoseSender::send(const IpcPosePacket& packet) {
  const auto bytes = serializePosePacket(packet);
  std::lock_guard lock(state_->mutex);
  const auto addr = loopback(state_->port);
  return sendto(state_->sock, reinterpret_cast<const char*>(bytes.data()), sizeof(bytes), 0,
                reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == sizeof(bytes);
}

UdpPoseReceiver::UdpPoseReceiver() : state_(std::make_unique<UdpSocketState>()) {}
UdpPoseReceiver::~UdpPoseReceiver() = default;
bool UdpPoseReceiver::open(uint16_t port) { return state_->open(port, true); }
void UdpPoseReceiver::close() { state_->close(); }
uint16_t UdpPoseReceiver::port() const {
  std::lock_guard lock(state_->mutex);
  return state_->port;
}
std::optional<IpcPosePacket> UdpPoseReceiver::tryReceive() {
  PoseBytes bytes{};
  std::lock_guard lock(state_->mutex);
  const int n = recv(state_->sock, reinterpret_cast<char*>(bytes.data()), sizeof(bytes), 0);
  if (n != sizeof(bytes)) {
    return {};
  }
  return deserializePosePacket(bytes);
}

namespace {
using namespace std::chrono_literals;
constexpr size_t kMaxJsonBytes = 64 * 1024;

bool readable(SOCKET sock) {
  fd_set reads{};
  FD_SET(sock, &reads);
  timeval timeout{0, 50'000};
  return select(0, &reads, nullptr, nullptr, &timeout) > 0;
}

SOCKET connectLoopback(uint16_t port) {
  SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  u_long nonblocking = 1;
  if (sock == INVALID_SOCKET || ioctlsocket(sock, FIONBIO, &nonblocking) != 0) {
    closeSocket(sock);
    return INVALID_SOCKET;
  }
  auto addr = loopback(port);
  if (connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
    fd_set writes{}, errors{};
    FD_SET(sock, &writes);
    FD_SET(sock, &errors);
    timeval timeout{0, 100'000};
    if (WSAGetLastError() != WSAEWOULDBLOCK ||
        select(0, nullptr, &writes, &errors, &timeout) <= 0 || FD_ISSET(sock, &errors)) {
      closeSocket(sock);
      return INVALID_SOCKET;
    }
  }
  nonblocking = 0;
  if (ioctlsocket(sock, FIONBIO, &nonblocking) != 0) {
    closeSocket(sock);
  }
  return sock;
}
} // namespace

struct TcpJsonChannel::Impl {
  Winsock wsa;
  SOCKET listener{INVALID_SOCKET}, peer{INVALID_SOCKET};
  std::mutex sendMutex;
  std::atomic<uint16_t> port{};
  JsonCallbacks callbacks;
  std::jthread worker;

  void receive(std::stop_token stop, SOCKET sock) {
    std::string pending;
    char chunk[4096];
    while (!stop.stop_requested()) {
      if (!readable(sock)) {
        continue;
      }
      int n = recv(sock, chunk, sizeof(chunk), 0);
      if (n <= 0) {
        break;
      }
      pending.append(chunk, n);
      size_t start = 0;
      for (;;) {
        const auto end = pending.find('\n', start);
        if (end == std::string::npos) {
          break;
        }
        if (end - start > kMaxJsonBytes) {
          return;
        }
        auto msg = nlohmann::json::parse(pending.begin() + start, pending.begin() + end, nullptr, false);
        if (msg.is_object() && callbacks.onMessage) {
          callbacks.onMessage(msg);
        }
        start = end + 1;
      }
      pending.erase(0, start);
      if (pending.size() > kMaxJsonBytes) {
        break;
      }
    }
  }

  void run(std::stop_token stop, bool server) {
    while (!stop.stop_requested()) {
      SOCKET sock = INVALID_SOCKET;
      if (server) {
        if (!readable(listener)) {
          continue;
        }
        sock = accept(listener, nullptr, nullptr);
      } else {
        sock = connectLoopback(port);
      }
      if (sock == INVALID_SOCKET) {
        std::this_thread::sleep_for(100ms);
        continue;
      }
      DWORD timeout = 200;
      setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<char*>(&timeout), sizeof(timeout));
      {
        std::lock_guard lock(sendMutex);
        peer = sock;
      }
      if (callbacks.onConnectionChanged) {
        callbacks.onConnectionChanged(true);
      }
      receive(stop, sock);
      {
        std::lock_guard lock(sendMutex);
        shutdown(peer, SD_BOTH);
        closeSocket(peer);
      }
      if (callbacks.onConnectionChanged) {
        callbacks.onConnectionChanged(false);
      }
    }
  }
};

TcpJsonChannel::TcpJsonChannel() : impl_(std::make_unique<Impl>()) {}
TcpJsonChannel::~TcpJsonChannel() { stop(); }
uint16_t TcpJsonChannel::port() const { return impl_->port; }

bool TcpJsonChannel::startChannel(bool server, uint16_t port, JsonCallbacks callbacks) {
  stop();
  if (!impl_->wsa.ready) {
    return false;
  }
  if (server) {
    impl_->listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (!bindLoopback(impl_->listener, port) || listen(impl_->listener, SOMAXCONN) != 0) {
      closeSocket(impl_->listener);
      return false;
    }
  }
  impl_->port = port;
  impl_->callbacks = std::move(callbacks);
  impl_->worker = std::jthread([this, server](std::stop_token stop) { impl_->run(stop, server); });
  return true;
}

void TcpJsonChannel::stop() {
  if (impl_->worker.joinable()) {
    impl_->worker.request_stop();
    impl_->worker.join();
  }
  closeSocket(impl_->listener);
  impl_->port = 0;
}

bool TcpJsonChannel::sendJson(const nlohmann::json& message) {
  if (!message.is_object()) {
    return false;
  }
  std::string line = message.dump();
  if (line.size() > kMaxJsonBytes) {
    return false;
  }
  line.push_back('\n');
  std::lock_guard lock(impl_->sendMutex);
  if (impl_->peer == INVALID_SOCKET) {
    return false;
  }
  size_t sent = 0;
  while (sent < line.size()) {
    const int n = send(impl_->peer, line.data() + sent, static_cast<int>(line.size() - sent), 0);
    if (n <= 0) {
      shutdown(impl_->peer, SD_BOTH);
      return false;
    }
    sent += n;
  }
  return true;
}
bool TcpJsonServer::start(uint16_t port, JsonCallbacks callbacks) {
  return startChannel(true, port, std::move(callbacks));
}
bool TcpJsonClient::start(uint16_t port, JsonCallbacks callbacks) {
  return startChannel(false, port, std::move(callbacks));
}

} // namespace vcam
