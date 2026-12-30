#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace jitterlab {

inline constexpr std::uint16_t kProtocolMagic = 0x4A4C;
inline constexpr std::uint8_t kProtocolVersion = 1;
inline constexpr std::size_t kHeaderSize = 24;
inline constexpr std::size_t kMaxPayload = 1428;
inline constexpr std::size_t kMaxDatagram = kHeaderSize + kMaxPayload;
inline constexpr std::size_t kMaxUdpDatagram = 65535;
inline constexpr std::size_t kNoPayloadSizeCheck = static_cast<std::size_t>(-1);

enum class ValidationError {
  kNone,
  kInvalidShort,
  kInvalidMagic,
  kInvalidVersion,
  kInvalidFlags,
  kInvalidOversized,
  kInvalidPayloadSize,
  kForeignSession,
};

const char* validation_error_name(ValidationError error);

struct PacketHeader {
  std::uint16_t magic = kProtocolMagic;
  std::uint8_t version = kProtocolVersion;
  std::uint8_t flags = 0;
  std::uint64_t session_id = 0;
  std::uint32_t sequence = 0;
  std::uint64_t tx_time_ns = 0;
};

void write_u16_be(std::uint8_t* out, std::uint16_t value);
void write_u32_be(std::uint8_t* out, std::uint32_t value);
void write_u64_be(std::uint8_t* out, std::uint64_t value);
std::uint16_t read_u16_be(const std::uint8_t* in);
std::uint32_t read_u32_be(const std::uint8_t* in);
std::uint64_t read_u64_be(const std::uint8_t* in);

std::array<std::uint8_t, kHeaderSize> encode_header(const PacketHeader& header);

// Validates structural rules and rejects a zero session id. Precedence, stopping at the first
// match: short, oversized, magic, version, flags, payload size, foreign session (a zero packet
// session is classified as foreign). For oversized datagrams, callers must have received the
// true length (see PROTOCOL.md §5).
ValidationError validate_packet(const std::uint8_t* data, std::size_t length,
                                std::size_t expected_payload_size = kNoPayloadSizeCheck);

// Parses header fields from a structurally valid datagram. Returns false and sets error on failure.
bool decode_header(const std::uint8_t* data, std::size_t length, PacketHeader& header,
                   ValidationError* error = nullptr);

// Full packet encode/decode. encode_packet throws std::invalid_argument for invalid fields,
// zero session_id, or payload > kMaxPayload. decode_packet validates structure first.
std::vector<std::uint8_t> encode_packet(const PacketHeader& header,
                                        const std::uint8_t* payload,
                                        std::size_t payload_size);
bool decode_packet(const std::uint8_t* data, std::size_t length, PacketHeader& header,
                   std::vector<std::uint8_t>& payload, ValidationError* error = nullptr);

// A zero packet session id is always foreign_session and is never latched. A zero accepted
// session id means no session has been latched yet, so any nonzero packet session is accepted;
// otherwise ids must match.
ValidationError validate_session(std::uint64_t packet_session_id,
                                 std::uint64_t accepted_session_id);

// Modular half-range sequence arithmetic (PROTOCOL.md §3).
std::int32_t seq_diff(std::uint32_t a, std::uint32_t b);
bool seq_before(std::uint32_t a, std::uint32_t b);
bool seq_after(std::uint32_t a, std::uint32_t b);

enum class ArrivalKind {
  kInOrderUnique,
  kOutOfOrderUnique,
  kDuplicate,
  kStaleOutsideWindow,
};

// Bounded active-window duplicate/reorder tracker. The default and maximum window is 2^24
// sequences. An optional expected_count restricts valid sequences to [0, expected_count);
// sequences outside that range are stale and never mutate the window.
class SequenceTracker {
 public:
  static constexpr std::uint32_t kDefaultWindowSize = 1u << 24;

  explicit SequenceTracker(std::uint32_t window_size = kDefaultWindowSize,
                           std::uint32_t expected_count = 0);
  ~SequenceTracker();
  SequenceTracker(SequenceTracker&&) noexcept;
  SequenceTracker& operator=(SequenceTracker&&) noexcept;
  SequenceTracker(const SequenceTracker&) = delete;
  SequenceTracker& operator=(const SequenceTracker&) = delete;

  // Classifies and records an arrival. Sequences outside the active window count as stale and
  // are never reported as duplicates.
  ArrivalKind observe(std::uint32_t sequence);

  bool empty() const;
  bool contains(std::uint32_t sequence) const;
  std::size_t tracked_count() const;
  std::uint32_t highest() const;
  std::uint32_t window_size() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace jitterlab
