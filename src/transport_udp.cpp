#include "jitterlab/transport.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <utility>

namespace jitterlab {
namespace {

std::string errno_message(int error_number) {
  return std::strerror(error_number);
}

bool set_nonblocking(int fd, std::string* error) {
  const int flags = fcntl(fd, F_GETFL, 0);
  if (flags < 0) {
    if (error != nullptr) {
      *error = "fcntl(F_GETFL) failed: " + errno_message(errno);
    }
    return false;
  }
  if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
    if (error != nullptr) {
      *error = "fcntl(F_SETFL) failed: " + errno_message(errno);
    }
    return false;
  }
  return true;
}

bool parse_ipv4(const std::string& host, std::uint16_t port, sockaddr_in* out,
                std::string* error) {
  if (host.empty()) {
    if (error != nullptr) {
      *error = "host must not be empty";
    }
    return false;
  }
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(port);
  if (inet_pton(AF_INET, host.c_str(), &address.sin_addr) != 1) {
    if (error != nullptr) {
      *error = "invalid IPv4 host: " + host;
    }
    return false;
  }
  *out = address;
  return true;
}

}  // namespace

struct UdpSocket::Impl {
  int fd = -1;
  bool has_peer = false;
  sockaddr_in peer{};
  std::uint16_t local_port = 0;

  ~Impl() {
    if (fd >= 0) {
      close(fd);
    }
  }
};

UdpSocket::UdpSocket(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

UdpSocket::~UdpSocket() = default;

std::unique_ptr<UdpSocket> UdpSocket::bind_ipv4(const std::string& host, std::uint16_t port,
                                                std::string* error) {
  if (error != nullptr) {
    error->clear();
  }
  sockaddr_in address{};
  if (!parse_ipv4(host, port, &address, error)) {
    return nullptr;
  }
  const int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0) {
    if (error != nullptr) {
      *error = "socket() failed: " + errno_message(errno);
    }
    return nullptr;
  }
  const int reuse = 1;
  (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
  if (bind(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) < 0) {
    if (error != nullptr) {
      *error = "bind() failed: " + errno_message(errno);
    }
    close(fd);
    return nullptr;
  }
  sockaddr_in bound{};
  socklen_t bound_length = sizeof(bound);
  if (getsockname(fd, reinterpret_cast<sockaddr*>(&bound), &bound_length) < 0) {
    if (error != nullptr) {
      *error = "getsockname() failed: " + errno_message(errno);
    }
    close(fd);
    return nullptr;
  }
  if (!set_nonblocking(fd, error)) {
    close(fd);
    return nullptr;
  }
  auto impl = std::make_unique<Impl>();
  impl->fd = fd;
  impl->local_port = ntohs(bound.sin_port);
  return std::unique_ptr<UdpSocket>(new UdpSocket(std::move(impl)));
}

std::unique_ptr<UdpSocket> UdpSocket::sender_ipv4(const std::string& host, std::uint16_t port,
                                                  std::string* error) {
  if (error != nullptr) {
    error->clear();
  }
  if (port == 0) {
    if (error != nullptr) {
      *error = "sender port must be nonzero";
    }
    return nullptr;
  }
  sockaddr_in peer{};
  if (!parse_ipv4(host, port, &peer, error)) {
    return nullptr;
  }
  const int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0) {
    if (error != nullptr) {
      *error = "socket() failed: " + errno_message(errno);
    }
    return nullptr;
  }
  if (!set_nonblocking(fd, error)) {
    close(fd);
    return nullptr;
  }
  auto impl = std::make_unique<Impl>();
  impl->fd = fd;
  impl->has_peer = true;
  impl->peer = peer;
  return std::unique_ptr<UdpSocket>(new UdpSocket(std::move(impl)));
}

std::uint16_t UdpSocket::local_port() const { return impl_->local_port; }

SendStatus UdpSocket::send_with_status(const std::uint8_t* data, std::size_t length,
                                       std::string* error) {
  if (error != nullptr) {
    error->clear();
  }
  if (!impl_->has_peer) {
    if (error != nullptr) {
      *error = "socket has no configured peer";
    }
    return SendStatus::kError;
  }
  if (data == nullptr && length > 0) {
    if (error != nullptr) {
      *error = "send buffer is null";
    }
    return SendStatus::kError;
  }
  for (;;) {
    const ssize_t sent = sendto(impl_->fd, data, length, MSG_NOSIGNAL,
                                reinterpret_cast<const sockaddr*>(&impl_->peer),
                                sizeof(impl_->peer));
    if (sent >= 0) {
      if (static_cast<std::size_t>(sent) != length) {
        if (error != nullptr) {
          *error = "short sendto: wrote " + std::to_string(sent) + " of " +
                   std::to_string(length) + " bytes";
        }
        return SendStatus::kError;
      }
      return SendStatus::kOk;
    }
    const int saved = errno;
    if (saved == EINTR) {
      continue;
    }
    if (saved == EAGAIN || saved == EWOULDBLOCK) {
      return SendStatus::kWouldBlock;
    }
    if (saved == ENOBUFS) {
      if (error != nullptr) {
        *error = "sendto transient failure: " + errno_message(saved);
      }
      return SendStatus::kTransient;
    }
    if (error != nullptr) {
      *error = "sendto failed: " + errno_message(saved);
    }
    return SendStatus::kError;
  }
}

bool UdpSocket::send(const std::uint8_t* data, std::size_t length, std::string* error) {
  return send_with_status(data, length, error) == SendStatus::kOk;
}

IoStatus UdpSocket::recv(std::uint8_t* buffer, std::size_t capacity, std::size_t& received,
                         std::string* error) {
  if (error != nullptr) {
    error->clear();
  }
  if (capacity > 0 && buffer == nullptr) {
    if (error != nullptr) {
      *error = "receive buffer is null";
    }
    return IoStatus::kError;
  }
  iovec iov{};
  iov.iov_base = buffer;
  iov.iov_len = capacity;
  msghdr message{};
  message.msg_iov = &iov;
  message.msg_iovlen = 1;
  for (;;) {
    const ssize_t count = recvmsg(impl_->fd, &message, MSG_TRUNC);
    if (count >= 0) {
      received = static_cast<std::size_t>(count);
      return IoStatus::kOk;
    }
    const int saved = errno;
    if (saved == EINTR) {
      continue;
    }
    if (saved == EAGAIN || saved == EWOULDBLOCK) {
      return IoStatus::kWouldBlock;
    }
    if (error != nullptr) {
      *error = "recvmsg failed: " + errno_message(saved);
    }
    return IoStatus::kError;
  }
}

bool UdpSocket::wait_readable(int timeout_ms, std::string* error) {
  if (error != nullptr) {
    error->clear();
  }
  pollfd descriptor{};
  descriptor.fd = impl_->fd;
  descriptor.events = POLLIN;
  const int ready = poll(&descriptor, 1, timeout_ms);
  if (ready < 0) {
    const int saved = errno;
    if (saved == EINTR) {
      return false;
    }
    if (error != nullptr) {
      *error = "poll failed: " + errno_message(saved);
    }
    return false;
  }
  if (ready == 0) {
    return false;
  }
  return (descriptor.revents & (POLLIN | POLLERR | POLLHUP)) != 0;
}

bool UdpSocket::wait_writable(int timeout_ms, std::string* error) {
  if (error != nullptr) {
    error->clear();
  }
  pollfd descriptor{};
  descriptor.fd = impl_->fd;
  descriptor.events = POLLOUT;
  const int effective_timeout = timeout_ms <= 0 ? 0 : timeout_ms;
  int ready = -1;
  for (;;) {
    ready = poll(&descriptor, 1, effective_timeout);
    if (ready >= 0) {
      break;
    }
    const int saved = errno;
    if (saved == EINTR) {
      continue;
    }
    if (error != nullptr) {
      *error = "poll(POLLOUT) failed: " + errno_message(saved);
    }
    return false;
  }
  if (ready == 0) {
    return false;
  }
  const short revents = descriptor.revents;
  if ((revents & POLLNVAL) != 0) {
    if (error != nullptr) {
      *error = "poll(POLLOUT) reported an invalid socket descriptor";
    }
    return false;
  }
  if ((revents & (POLLERR | POLLHUP)) != 0) {
    if (error != nullptr) {
      *error = "poll(POLLOUT) reported socket error or hangup";
    }
    return false;
  }
  return (revents & POLLOUT) != 0;
}

}  // namespace jitterlab
