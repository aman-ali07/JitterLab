#include "jitterlab/runtime.hpp"

#include <sys/random.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <queue>
#include <string>
#include <thread>
#include <vector>

#include "jitterlab/clock.hpp"
#include "jitterlab/impairment.hpp"
#include "jitterlab/protocol.hpp"
#include "jitterlab/transport.hpp"

namespace jitterlab {
namespace {

struct PendingPacket {
  std::uint64_t due_ns = 0;
  std::uint32_t sequence = 0;
  std::uint64_t tx_time_ns = 0;
};

struct PendingGreater {
  bool operator()(const PendingPacket& a, const PendingPacket& b) const {
    if (a.due_ns != b.due_ns) {
      return a.due_ns > b.due_ns;
    }
    return a.sequence > b.sequence;
  }
};

bool random_nonzero_u64(std::uint64_t* value_out, std::string* error) {
  for (;;) {
    std::uint64_t value = 0;
    const ssize_t got = getrandom(&value, sizeof(value), 0);
    if (got < 0) {
      const int saved = errno;
      if (saved == EINTR) {
        continue;
      }
      if (error != nullptr) {
        *error = std::string("getrandom failed: ") + std::strerror(saved);
      }
      return false;
    }
    if (static_cast<std::size_t>(got) != sizeof(value)) {
      continue;
    }
    if (value == 0) {
      continue;
    }
    *value_out = value;
    return true;
  }
}

bool wait_until_ns(const Clock& clock, std::uint64_t target_ns,
                   const std::atomic<bool>* cancel) {
  for (;;) {
    if ((cancel != nullptr && cancel->load())) {
      return false;
    }
    const std::uint64_t now = clock.now_ns();
    if (now >= target_ns) {
      return true;
    }
    const std::uint64_t remaining = target_ns - now;
    const std::uint64_t chunk = std::min<std::uint64_t>(remaining, 5000000ULL);
    std::this_thread::sleep_for(std::chrono::nanoseconds(chunk));
  }
}

bool validate_sender_config(const SenderConfig& config, std::string* error) {
  auto fail = [&](const std::string& message) {
    if (error != nullptr) {
      *error = message;
    }
    return false;
  };
  if (error != nullptr) {
    error->clear();
  }
  if (config.host.empty()) {
    return fail("host must not be empty");
  }
  if (config.port == 0) {
    return fail("port must be nonzero");
  }
  if (config.payload_bytes > kMaxPayload) {
    return fail("payload_bytes must be in [0, 1428]");
  }
  if (config.session_id.has_value() && *config.session_id == 0) {
    return fail("session_id must be nonzero");
  }
  std::string impairment_error;
  if (!validate_impairment(config.impairment, &impairment_error)) {
    return fail("invalid impairment: " + impairment_error);
  }
  if (config.duration_s.has_value()) {
    if (*config.duration_s < 1 || *config.duration_s > 600) {
      return fail("duration_s must be in [1, 600]");
    }
    const std::uint64_t offered =
        static_cast<std::uint64_t>(config.impairment.rate_pps) *
        static_cast<std::uint64_t>(*config.duration_s);
    std::string offer_error;
    if (!validate_offer_count(offered, &offer_error)) {
      return fail("invalid offer count: " + offer_error);
    }
  } else if (config.impairment.reorder_bp > 0) {
    return fail("reorder requires a finite --duration");
  }
  return true;
}

__extension__ typedef unsigned __int128 u128;

std::optional<double> lateness_mean_rational(u128 sum_ns, std::uint64_t attempts) {
  if (attempts == 0) {
    return std::nullopt;
  }
  // Exact mean rounded half away from zero to 6 decimal places.
  const u128 scaled_numerator = sum_ns * 1000000u;
  u128 scaled = scaled_numerator / attempts;
  const u128 remainder = scaled_numerator % attempts;
  if (remainder * 2u >= attempts) {
    ++scaled;
  }
  if (scaled == 0) {
    return 0.0;
  }
  return static_cast<double>(scaled) / 1000000.0;
}

}  // namespace

SenderRun run_sender(const SenderConfig& config, const std::atomic<bool>* cancel,
                     UdpSocket* raw_socket) {
  SenderRun run;
  std::string config_error;
  if (!validate_sender_config(config, &config_error)) {
    run.runtime_error = true;
    run.error = "invalid sender config: " + config_error;
    return run;
  }

  std::uint64_t session_id = 0;
  if (config.session_id.has_value()) {
    session_id = *config.session_id;
  } else {
    std::string random_error;
    if (!random_nonzero_u64(&session_id, &random_error)) {
      run.runtime_error = true;
      run.error = random_error;
      return run;
    }
  }

  std::unique_ptr<UdpSocket> owned_socket;
  UdpSocket* socket = raw_socket;
  if (socket == nullptr) {
    std::string socket_error;
    owned_socket = UdpSocket::sender_ipv4(config.host, config.port, &socket_error);
    if (owned_socket == nullptr) {
      run.runtime_error = true;
      run.error = "sender socket: " + socket_error;
      return run;
    }
    socket = owned_socket.get();
  }

  SystemClock clock;
  const ImpairmentParams params = config.impairment;
  const bool finite = config.duration_s.has_value();
  const std::uint64_t offered_count =
      finite ? static_cast<std::uint64_t>(params.rate_pps) *
                   static_cast<std::uint64_t>(*config.duration_s)
             : 0;

  // Plan before capturing the epoch so planning time never makes the first offers late.
  ImpairmentPlan plan;
  if (finite) {
    try {
      plan = build_plan(params, offered_count);
    } catch (const std::exception& exception) {
      run.runtime_error = true;
      run.error = std::string("impairment plan: ") + exception.what();
      return run;
    }
    run.summary.planned_reorder_pairs = plan.reorder_pairs.size();
    run.summary.planned_reorder_eligible_pairs = plan.surviving / 2;
  } else {
    // Streaming runs have no finite plan; reorder is rejected by config validation.
    run.summary.planned_reorder_eligible_pairs = 0;
    run.summary.planned_reorder_pairs = 0;
  }

  // Derived drain deadline for finite runs: all surviving packets must be released by
  // start + max due offset + 5 s; otherwise the run reports a runtime error rather than hang.
  constexpr std::uint64_t kSenderDrainMarginNs = 5000000000ULL;
  std::uint64_t max_due_offset_ns = 0;
  if (finite) {
    bool have_survivor = false;
    for (const PlannedPacket& planned : plan.packets) {
      if (planned.survives()) {
        max_due_offset_ns = std::max(max_due_offset_ns, planned.due_offset_ns);
        have_survivor = true;
      }
    }
    if (!have_survivor && !plan.packets.empty()) {
      max_due_offset_ns = plan.packets.back().slot_offset_ns;
    }
  }

  std::uint64_t burst_remaining = 0;
  bool have_pending_survivor = false;
  PendingPacket pending_survivor;

  bool runtime_error = false;
  std::string error;
  bool interrupted = false;
  u128 lateness_sum = 0;
  std::uint64_t sender_deadline_ns = 0;

  try {
    std::vector<std::uint8_t> packet_buffer(kHeaderSize + config.payload_bytes);
    std::priority_queue<PendingPacket, std::vector<PendingPacket>, PendingGreater> heap;

    auto send_pending = [&](const PendingPacket& pending) {
      PacketHeader header;
      header.magic = kProtocolMagic;
      header.version = kProtocolVersion;
      header.flags = 0;
      header.session_id = session_id;
      header.sequence = pending.sequence;
      header.tx_time_ns = pending.tx_time_ns;
      const std::array<std::uint8_t, kHeaderSize> encoded = encode_header(header);
      std::copy(encoded.begin(), encoded.end(), packet_buffer.begin());
      for (std::size_t i = 0; i < config.payload_bytes; ++i) {
        packet_buffer[kHeaderSize + i] =
            static_cast<std::uint8_t>((pending.sequence + i) & 0xFFu);
      }

      // Retry EAGAIN without counting an attempt; each real attempt measures
      // lateness at its own send point (IMPAIRMENT §1 t_send).
      for (;;) {
        if ((cancel != nullptr && cancel->load())) {
          interrupted = true;
          return;
        }
        const std::uint64_t send_time = clock.now_ns();
        std::string send_error;
        const SendStatus status =
            socket->send_with_status(packet_buffer.data(), packet_buffer.size(), &send_error);
        if (status == SendStatus::kWouldBlock) {
          std::string wait_error;
          const bool writable = socket->wait_writable(5, &wait_error);
          if (!wait_error.empty()) {
            runtime_error = true;
            if (error.empty()) {
              error = "sendto wait: " + wait_error;
            }
            return;
          }
          // Timeout/EINTR (not writable, no error) or writable: retry the send;
          // cancel is rechecked at the top of the loop.
          (void)writable;
          continue;
        }

        const std::uint64_t lateness =
            send_time > pending.due_ns ? send_time - pending.due_ns : 0;
        if (lateness > 0) {
          ++run.summary.scheduler_late_sends;
          lateness_sum += static_cast<u128>(lateness);
          if (!run.summary.scheduler_lateness_max_ns.has_value() ||
              lateness > *run.summary.scheduler_lateness_max_ns) {
            run.summary.scheduler_lateness_max_ns = lateness;
          }
        }

        ++run.summary.send_attempts;
        if (status == SendStatus::kOk) {
          ++run.summary.sent_ok;
          return;
        }
        if (status == SendStatus::kTransient) {
          // Transient backpressure (e.g. ENOBUFS) is counted and the run continues.
          ++run.summary.send_errors;
          return;
        }
        ++run.summary.send_errors;
        runtime_error = true;
        if (error.empty()) {
          error = "sendto: " + send_error;
        }
        return;
      }
    };

    auto push_survivor = [&](const PendingPacket& packet) {
      if (params.reorder_bp == 0) {
        heap.push(packet);
        return;
      }
      if (!have_pending_survivor) {
        pending_survivor = packet;
        have_pending_survivor = true;
        return;
      }
      PendingPacket first = pending_survivor;
      const PendingPacket second = packet;
      const std::uint64_t reorder_draw =
          draw(params.seed, Purpose::kReorder, first.sequence);
      if (reorder_draw % 10000ULL < params.reorder_bp) {
        first.due_ns = std::max(first.due_ns, second.due_ns) + 1ULL;
      }
      heap.push(first);
      heap.push(second);
      have_pending_survivor = false;
    };

    // The epoch is captured immediately before scheduling; plan offsets stay relative.
    const std::uint64_t start_ns = clock.now_ns();
    sender_deadline_ns =
        finite ? start_ns + max_due_offset_ns + kSenderDrainMarginNs : 0;
    std::uint64_t next_index = 0;
    for (;;) {
      if ((cancel != nullptr && cancel->load())) {
        interrupted = true;
        break;
      }
      if (finite && clock.now_ns() > sender_deadline_ns) {
        runtime_error = true;
        if (error.empty()) {
          error = "sender drain deadline exceeded";
        }
        break;
      }
      std::uint64_t now = clock.now_ns();
      const bool have_offer = finite ? (next_index < offered_count) : true;
      if (have_offer) {
        const std::uint64_t slot =
            finite
                ? start_ns +
                      plan.packets[static_cast<std::size_t>(next_index)].slot_offset_ns
                : offer_slot_ns(start_ns, next_index, params.rate_pps);
        // Offers at or before now are constructed before draining due packets. At equal
        // timestamps this preserves planned release order: an inverted pair member is
        // offered at its slot before the earlier member's delayed due time is drained.
        if (slot <= now) {
          if (finite) {
            const PlannedPacket& planned =
                plan.packets[static_cast<std::size_t>(next_index)];
            ++run.summary.offered;
            if (planned.drop == DropKind::kLoss) {
              ++run.summary.planned_loss_drops;
            } else if (planned.drop == DropKind::kBurst) {
              ++run.summary.planned_burst_drops;
            } else {
              PendingPacket packet;
              packet.due_ns = start_ns + planned.due_offset_ns;
              packet.sequence = planned.sequence;
              packet.tx_time_ns = clock.now_ns();
              heap.push(packet);
            }
          } else {
            const std::uint32_t sequence =
                static_cast<std::uint32_t>(next_index & 0xFFFFFFFFULL);
            DropKind drop = DropKind::kNone;
            if (burst_remaining > 0) {
              drop = DropKind::kBurst;
              --burst_remaining;
            } else if (draw(params.seed, Purpose::kBurst, next_index) % 10000ULL <
                       params.burst_loss_bp) {
              drop = DropKind::kBurst;
              burst_remaining = params.burst_length > 0 ? params.burst_length - 1 : 0;
            } else if (draw(params.seed, Purpose::kLoss, next_index) % 10000ULL <
                       params.loss_bp) {
              drop = DropKind::kLoss;
            }
            ++run.summary.offered;
            if (drop == DropKind::kLoss) {
              ++run.summary.planned_loss_drops;
            } else if (drop == DropKind::kBurst) {
              ++run.summary.planned_burst_drops;
            } else {
              const std::uint64_t jitter_offset =
                  params.jitter_ns == 0
                      ? 0
                      : draw(params.seed, Purpose::kJitter, next_index) %
                            (params.jitter_ns + 1ULL);
              PendingPacket packet;
              packet.sequence = sequence;
              packet.tx_time_ns = clock.now_ns();
              packet.due_ns = offer_slot_ns(start_ns, next_index, params.rate_pps) +
                              params.delay_ns + jitter_offset;
              push_survivor(packet);
            }
          }
          ++next_index;
          continue;
        }
      }

      now = clock.now_ns();
      while (!heap.empty() && heap.top().due_ns <= now) {
        const PendingPacket pending = heap.top();
        heap.pop();
        send_pending(pending);
        if (runtime_error || interrupted) {
          break;
        }
        now = clock.now_ns();
      }
      if (runtime_error || interrupted) {
        break;
      }
      if (!have_offer && heap.empty()) {
        break;
      }

      std::uint64_t target = 0;
      if (have_offer) {
        const std::uint64_t slot =
            finite
                ? start_ns +
                      plan.packets[static_cast<std::size_t>(next_index)].slot_offset_ns
                : offer_slot_ns(start_ns, next_index, params.rate_pps);
        target = (!heap.empty() && heap.top().due_ns < slot) ? heap.top().due_ns : slot;
      } else {
        target = heap.top().due_ns;
      }
      if (!wait_until_ns(clock, target, cancel)) {
        interrupted = true;
        break;
      }
    }
  } catch (const std::exception& exception) {
    runtime_error = true;
    if (error.empty()) {
      error = exception.what();
    }
  }

  if (!runtime_error && !interrupted && finite && clock.now_ns() > sender_deadline_ns) {
    runtime_error = true;
    error = "sender drain deadline exceeded";
  }

  run.summary.session_id = session_id;
  run.summary.scheduler_lateness_mean_ns =
      lateness_mean_rational(lateness_sum, run.summary.send_attempts);
  if (run.summary.send_attempts == 0) {
    run.summary.scheduler_lateness_max_ns.reset();
  } else if (!run.summary.scheduler_lateness_max_ns.has_value()) {
    run.summary.scheduler_lateness_max_ns = 0;
  }

  if (runtime_error) {
    run.runtime_error = true;
    run.error = error;
    run.ok = false;
  } else if (interrupted) {
    run.interrupted = true;
    run.ok = !finite;
  } else {
    run.ok = true;
  }
  return run;
}

}  // namespace jitterlab
