#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "jitterlab/transport.hpp"

namespace jitterlab {

// Deterministic in-memory transport for runtime tests; never used by benchmark or loopback tests.
class FakeTransport final : public DatagramTransport {
 public:
  bool send(const std::uint8_t* data, std::size_t length, std::string* error) override {
    if (error != nullptr) {
      error->clear();
    }
    if (fail_send) {
      if (error != nullptr) {
        *error = "injected send failure";
      }
      return false;
    }
    sent.emplace_back(data, data + length);
    return true;
  }

  IoStatus recv(std::uint8_t* buffer, std::size_t capacity, std::size_t& received,
                std::string* error) override {
    if (error != nullptr) {
      error->clear();
    }
    if (!incoming.empty()) {
      const std::vector<std::uint8_t>& front = incoming.front();
      received = front.size();
      const std::size_t copy = front.size() < capacity ? front.size() : capacity;
      for (std::size_t i = 0; i < copy; ++i) {
        buffer[i] = front[i];
      }
      incoming.pop_front();
      return IoStatus::kOk;
    }
    if (!recv_errors.empty()) {
      const std::string message = recv_errors.front();
      recv_errors.pop_front();
      if (error != nullptr) {
        *error = message;
      }
      return IoStatus::kError;
    }
    return pending_status;
  }

  bool wait_readable(int /*timeout_ms*/, std::string* error) override {
    if (error != nullptr) {
      error->clear();
    }
    if (fail_poll) {
      if (error != nullptr) {
        *error = "injected poll failure";
      }
      return false;
    }
    return !incoming.empty();
  }

  bool fail_send = false;
  bool fail_poll = false;
  IoStatus pending_status = IoStatus::kWouldBlock;
  std::vector<std::vector<std::uint8_t>> sent;
  std::deque<std::vector<std::uint8_t>> incoming;
  std::deque<std::string> recv_errors;
};

}  // namespace jitterlab
