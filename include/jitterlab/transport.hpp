#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace jitterlab {

enum class IoStatus {
  kOk,
  kWouldBlock,
  kInterrupted,
  kError,
};

// Outcome of a single nonblocking datagram send. kWouldBlock and kTransient are retryable;
// kError is terminal. kTransient (ENOBUFS) may carry a diagnostic message.
enum class SendStatus {
  kOk,
  kWouldBlock,
  kTransient,
  kError,
};

// Small transport seam (ARCHITECTURE.md §8). Production implementation: UdpSocket.
class DatagramTransport {
 public:
  virtual ~DatagramTransport() = default;

  // Sends one datagram to the configured peer. Returns false and fills error on failure.
  virtual bool send(const std::uint8_t* data, std::size_t length, std::string* error) = 0;

  // Nonblocking receive. On kOk, received is the true datagram length (which may exceed capacity;
  // only the first capacity bytes are stored). On kWouldBlock/kInterrupted, received is unchanged.
  // On kError, error describes the failure. EINTR and EAGAIN are control flow, not errors.
  virtual IoStatus recv(std::uint8_t* buffer, std::size_t capacity, std::size_t& received,
                        std::string* error) = 0;

  // Waits up to timeout_ms for readability. Returns false on poll error or EINTR (error set only
  // for a real error; EINTR is reported through error == nullptr/empty). Callers recheck stop flags.
  virtual bool wait_readable(int timeout_ms, std::string* error) = 0;
};

// Nonblocking IPv4 UDP socket. A worker thread owns the socket for its entire lifetime; the
// destructor closes it only after that worker has joined.
class UdpSocket final : public DatagramTransport {
 public:
  ~UdpSocket() override;

  UdpSocket(const UdpSocket&) = delete;
  UdpSocket& operator=(const UdpSocket&) = delete;

  // Binds a nonblocking IPv4 UDP socket to host:port (port 0 requests an ephemeral port).
  static std::unique_ptr<UdpSocket> bind_ipv4(const std::string& host, std::uint16_t port,
                                              std::string* error);

  // Creates a nonblocking IPv4 UDP socket with a fixed peer for send().
  static std::unique_ptr<UdpSocket> sender_ipv4(const std::string& host, std::uint16_t port,
                                                std::string* error);

  std::uint16_t local_port() const;

  bool send(const std::uint8_t* data, std::size_t length, std::string* error) override;
  // Distinguishes retryable send outcomes: EINTR is retried internally; EAGAIN/EWOULDBLOCK =>
  // kWouldBlock; ENOBUFS => kTransient (error set for diagnostics); short send or other errno =>
  // kError. Sends with MSG_NOSIGNAL.
  SendStatus send_with_status(const std::uint8_t* data, std::size_t length,
                              std::string* error = nullptr);
  IoStatus recv(std::uint8_t* buffer, std::size_t capacity, std::size_t& received,
                std::string* error) override;
  bool wait_readable(int timeout_ms, std::string* error) override;
  // Waits up to timeout_ms (<= 0 polls immediately) for POLLOUT, retrying EINTR. True when
  // writable; false on timeout (error empty), poll failure, or POLLERR/POLLHUP/POLLNVAL (error set).
  bool wait_writable(int timeout_ms, std::string* error = nullptr);

 private:
  struct Impl;
  explicit UdpSocket(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

}  // namespace jitterlab
