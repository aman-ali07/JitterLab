#include "jitterlab/protocol.hpp"

#include <algorithm>
#include <stdexcept>

namespace jitterlab {
namespace {

constexpr std::size_t kMagicOffset = 0;
constexpr std::size_t kVersionOffset = 2;
constexpr std::size_t kFlagsOffset = 3;
constexpr std::size_t kSessionOffset = 4;
constexpr std::size_t kSequenceOffset = 12;
constexpr std::size_t kTxTimeOffset = 16;

PacketHeader parse_header_fields(const std::uint8_t* data) {
  PacketHeader header;
  header.magic = read_u16_be(data + kMagicOffset);
  header.version = data[kVersionOffset];
  header.flags = data[kFlagsOffset];
  header.session_id = read_u64_be(data + kSessionOffset);
  header.sequence = read_u32_be(data + kSequenceOffset);
  header.tx_time_ns = read_u64_be(data + kTxTimeOffset);
  return header;
}

void validate_outgoing_header(const PacketHeader& header) {
  if (header.magic != kProtocolMagic) {
    throw std::invalid_argument("invalid packet magic");
  }
  if (header.version != kProtocolVersion) {
    throw std::invalid_argument("invalid protocol version");
  }
  if (header.flags != 0) {
    throw std::invalid_argument("flags must be zero in v1");
  }
  if (header.session_id == 0) {
    throw std::invalid_argument("session_id must be nonzero");
  }
}

}  // namespace

const char* validation_error_name(ValidationError error) {
  switch (error) {
    case ValidationError::kNone:
      return "none";
    case ValidationError::kInvalidShort:
      return "invalid_short";
    case ValidationError::kInvalidMagic:
      return "invalid_magic";
    case ValidationError::kInvalidVersion:
      return "invalid_version";
    case ValidationError::kInvalidFlags:
      return "invalid_flags";
    case ValidationError::kInvalidOversized:
      return "invalid_oversized";
    case ValidationError::kInvalidPayloadSize:
      return "invalid_payload_size";
    case ValidationError::kForeignSession:
      return "foreign_session";
  }
  return "unknown";
}

void write_u16_be(std::uint8_t* out, std::uint16_t value) {
  out[0] = static_cast<std::uint8_t>(value >> 8);
  out[1] = static_cast<std::uint8_t>(value & 0xFFu);
}

void write_u32_be(std::uint8_t* out, std::uint32_t value) {
  out[0] = static_cast<std::uint8_t>(value >> 24);
  out[1] = static_cast<std::uint8_t>((value >> 16) & 0xFFu);
  out[2] = static_cast<std::uint8_t>((value >> 8) & 0xFFu);
  out[3] = static_cast<std::uint8_t>(value & 0xFFu);
}

void write_u64_be(std::uint8_t* out, std::uint64_t value) {
  for (std::size_t i = 0; i < 8; ++i) {
    out[i] = static_cast<std::uint8_t>((value >> (56 - 8 * i)) & 0xFFu);
  }
}

std::uint16_t read_u16_be(const std::uint8_t* in) {
  return static_cast<std::uint16_t>((static_cast<std::uint16_t>(in[0]) << 8) |
                                    static_cast<std::uint16_t>(in[1]));
}

std::uint32_t read_u32_be(const std::uint8_t* in) {
  return (static_cast<std::uint32_t>(in[0]) << 24) |
         (static_cast<std::uint32_t>(in[1]) << 16) |
         (static_cast<std::uint32_t>(in[2]) << 8) |
         static_cast<std::uint32_t>(in[3]);
}

std::uint64_t read_u64_be(const std::uint8_t* in) {
  std::uint64_t value = 0;
  for (std::size_t i = 0; i < 8; ++i) {
    value = (value << 8) | static_cast<std::uint64_t>(in[i]);
  }
  return value;
}

std::array<std::uint8_t, kHeaderSize> encode_header(const PacketHeader& header) {
  std::array<std::uint8_t, kHeaderSize> out{};
  write_u16_be(out.data() + kMagicOffset, header.magic);
  out[kVersionOffset] = header.version;
  out[kFlagsOffset] = header.flags;
  write_u64_be(out.data() + kSessionOffset, header.session_id);
  write_u32_be(out.data() + kSequenceOffset, header.sequence);
  write_u64_be(out.data() + kTxTimeOffset, header.tx_time_ns);
  return out;
}

// Precedence: length checks first (short, then oversized) so an oversized datagram with a
// corrupted header is still counted as oversized, then structural header fields in wire
// order (magic, version, flags), then the optional payload-size constraint, and finally
// the zero session classification (a structurally valid packet with a zero session is
// foreign, never a structural invalid).
ValidationError validate_packet(const std::uint8_t* data, std::size_t length,
                                std::size_t expected_payload_size) {
  if (data == nullptr || length < kHeaderSize) {
    return ValidationError::kInvalidShort;
  }
  if (length > kMaxDatagram) {
    return ValidationError::kInvalidOversized;
  }
  if (read_u16_be(data + kMagicOffset) != kProtocolMagic) {
    return ValidationError::kInvalidMagic;
  }
  if (data[kVersionOffset] != kProtocolVersion) {
    return ValidationError::kInvalidVersion;
  }
  if (data[kFlagsOffset] != 0) {
    return ValidationError::kInvalidFlags;
  }
  if (expected_payload_size != kNoPayloadSizeCheck &&
      length - kHeaderSize != expected_payload_size) {
    return ValidationError::kInvalidPayloadSize;
  }
  if (read_u64_be(data + kSessionOffset) == 0) {
    return ValidationError::kForeignSession;
  }
  return ValidationError::kNone;
}

bool decode_header(const std::uint8_t* data, std::size_t length, PacketHeader& header,
                   ValidationError* error) {
  const ValidationError validation = validate_packet(data, length);
  if (validation != ValidationError::kNone) {
    if (error != nullptr) {
      *error = validation;
    }
    return false;
  }
  header = parse_header_fields(data);
  if (error != nullptr) {
    *error = ValidationError::kNone;
  }
  return true;
}

std::vector<std::uint8_t> encode_packet(const PacketHeader& header,
                                        const std::uint8_t* payload,
                                        std::size_t payload_size) {
  validate_outgoing_header(header);
  if (payload_size > kMaxPayload) {
    throw std::invalid_argument("payload exceeds kMaxPayload");
  }
  if (payload_size != 0 && payload == nullptr) {
    throw std::invalid_argument("payload is null");
  }

  const std::array<std::uint8_t, kHeaderSize> encoded_header = encode_header(header);
  std::vector<std::uint8_t> packet;
  packet.reserve(kHeaderSize + payload_size);
  packet.insert(packet.end(), encoded_header.begin(), encoded_header.end());
  if (payload_size != 0) {
    packet.insert(packet.end(), payload, payload + payload_size);
  }
  return packet;
}

bool decode_packet(const std::uint8_t* data, std::size_t length, PacketHeader& header,
                   std::vector<std::uint8_t>& payload, ValidationError* error) {
  const ValidationError validation = validate_packet(data, length);
  if (validation != ValidationError::kNone) {
    if (error != nullptr) {
      *error = validation;
    }
    return false;
  }
  header = parse_header_fields(data);
  payload.assign(data + kHeaderSize, data + length);
  if (error != nullptr) {
    *error = ValidationError::kNone;
  }
  return true;
}

ValidationError validate_session(std::uint64_t packet_session_id,
                                 std::uint64_t accepted_session_id) {
  if (packet_session_id == 0) {
    return ValidationError::kForeignSession;
  }
  if (accepted_session_id == 0 || packet_session_id == accepted_session_id) {
    return ValidationError::kNone;
  }
  return ValidationError::kForeignSession;
}

std::int32_t seq_diff(std::uint32_t a, std::uint32_t b) {
  constexpr std::int64_t kTwoPow32 = 0x100000000LL;
  constexpr std::int64_t kHalfRange = 0x80000000LL;
  // Exact signed algebra keeps the result in [-2^31, 2^31 - 1] before a plain in-range
  // narrowing, with no implementation-defined conversions.
  std::int64_t delta = static_cast<std::int64_t>(a) - static_cast<std::int64_t>(b);
  if (delta >= kHalfRange) {
    delta -= kTwoPow32;
  } else if (delta < -kHalfRange) {
    delta += kTwoPow32;
  }
  return static_cast<std::int32_t>(delta);
}

bool seq_before(std::uint32_t a, std::uint32_t b) {
  return a != b && seq_diff(b, a) > 0;
}

bool seq_after(std::uint32_t a, std::uint32_t b) {
  return a != b && seq_diff(a, b) > 0;
}

struct SequenceTracker::Impl {
  Impl(std::uint32_t size, std::uint32_t expected)
      : window_size(size),
        expected_count(expected),
        bits((static_cast<std::size_t>(size) + 63u) / 64u, 0) {}

  bool in_expected_range(std::uint32_t sequence) const {
    return expected_count == 0 || sequence < expected_count;
  }

  bool slot_is_set(std::size_t slot) const {
    return ((bits[slot >> 6] >> (slot & 63u)) & 1ULL) != 0;
  }

  void set_slot(std::size_t slot) {
    bits[slot >> 6] |= (std::uint64_t{1} << (slot & 63u));
  }

  void clear_slot(std::size_t slot) {
    bits[slot >> 6] &= ~(std::uint64_t{1} << (slot & 63u));
  }

  std::size_t slot_of(std::uint32_t sequence) const {
    return static_cast<std::size_t>(sequence % window_size);
  }

  void advance_highest(std::uint32_t new_highest, std::uint32_t delta) {
    if (delta >= window_size) {
      std::fill(bits.begin(), bits.end(), std::uint64_t{0});
      count = 0;
    } else {
      // Sequences leaving the active window are the `delta` oldest entries, starting
      // immediately after the previous highest sequence.
      std::size_t slot = slot_of(highest + 1u);
      for (std::uint32_t i = 0; i < delta; ++i) {
        if (slot_is_set(slot)) {
          clear_slot(slot);
          --count;
        }
        ++slot;
        if (slot == window_size) {
          slot = 0;
        }
      }
    }
    highest = new_highest;
    set_slot(slot_of(new_highest));
    ++count;
    empty = false;
  }

  std::uint32_t window_size;
  std::uint32_t expected_count;
  bool empty = true;
  std::uint32_t highest = 0;
  std::size_t count = 0;
  std::vector<std::uint64_t> bits;
};

SequenceTracker::~SequenceTracker() = default;
SequenceTracker::SequenceTracker(SequenceTracker&&) noexcept = default;
SequenceTracker& SequenceTracker::operator=(SequenceTracker&&) noexcept = default;

SequenceTracker::SequenceTracker(std::uint32_t window_size,
                                 std::uint32_t expected_count) {
  if (window_size == 0) {
    throw std::invalid_argument("window_size must be nonzero");
  }
  if (window_size > kDefaultWindowSize) {
    throw std::invalid_argument("window_size must not exceed 2^24");
  }
  impl_ = std::make_unique<Impl>(window_size, expected_count);
}

ArrivalKind SequenceTracker::observe(std::uint32_t sequence) {
  // Out-of-range and window-staleness checks take precedence over duplicate bits and must
  // never mutate state.
  if (!impl_->in_expected_range(sequence)) {
    return ArrivalKind::kStaleOutsideWindow;
  }
  if (impl_->empty) {
    impl_->empty = false;
    impl_->highest = sequence;
    impl_->count = 1;
    impl_->set_slot(impl_->slot_of(sequence));
    return ArrivalKind::kInOrderUnique;
  }
  if (sequence == impl_->highest) {
    return ArrivalKind::kDuplicate;
  }
  if (seq_after(sequence, impl_->highest)) {
    const std::uint32_t delta =
        static_cast<std::uint32_t>(seq_diff(sequence, impl_->highest));
    impl_->advance_highest(sequence, delta);
    return ArrivalKind::kInOrderUnique;
  }

  const std::int32_t behind = seq_diff(impl_->highest, sequence);
  // A non-positive distance is half-range ambiguous or ahead; only a positive distance
  // smaller than the window is inside the active window.
  if (behind <= 0 || static_cast<std::uint32_t>(behind) >= impl_->window_size) {
    return ArrivalKind::kStaleOutsideWindow;
  }
  const std::size_t slot = impl_->slot_of(sequence);
  if (impl_->slot_is_set(slot)) {
    return ArrivalKind::kDuplicate;
  }
  impl_->set_slot(slot);
  ++impl_->count;
  return ArrivalKind::kOutOfOrderUnique;
}

bool SequenceTracker::empty() const {
  return impl_->empty;
}

bool SequenceTracker::contains(std::uint32_t sequence) const {
  if (!impl_->in_expected_range(sequence) || impl_->empty) {
    return false;
  }
  const std::int32_t behind = seq_diff(impl_->highest, sequence);
  if (behind < 0 || static_cast<std::uint32_t>(behind) >= impl_->window_size) {
    return false;
  }
  return impl_->slot_is_set(impl_->slot_of(sequence));
}

std::size_t SequenceTracker::tracked_count() const {
  return impl_->count;
}

std::uint32_t SequenceTracker::highest() const {
  return impl_->highest;
}

std::uint32_t SequenceTracker::window_size() const {
  return impl_->window_size;
}

}  // namespace jitterlab
