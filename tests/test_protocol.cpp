#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "jitterlab/protocol.hpp"

namespace {

using jitterlab::PacketHeader;
using jitterlab::ValidationError;

PacketHeader sample_header() {
  PacketHeader header;
  header.session_id = 0x0102030405060708ULL;
  header.sequence = 42;
  header.tx_time_ns = 1000;
  return header;
}

}  // namespace

TEST(Protocol, EncodeGoldenVector) {
  const std::array<std::uint8_t, 26> expected = {
      0x4a, 0x4c, 0x01, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05,
      0x06, 0x07, 0x08, 0x00, 0x00, 0x00, 0x2a, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x03, 0xe8, 0x68, 0x69};

  const PacketHeader header = sample_header();
  const std::uint8_t payload[] = {0x68, 0x69};

  const std::vector<std::uint8_t> packet =
      jitterlab::encode_packet(header, payload, sizeof(payload));
  EXPECT_EQ(packet, std::vector<std::uint8_t>(expected.begin(), expected.end()));

  const std::array<std::uint8_t, jitterlab::kHeaderSize> wire_header =
      jitterlab::encode_header(header);
  EXPECT_TRUE(std::equal(wire_header.begin(), wire_header.end(), expected.begin()));

  PacketHeader decoded;
  std::vector<std::uint8_t> decoded_payload;
  ValidationError error = ValidationError::kInvalidMagic;
  ASSERT_TRUE(jitterlab::decode_packet(packet.data(), packet.size(), decoded,
                                       decoded_payload, &error));
  EXPECT_EQ(error, ValidationError::kNone);
  EXPECT_EQ(decoded.magic, 0x4A4C);
  EXPECT_EQ(decoded.version, 1);
  EXPECT_EQ(decoded.flags, 0);
  EXPECT_EQ(decoded.session_id, 0x0102030405060708ULL);
  EXPECT_EQ(decoded.sequence, 42u);
  EXPECT_EQ(decoded.tx_time_ns, 1000u);
  EXPECT_EQ(decoded_payload, std::vector<std::uint8_t>({0x68, 0x69}));
}

TEST(Protocol, RoundTripHeaderFields) {
  const std::vector<PacketHeader> headers = {
      PacketHeader{},
      PacketHeader{0x4A4C, 1, 0, 1, 0, 0},
      PacketHeader{0x4A4C, 1, 0, std::numeric_limits<std::uint64_t>::max(),
                   std::numeric_limits<std::uint32_t>::max(),
                   std::numeric_limits<std::uint64_t>::max()},
      PacketHeader{0x4A4C, 1, 0, 0x8000000000000000ULL, 0x80000000u, 0x0123456789ABCDEFULL},
  };
  const std::vector<std::size_t> payload_sizes = {0, 1, 17};

  for (const PacketHeader& header : headers) {
    SCOPED_TRACE(header.session_id);
    if (header.session_id == 0) {
      // Wire encoding has no field validation, but every decode must reject a zero session
      // and encode_packet must refuse to build one.
      const std::array<std::uint8_t, jitterlab::kHeaderSize> wire =
          jitterlab::encode_header(header);
      PacketHeader rejected;
      ValidationError error = ValidationError::kNone;
      EXPECT_FALSE(jitterlab::decode_header(wire.data(), wire.size(), rejected, &error));
      // never-seen-red: zero session is classified as foreign, not a structural invalid.
      EXPECT_EQ(error, ValidationError::kForeignSession);
      EXPECT_THROW(jitterlab::encode_packet(header, nullptr, 0), std::invalid_argument);
      continue;
    }
    const PacketHeader& encodable = header;

    const std::array<std::uint8_t, jitterlab::kHeaderSize> wire =
        jitterlab::encode_header(encodable);
    PacketHeader from_header;
    ValidationError error = ValidationError::kInvalidMagic;
    ASSERT_TRUE(jitterlab::decode_header(wire.data(), wire.size(), from_header, &error));
    EXPECT_EQ(error, ValidationError::kNone);
    EXPECT_EQ(from_header.magic, encodable.magic);
    EXPECT_EQ(from_header.version, encodable.version);
    EXPECT_EQ(from_header.flags, encodable.flags);
    EXPECT_EQ(from_header.session_id, encodable.session_id);
    EXPECT_EQ(from_header.sequence, encodable.sequence);
    EXPECT_EQ(from_header.tx_time_ns, encodable.tx_time_ns);

    for (const std::size_t payload_size : payload_sizes) {
      std::vector<std::uint8_t> payload(payload_size);
      for (std::size_t i = 0; i < payload_size; ++i) {
        payload[i] = static_cast<std::uint8_t>(i + 1);
      }
      const std::vector<std::uint8_t> packet =
          jitterlab::encode_packet(encodable, payload.data(), payload.size());
      EXPECT_EQ(packet.size(), jitterlab::kHeaderSize + payload_size);

      PacketHeader decoded;
      std::vector<std::uint8_t> decoded_payload;
      ASSERT_TRUE(jitterlab::decode_packet(packet.data(), packet.size(), decoded,
                                           decoded_payload, &error));
      EXPECT_EQ(error, ValidationError::kNone);
      EXPECT_EQ(decoded.magic, encodable.magic);
      EXPECT_EQ(decoded.version, encodable.version);
      EXPECT_EQ(decoded.flags, encodable.flags);
      EXPECT_EQ(decoded.session_id, encodable.session_id);
      EXPECT_EQ(decoded.sequence, encodable.sequence);
      EXPECT_EQ(decoded.tx_time_ns, encodable.tx_time_ns);
      EXPECT_EQ(decoded_payload, payload);
    }
  }
}

TEST(Protocol, PayloadSizeLimits) {
  const PacketHeader header = sample_header();

  const std::vector<std::uint8_t> empty_payload;
  const std::vector<std::uint8_t> zero_packet =
      jitterlab::encode_packet(header, nullptr, 0);
  EXPECT_EQ(zero_packet.size(), jitterlab::kHeaderSize);
  EXPECT_EQ(jitterlab::validate_packet(zero_packet.data(), zero_packet.size()),
            ValidationError::kNone);
  EXPECT_EQ(jitterlab::validate_packet(zero_packet.data(), zero_packet.size(), 0),
            ValidationError::kNone);
  EXPECT_EQ(jitterlab::validate_packet(zero_packet.data(), zero_packet.size(), 1),
            ValidationError::kInvalidPayloadSize);
  {
    PacketHeader decoded;
    std::vector<std::uint8_t> decoded_payload;
    ASSERT_TRUE(jitterlab::decode_packet(zero_packet.data(), zero_packet.size(), decoded,
                                         decoded_payload));
    EXPECT_EQ(decoded_payload, empty_payload);
  }

  std::vector<std::uint8_t> max_payload(jitterlab::kMaxPayload);
  for (std::size_t i = 0; i < max_payload.size(); ++i) {
    max_payload[i] = static_cast<std::uint8_t>(i & 0xFFu);
  }
  const std::vector<std::uint8_t> max_packet =
      jitterlab::encode_packet(header, max_payload.data(), max_payload.size());
  EXPECT_EQ(max_packet.size(), jitterlab::kMaxDatagram);
  EXPECT_EQ(jitterlab::validate_packet(max_packet.data(), max_packet.size()),
            ValidationError::kNone);
  EXPECT_EQ(jitterlab::validate_packet(max_packet.data(), max_packet.size(),
                                       jitterlab::kMaxPayload),
            ValidationError::kNone);
  EXPECT_EQ(jitterlab::validate_packet(max_packet.data(), max_packet.size(),
                                       jitterlab::kMaxPayload - 1),
            ValidationError::kInvalidPayloadSize);
  {
    PacketHeader decoded;
    std::vector<std::uint8_t> decoded_payload;
    ASSERT_TRUE(jitterlab::decode_packet(max_packet.data(), max_packet.size(), decoded,
                                         decoded_payload));
    EXPECT_EQ(decoded_payload, max_payload);
  }

  std::vector<std::uint8_t> too_much(jitterlab::kMaxPayload + 1, 0);
  EXPECT_THROW(jitterlab::encode_packet(header, too_much.data(), too_much.size()),
               std::invalid_argument);

  // A structurally valid header followed by 1429 payload bytes is oversized.
  std::vector<std::uint8_t> oversized(jitterlab::kMaxDatagram + 1, 0);
  const std::array<std::uint8_t, jitterlab::kHeaderSize> wire =
      jitterlab::encode_header(header);
  std::copy(wire.begin(), wire.end(), oversized.begin());
  EXPECT_EQ(jitterlab::validate_packet(oversized.data(), oversized.size()),
            ValidationError::kInvalidOversized);
  EXPECT_EQ(jitterlab::validate_packet(oversized.data(), oversized.size(), 1429),
            ValidationError::kInvalidOversized);
}

TEST(Protocol, RejectMalformed) {
  const PacketHeader header = sample_header();
  const std::uint8_t payload[] = {0x68, 0x69};
  const std::vector<std::uint8_t> base =
      jitterlab::encode_packet(header, payload, sizeof(payload));
  ASSERT_EQ(base.size(), 26u);

  auto mutated = [&base](std::vector<std::pair<std::size_t, std::uint8_t>> edits) {
    std::vector<std::uint8_t> out = base;
    for (const auto& edit : edits) {
      out[edit.first] = edit.second;
    }
    return out;
  };

  std::vector<std::uint8_t> oversized_with_valid_header(jitterlab::kMaxDatagram + 1, 0);
  std::copy(base.begin(), base.begin() + jitterlab::kHeaderSize,
            oversized_with_valid_header.begin());
  std::vector<std::uint8_t> oversized_with_bad_magic = oversized_with_valid_header;
  oversized_with_bad_magic[0] = 0x00;
  std::vector<std::uint8_t> short_with_bad_magic = mutated({{0, 0x00}});
  short_with_bad_magic.resize(23);

  struct MalformedCase {
    std::string name;
    std::vector<std::uint8_t> datagram;
    std::size_t expected_payload_size;
    ValidationError expected;
    bool header_only_decode_applies;
  };
  const std::vector<MalformedCase> cases = {
      {"short", std::vector<std::uint8_t>(base.begin(), base.begin() + 23),
       jitterlab::kNoPayloadSizeCheck, ValidationError::kInvalidShort, true},
      {"short_with_bad_magic", short_with_bad_magic,
       jitterlab::kNoPayloadSizeCheck, ValidationError::kInvalidShort, true},
      {"oversized_with_bad_magic", oversized_with_bad_magic,
       jitterlab::kNoPayloadSizeCheck, ValidationError::kInvalidOversized, true},
      {"bad_magic", mutated({{0, 0x4b}}), jitterlab::kNoPayloadSizeCheck,
       ValidationError::kInvalidMagic, true},
      {"bad_magic_before_version_and_flags", mutated({{0, 0x00}, {2, 0x02}, {3, 0x01}}),
       jitterlab::kNoPayloadSizeCheck, ValidationError::kInvalidMagic, true},
      {"bad_version", mutated({{2, 0x02}}), jitterlab::kNoPayloadSizeCheck,
       ValidationError::kInvalidVersion, true},
      {"bad_version_before_flags", mutated({{2, 0x00}, {3, 0x01}}),
       jitterlab::kNoPayloadSizeCheck, ValidationError::kInvalidVersion, true},
      {"bad_flags", mutated({{3, 0x01}}), jitterlab::kNoPayloadSizeCheck,
       ValidationError::kInvalidFlags, true},
      {"oversized_with_valid_header", oversized_with_valid_header,
       jitterlab::kNoPayloadSizeCheck, ValidationError::kInvalidOversized, true},
      {"payload_size_mismatch_smaller", base, 1, ValidationError::kInvalidPayloadSize,
       false},
      {"payload_size_mismatch_larger", base, 3, ValidationError::kInvalidPayloadSize,
       false},
      {"valid_with_matching_payload_size", base, 2, ValidationError::kNone, false},
  };

  for (const MalformedCase& test_case : cases) {
    SCOPED_TRACE(test_case.name);
    EXPECT_EQ(jitterlab::validate_packet(test_case.datagram.data(),
                                         test_case.datagram.size(),
                                         test_case.expected_payload_size),
              test_case.expected);

    if (test_case.header_only_decode_applies) {
      PacketHeader decoded;
      ValidationError error = ValidationError::kNone;
      EXPECT_FALSE(jitterlab::decode_header(test_case.datagram.data(),
                                            test_case.datagram.size(), decoded, &error));
      EXPECT_EQ(error, test_case.expected);

      std::vector<std::uint8_t> decoded_payload;
      error = ValidationError::kNone;
      EXPECT_FALSE(jitterlab::decode_packet(test_case.datagram.data(),
                                            test_case.datagram.size(), decoded,
                                            decoded_payload, &error));
      EXPECT_EQ(error, test_case.expected);
    }
  }

  // Precedence for a short datagram that also has bad magic.
  EXPECT_EQ(jitterlab::validate_packet(nullptr, 0), ValidationError::kInvalidShort);
  EXPECT_EQ(jitterlab::validate_packet(nullptr, 24), ValidationError::kInvalidShort);
}

TEST(Protocol, ZeroSessionRejected) {
  const PacketHeader header = sample_header();
  const std::uint8_t payload[] = {0x68, 0x69};
  const std::vector<std::uint8_t> base =
      jitterlab::encode_packet(header, payload, sizeof(payload));
  ASSERT_EQ(base.size(), 26u);

  // Session id occupies wire bytes 4..11 (after magic, version, flags).
  std::vector<std::uint8_t> zero_session = base;
  jitterlab::write_u64_be(zero_session.data() + 4, 0);

  // never-seen-red: zero session is foreign (valid structure), never invalid_session.
  EXPECT_EQ(jitterlab::validate_packet(zero_session.data(), zero_session.size()),
            ValidationError::kForeignSession);
  EXPECT_EQ(jitterlab::validate_packet(zero_session.data(), zero_session.size(), 2),
            ValidationError::kForeignSession);

  PacketHeader decoded;
  ValidationError error = ValidationError::kNone;
  EXPECT_FALSE(jitterlab::decode_header(zero_session.data(), zero_session.size(), decoded,
                                        &error));
  EXPECT_EQ(error, ValidationError::kForeignSession);

  std::vector<std::uint8_t> decoded_payload;
  error = ValidationError::kNone;
  EXPECT_FALSE(jitterlab::decode_packet(zero_session.data(), zero_session.size(), decoded,
                                        decoded_payload, &error));
  EXPECT_EQ(error, ValidationError::kForeignSession);
  EXPECT_TRUE(decoded_payload.empty());

  // A zero session alone is the difference between a valid packet and a rejected one.
  EXPECT_EQ(jitterlab::validate_packet(base.data(), base.size(), 2), ValidationError::kNone);
}

TEST(Protocol, ZeroSessionPrecedence) {
  const PacketHeader header = sample_header();
  const std::uint8_t payload[] = {0x68, 0x69};
  const std::vector<std::uint8_t> base =
      jitterlab::encode_packet(header, payload, sizeof(payload));
  std::vector<std::uint8_t> zero_session = base;
  jitterlab::write_u64_be(zero_session.data() + 4, 0);
  ASSERT_EQ(zero_session.size(), 26u);

  auto mutated = [&zero_session](std::size_t offset, std::uint8_t value) {
    std::vector<std::uint8_t> out = zero_session;
    out[offset] = value;
    return out;
  };

  // Size checks come before field checks.
  EXPECT_EQ(jitterlab::validate_packet(zero_session.data(), 23),
            ValidationError::kInvalidShort);
  std::vector<std::uint8_t> oversized(jitterlab::kMaxDatagram + 1, 0);
  std::copy(zero_session.begin(), zero_session.begin() + jitterlab::kHeaderSize,
            oversized.begin());
  EXPECT_EQ(jitterlab::validate_packet(oversized.data(), oversized.size()),
            ValidationError::kInvalidOversized);

  // Header fields follow wire order: magic, version, flags.
  EXPECT_EQ(jitterlab::validate_packet(mutated(0, 0x00).data(), zero_session.size()),
            ValidationError::kInvalidMagic);
  const std::vector<std::uint8_t> bad_version = mutated(2, 0x02);
  EXPECT_EQ(jitterlab::validate_packet(bad_version.data(), bad_version.size()),
            ValidationError::kInvalidVersion);
  const std::vector<std::uint8_t> bad_flags = mutated(3, 0x01);
  EXPECT_EQ(jitterlab::validate_packet(bad_flags.data(), bad_flags.size()),
            ValidationError::kInvalidFlags);

  // never-seen-red: payload-size mismatch precedes the zero-session foreign check.
  EXPECT_EQ(jitterlab::validate_packet(zero_session.data(), zero_session.size(), 1),
            ValidationError::kInvalidPayloadSize);
  EXPECT_EQ(jitterlab::validate_packet(zero_session.data(), zero_session.size(), 3),
            ValidationError::kInvalidPayloadSize);
  EXPECT_EQ(jitterlab::validate_packet(zero_session.data(), zero_session.size(), 2),
            ValidationError::kForeignSession);
}

TEST(Protocol, ReceiveBufferNoTruncation) {
  const PacketHeader header = sample_header();
  const std::array<std::uint8_t, jitterlab::kHeaderSize> wire =
      jitterlab::encode_header(header);

  // True-length datagram: valid header plus 1429 payload bytes (1453 total). A receiver
  // that truncates at kMaxDatagram would see a valid-looking 1452-byte prefix; the true
  // length must be passed to validate_packet so it is rejected as oversized instead.
  std::vector<std::uint8_t> oversized(jitterlab::kMaxDatagram + 1, 0xAB);
  std::copy(wire.begin(), wire.end(), oversized.begin());
  EXPECT_EQ(jitterlab::validate_packet(oversized.data(), oversized.size()),
            ValidationError::kInvalidOversized);
  EXPECT_EQ(jitterlab::validate_packet(oversized.data(), oversized.size(),
                                       jitterlab::kMaxPayload),
            ValidationError::kInvalidOversized);
  EXPECT_EQ(jitterlab::validate_packet(oversized.data(), jitterlab::kMaxDatagram),
            ValidationError::kNone);

  PacketHeader decoded;
  std::vector<std::uint8_t> decoded_payload;
  ValidationError error = ValidationError::kNone;
  EXPECT_FALSE(jitterlab::decode_packet(oversized.data(), oversized.size(), decoded,
                                        decoded_payload, &error));
  EXPECT_EQ(error, ValidationError::kInvalidOversized);

  // Maximum UDP datagram size with a structurally valid header is also rejected when the
  // true received length is supplied.
  std::vector<std::uint8_t> max_udp(jitterlab::kMaxUdpDatagram, 0xCD);
  std::copy(wire.begin(), wire.end(), max_udp.begin());
  EXPECT_EQ(jitterlab::validate_packet(max_udp.data(), max_udp.size()),
            ValidationError::kInvalidOversized);

  // Exact upper boundary remains valid.
  std::vector<std::uint8_t> boundary(jitterlab::kMaxDatagram, 0x5A);
  std::copy(wire.begin(), wire.end(), boundary.begin());
  EXPECT_EQ(jitterlab::validate_packet(boundary.data(), boundary.size()),
            ValidationError::kNone);
}

TEST(Protocol, EncodeRejectsInvalidFields) {
  const PacketHeader valid = sample_header();
  const std::uint8_t payload[] = {0x01};

  PacketHeader bad_magic = valid;
  bad_magic.magic = 0x4A4D;
  EXPECT_THROW(jitterlab::encode_packet(bad_magic, payload, sizeof(payload)),
               std::invalid_argument);

  PacketHeader bad_version = valid;
  bad_version.version = 2;
  EXPECT_THROW(jitterlab::encode_packet(bad_version, payload, sizeof(payload)),
               std::invalid_argument);

  PacketHeader bad_flags = valid;
  bad_flags.flags = 1;
  EXPECT_THROW(jitterlab::encode_packet(bad_flags, payload, sizeof(payload)),
               std::invalid_argument);

  PacketHeader zero_session = valid;
  zero_session.session_id = 0;
  EXPECT_THROW(jitterlab::encode_packet(zero_session, payload, sizeof(payload)),
               std::invalid_argument);

  EXPECT_THROW(jitterlab::encode_packet(valid, nullptr, 1), std::invalid_argument);
  EXPECT_NO_THROW(jitterlab::encode_packet(valid, nullptr, 0));
}

TEST(Protocol, ValidationErrorNames) {
  EXPECT_STREQ(jitterlab::validation_error_name(ValidationError::kNone), "none");
  EXPECT_STREQ(jitterlab::validation_error_name(ValidationError::kInvalidShort),
               "invalid_short");
  EXPECT_STREQ(jitterlab::validation_error_name(ValidationError::kInvalidMagic),
               "invalid_magic");
  EXPECT_STREQ(jitterlab::validation_error_name(ValidationError::kInvalidVersion),
               "invalid_version");
  EXPECT_STREQ(jitterlab::validation_error_name(ValidationError::kInvalidFlags),
               "invalid_flags");
  EXPECT_STREQ(jitterlab::validation_error_name(ValidationError::kInvalidOversized),
               "invalid_oversized");
  EXPECT_STREQ(jitterlab::validation_error_name(ValidationError::kInvalidPayloadSize),
               "invalid_payload_size");
  EXPECT_STREQ(jitterlab::validation_error_name(ValidationError::kForeignSession),
               "foreign_session");

  // never-seen-red: zero packet sessions are always foreign, never latched;
  // a zero accepted session means "none latched".
  EXPECT_EQ(jitterlab::validate_session(0, 0), ValidationError::kForeignSession);
  EXPECT_EQ(jitterlab::validate_session(0, 7), ValidationError::kForeignSession);
  EXPECT_EQ(jitterlab::validate_session(7, 0), ValidationError::kNone);
  EXPECT_EQ(jitterlab::validate_session(7, 7), ValidationError::kNone);
  EXPECT_EQ(jitterlab::validate_session(7, 8), ValidationError::kForeignSession);
}

TEST(Sequence, ModularArithmetic) {
  EXPECT_EQ(jitterlab::seq_diff(5, 3), 2);
  EXPECT_EQ(jitterlab::seq_diff(3, 5), -2);
  EXPECT_EQ(jitterlab::seq_diff(0, 0xFFFFFFFFu), 1);
  EXPECT_EQ(jitterlab::seq_diff(0xFFFFFFFFu, 0), -1);
  EXPECT_EQ(jitterlab::seq_diff(0x80000000u, 0),
            std::numeric_limits<std::int32_t>::min());

  EXPECT_TRUE(jitterlab::seq_before(0xFFFFFFFFu, 0));
  EXPECT_FALSE(jitterlab::seq_before(0, 0xFFFFFFFFu));
  EXPECT_FALSE(jitterlab::seq_before(5, 5));
  EXPECT_TRUE(jitterlab::seq_after(0, 0xFFFFFFFFu));
  EXPECT_FALSE(jitterlab::seq_after(0xFFFFFFFFu, 0));
  EXPECT_FALSE(jitterlab::seq_after(5, 5));
  EXPECT_TRUE(jitterlab::seq_before(0xFFFFFFFEu, 3));
  EXPECT_TRUE(jitterlab::seq_after(3, 0xFFFFFFFEu));
}

namespace {

using jitterlab::ArrivalKind;
using jitterlab::SequenceTracker;

std::vector<ArrivalKind> observe_all(SequenceTracker& tracker,
                                     const std::vector<std::uint32_t>& sequences) {
  std::vector<ArrivalKind> kinds;
  kinds.reserve(sequences.size());
  for (const std::uint32_t sequence : sequences) {
    kinds.push_back(tracker.observe(sequence));
  }
  return kinds;
}

}  // namespace

TEST(Sequence, WraparoundAcrossUint32) {
  const std::uint32_t wrapped_base = 0xFFFFFFFEu;
  const std::uint32_t unwrapped_base = 1000u;
  const std::vector<std::uint32_t> relative = {0, 1, 3, 2, 1, 3, 4, 0, 6};
  // Relative offsets map to: in-order, in-order, in-order (ahead), out-of-order unique,
  // duplicate, duplicate, in-order, duplicate (inside window via wrap), in-order.
  const std::vector<ArrivalKind> expected = {
      ArrivalKind::kInOrderUnique,     ArrivalKind::kInOrderUnique,
      ArrivalKind::kInOrderUnique,     ArrivalKind::kOutOfOrderUnique,
      ArrivalKind::kDuplicate,         ArrivalKind::kDuplicate,
      ArrivalKind::kInOrderUnique,     ArrivalKind::kDuplicate,
      ArrivalKind::kInOrderUnique};

  std::vector<std::uint32_t> unwrapped;
  std::vector<std::uint32_t> wrapped;
  for (const std::uint32_t offset : relative) {
    unwrapped.push_back(unwrapped_base + offset);
    wrapped.push_back(static_cast<std::uint32_t>(wrapped_base + offset));
  }

  SequenceTracker unwrapped_tracker;
  SequenceTracker wrapped_tracker;
  const std::vector<ArrivalKind> unwrapped_kinds = observe_all(unwrapped_tracker, unwrapped);
  const std::vector<ArrivalKind> wrapped_kinds = observe_all(wrapped_tracker, wrapped);
  EXPECT_EQ(unwrapped_kinds, expected);
  EXPECT_EQ(wrapped_kinds, expected);
  EXPECT_EQ(unwrapped_kinds, wrapped_kinds);
  EXPECT_EQ(unwrapped_tracker.tracked_count(), wrapped_tracker.tracked_count());
  EXPECT_EQ(unwrapped_tracker.tracked_count(), 6u);
  EXPECT_EQ(unwrapped_tracker.highest() - unwrapped_base,
            wrapped_tracker.highest() - wrapped_base);

  // Exact ordering of the stream crossing 0xFFFFFFFF -> 0.
  SequenceTracker crossing;
  EXPECT_EQ(observe_all(crossing, {0xFFFFFFFEu, 0xFFFFFFFFu, 0u, 1u, 2u, 3u}),
            (std::vector<ArrivalKind>{ArrivalKind::kInOrderUnique,
                                      ArrivalKind::kInOrderUnique,
                                      ArrivalKind::kInOrderUnique,
                                      ArrivalKind::kInOrderUnique,
                                      ArrivalKind::kInOrderUnique,
                                      ArrivalKind::kInOrderUnique}));
  EXPECT_EQ(crossing.highest(), 3u);
  EXPECT_TRUE(crossing.contains(0xFFFFFFFEu));
  EXPECT_TRUE(crossing.contains(0u));
  EXPECT_EQ(crossing.tracked_count(), 6u);
}

TEST(Sequence, DuplicateDetected) {
  SequenceTracker tracker;
  EXPECT_TRUE(tracker.empty());
  EXPECT_EQ(tracker.observe(10), ArrivalKind::kInOrderUnique);
  EXPECT_FALSE(tracker.empty());
  EXPECT_EQ(tracker.observe(10), ArrivalKind::kDuplicate);
  EXPECT_EQ(tracker.observe(10), ArrivalKind::kDuplicate);
  EXPECT_EQ(tracker.tracked_count(), 1u);
  EXPECT_EQ(tracker.highest(), 10u);
  EXPECT_TRUE(tracker.contains(10));
  EXPECT_FALSE(tracker.contains(9));
  EXPECT_FALSE(tracker.contains(11));
}

TEST(Sequence, OutOfOrderDetected) {
  SequenceTracker tracker;
  const std::vector<ArrivalKind> kinds = observe_all(tracker, {1u, 3u, 2u});
  EXPECT_EQ(kinds, (std::vector<ArrivalKind>{ArrivalKind::kInOrderUnique,
                                             ArrivalKind::kInOrderUnique,
                                             ArrivalKind::kOutOfOrderUnique}));
  EXPECT_EQ(tracker.highest(), 3u);
  EXPECT_EQ(tracker.tracked_count(), 3u);
  EXPECT_TRUE(tracker.contains(2));
  EXPECT_EQ(tracker.observe(2), ArrivalKind::kDuplicate);

  // Gap ahead remains unseen until it arrives, and is not guessed as seen.
  SequenceTracker with_gap;
  EXPECT_EQ(with_gap.observe(4), ArrivalKind::kInOrderUnique);
  EXPECT_EQ(with_gap.observe(6), ArrivalKind::kInOrderUnique);
  EXPECT_FALSE(with_gap.contains(5));
  EXPECT_EQ(with_gap.observe(5), ArrivalKind::kOutOfOrderUnique);
  EXPECT_TRUE(with_gap.contains(5));
  EXPECT_EQ(with_gap.tracked_count(), 3u);
}

TEST(Sequence, StaleOutsideWindow) {
  SequenceTracker tracker(8);
  EXPECT_EQ(tracker.window_size(), 8u);
  EXPECT_THROW(SequenceTracker(0), std::invalid_argument);

  EXPECT_EQ(tracker.observe(100), ArrivalKind::kInOrderUnique);
  // Behind highest by 8 (== window_size) is outside the window.
  EXPECT_EQ(tracker.observe(92), ArrivalKind::kStaleOutsideWindow);
  EXPECT_FALSE(tracker.contains(92));
  // Behind highest by 7 is inside the window and unseen -> out_of_order unique.
  EXPECT_EQ(tracker.observe(93), ArrivalKind::kOutOfOrderUnique);
  EXPECT_EQ(tracker.observe(93), ArrivalKind::kDuplicate);
  EXPECT_EQ(tracker.tracked_count(), 2u);
  EXPECT_EQ(tracker.highest(), 100u);

  // A previously seen sequence falls out of the window and is stale, never duplicate.
  SequenceTracker sliding(8);
  EXPECT_EQ(sliding.observe(100), ArrivalKind::kInOrderUnique);
  EXPECT_TRUE(sliding.contains(100));
  EXPECT_EQ(sliding.observe(108), ArrivalKind::kInOrderUnique);
  EXPECT_FALSE(sliding.contains(100));
  EXPECT_EQ(sliding.observe(100), ArrivalKind::kStaleOutsideWindow);
  EXPECT_EQ(sliding.tracked_count(), 1u);
  EXPECT_EQ(sliding.highest(), 108u);

  // Tracked state stays bounded and advances correctly across uint32 wrap.
  SequenceTracker wrapped(8);
  EXPECT_EQ(wrapped.observe(0xFFFFFFFCu), ArrivalKind::kInOrderUnique);
  EXPECT_EQ(wrapped.observe(0xFFFFFFF4u), ArrivalKind::kStaleOutsideWindow);
  EXPECT_EQ(wrapped.observe(0xFFFFFFFEu), ArrivalKind::kInOrderUnique);
  EXPECT_EQ(wrapped.observe(0u), ArrivalKind::kInOrderUnique);
  EXPECT_EQ(wrapped.observe(3u), ArrivalKind::kInOrderUnique);
  EXPECT_TRUE(wrapped.contains(0xFFFFFFFCu));
  EXPECT_FALSE(wrapped.contains(0xFFFFFFFBu));
  EXPECT_EQ(wrapped.observe(0xFFFFFFFBu), ArrivalKind::kStaleOutsideWindow);
  EXPECT_EQ(wrapped.observe(0xFFFFFFFCu), ArrivalKind::kDuplicate);
  EXPECT_EQ(wrapped.observe(1u), ArrivalKind::kOutOfOrderUnique);
  EXPECT_TRUE(wrapped.contains(1u));
  EXPECT_EQ(wrapped.tracked_count(), 5u);
  EXPECT_EQ(wrapped.highest(), 3u);

  // Window size 1: only highest is active, every behind sequence is stale.
  SequenceTracker single(1);
  EXPECT_EQ(single.observe(5), ArrivalKind::kInOrderUnique);
  EXPECT_EQ(single.observe(5), ArrivalKind::kDuplicate);
  EXPECT_EQ(single.observe(4), ArrivalKind::kStaleOutsideWindow);
  EXPECT_EQ(single.observe(6), ArrivalKind::kInOrderUnique);
  EXPECT_EQ(single.tracked_count(), 1u);
  EXPECT_EQ(single.highest(), 6u);
}

TEST(Sequence, HalfRangeTieIsStale) {
  SequenceTracker tracker;
  EXPECT_EQ(tracker.observe(0), ArrivalKind::kInOrderUnique);
  // Exactly 2^31 ahead/behind is ambiguous; it must be stale, never unique or duplicate.
  EXPECT_EQ(tracker.observe(0x80000000u), ArrivalKind::kStaleOutsideWindow);
  EXPECT_EQ(tracker.highest(), 0u);
  EXPECT_EQ(tracker.tracked_count(), 1u);
  EXPECT_FALSE(tracker.contains(0x80000000u));
  EXPECT_EQ(tracker.observe(0), ArrivalKind::kDuplicate);
}

TEST(Sequence, BenchmarkWindowSizesAllowed) {
  SequenceTracker mid(1u << 21);
  EXPECT_EQ(mid.window_size(), 1u << 21);
  EXPECT_EQ(mid.observe(0), ArrivalKind::kInOrderUnique);
  EXPECT_EQ(mid.observe(0x00100000u), ArrivalKind::kInOrderUnique);

  SequenceTracker largest(1u << 24);
  EXPECT_EQ(largest.window_size(), 1u << 24);
  EXPECT_EQ(largest.observe(0), ArrivalKind::kInOrderUnique);
  EXPECT_TRUE(largest.contains(0));

  EXPECT_THROW(SequenceTracker((1u << 24) + 1u), std::invalid_argument);
  EXPECT_THROW(SequenceTracker(1u << 25), std::invalid_argument);
}

TEST(Sequence, DefaultWindowIsBounded) {
  // never-seen-red: default window is 2^24.
  SequenceTracker tracker;
  EXPECT_EQ(tracker.window_size(), SequenceTracker::kDefaultWindowSize);
  EXPECT_EQ(tracker.window_size(), 1u << 24);
  EXPECT_EQ(tracker.observe(0), ArrivalKind::kInOrderUnique);
  // Jump past the whole default window: old entry is dropped, state stays bounded.
  const std::uint32_t far = 3u * (1u << 24);
  EXPECT_EQ(tracker.observe(far), ArrivalKind::kInOrderUnique);
  EXPECT_EQ(tracker.tracked_count(), 1u);
  EXPECT_FALSE(tracker.contains(0));
  EXPECT_EQ(tracker.highest(), far);
  EXPECT_EQ(tracker.observe(0), ArrivalKind::kStaleOutsideWindow);
  EXPECT_EQ(tracker.tracked_count(), 1u);

  SequenceTracker small(4);
  for (std::uint32_t seq = 0; seq < 100; ++seq) {
    EXPECT_EQ(small.observe(seq), ArrivalKind::kInOrderUnique);
    EXPECT_LE(small.tracked_count(), 4u);
  }
  EXPECT_EQ(small.tracked_count(), 4u);
  EXPECT_EQ(small.highest(), 99u);
  EXPECT_TRUE(small.contains(96));
  EXPECT_FALSE(small.contains(95));
}

TEST(Sequence, ExpectedCountBoundsRange) {
  // never-seen-red: expected_count restricts valid sequences to [0, expected_count);
  // out-of-range arrivals are stale and never mutate the tracker.
  SequenceTracker tracker(8, 10);
  EXPECT_TRUE(tracker.empty());
  EXPECT_EQ(tracker.observe(10), ArrivalKind::kStaleOutsideWindow);
  EXPECT_TRUE(tracker.empty());
  EXPECT_EQ(tracker.highest(), 0u);
  EXPECT_EQ(tracker.tracked_count(), 0u);
  EXPECT_FALSE(tracker.contains(10));

  EXPECT_EQ(tracker.observe(0), ArrivalKind::kInOrderUnique);
  EXPECT_EQ(tracker.observe(12), ArrivalKind::kStaleOutsideWindow);
  EXPECT_EQ(tracker.highest(), 0u);
  EXPECT_EQ(tracker.tracked_count(), 1u);
  EXPECT_FALSE(tracker.contains(12));

  // Gap-filling arrival behind highest but inside window and range is out-of-order unique.
  EXPECT_EQ(tracker.observe(5), ArrivalKind::kInOrderUnique);
  EXPECT_EQ(tracker.observe(3), ArrivalKind::kOutOfOrderUnique);
  EXPECT_TRUE(tracker.contains(3));
  EXPECT_EQ(tracker.observe(3), ArrivalKind::kDuplicate);
  EXPECT_EQ(tracker.highest(), 5u);
  EXPECT_EQ(tracker.tracked_count(), 3u);

  // The largest valid sequence is accepted; seq 0 leaves the 8-wide window and the
  // first out-of-range sequence (10) is stale without mutating the tracker.
  EXPECT_EQ(tracker.observe(9), ArrivalKind::kInOrderUnique);
  EXPECT_EQ(tracker.highest(), 9u);
  EXPECT_EQ(tracker.tracked_count(), 3u);
  EXPECT_FALSE(tracker.contains(0));
  EXPECT_EQ(tracker.observe(10), ArrivalKind::kStaleOutsideWindow);
  EXPECT_EQ(tracker.highest(), 9u);
  EXPECT_EQ(tracker.tracked_count(), 3u);
  EXPECT_FALSE(tracker.contains(10));
  EXPECT_TRUE(tracker.contains(9));
}

TEST(Sequence, StaleTakesPrecedenceOverDuplicateBit) {
  // never-seen-red: once a recorded sequence leaves the active window, observing it again
  // is stale rather than duplicate even though its old bit may still be set in the ring.
  SequenceTracker tracker(4);
  EXPECT_EQ(tracker.observe(3), ArrivalKind::kInOrderUnique);
  EXPECT_EQ(tracker.observe(3), ArrivalKind::kDuplicate);
  // Advance by exactly the window size: seq 3 is now at distance 4 (outside window).
  EXPECT_EQ(tracker.observe(7), ArrivalKind::kInOrderUnique);
  EXPECT_FALSE(tracker.contains(3));
  EXPECT_EQ(tracker.observe(3), ArrivalKind::kStaleOutsideWindow);
  EXPECT_EQ(tracker.observe(3), ArrivalKind::kStaleOutsideWindow);
  EXPECT_FALSE(tracker.contains(3));
  EXPECT_EQ(tracker.highest(), 7u);
  EXPECT_EQ(tracker.tracked_count(), 1u);
}
