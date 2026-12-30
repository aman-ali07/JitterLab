#include "jitterlab/report.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <initializer_list>
#include <limits>
#include <locale>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "jitterlab/metrics.hpp"

namespace jitterlab {
namespace {

// ------------------------------- Writer helpers -------------------------------

std::string json_escape(const std::string& value) {
  std::string out;
  out.reserve(value.size() + 2);
  out.push_back('"');
  for (const char ch : value) {
    const unsigned char c = static_cast<unsigned char>(ch);
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\b':
        out += "\\b";
        break;
      case '\f':
        out += "\\f";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (c < 0x20) {
          static const char kHex[] = "0123456789abcdef";
          out += "\\u00";
          out.push_back(kHex[(c >> 4) & 0x0F]);
          out.push_back(kHex[c & 0x0F]);
        } else {
          out.push_back(ch);
        }
    }
  }
  out.push_back('"');
  return out;
}

std::string fixed6_or_throw(double value, const char* field) {
  if (!std::isfinite(value)) {
    throw std::logic_error(std::string("non-finite value in ") + field);
  }
  if (value == 0.0) {
    value = 0.0;  // Normalize negative zero.
  }
  return format_fixed_6(value);
}

std::string json_opt_u64(const std::optional<std::uint64_t>& value) {
  return value ? std::to_string(*value) : "null";
}

std::string json_opt_double(const std::optional<double>& value, const char* field) {
  return value ? fixed6_or_throw(*value, field) : "null";
}

std::string strip_trailing_newline(std::string text) {
  if (!text.empty() && text.back() == '\n') {
    text.pop_back();
  }
  return text;
}

// Prefixes every line except the first with `prefix` so a serialized object can be embedded
// after an enclosing object's key.
std::string indent_subsequent_lines(const std::string& text, const std::string& prefix) {
  std::string out;
  out.reserve(text.size() + 128);
  std::size_t pos = 0;
  bool first = true;
  while (pos < text.size()) {
    const std::size_t newline = text.find('\n', pos);
    if (newline == std::string::npos) {
      out += (first ? "" : prefix) + text.substr(pos);
      break;
    }
    out += (first ? "" : prefix) + text.substr(pos, newline - pos) + "\n";
    first = false;
    pos = newline + 1;
  }
  return out;
}

// --------------------------------- JSON parser --------------------------------

constexpr std::size_t kMaxReportJsonBytes = 1024 * 1024;  // 1 MiB input
constexpr std::size_t kMaxStringBytes = 4096;            // decoded UTF-8 bytes
constexpr std::size_t kMaxNumberTokenBytes = 64;
constexpr std::size_t kMaxObjectMembers = 32;
constexpr std::size_t kMaxArrayElements = 64;

struct JsonValue {
  enum class Type { kNull, kBool, kNumber, kString, kArray, kObject };

  Type type = Type::kNull;
  bool boolean = false;
  std::string text;  // number lexeme or decoded string
  std::vector<JsonValue> array;
  std::vector<std::pair<std::string, JsonValue>> object;
};

class JsonParser {
 public:
  explicit JsonParser(const std::string& input) : input_(input) {}

  bool parse(JsonValue& out, std::string& error) {
    if (input_.size() >= 3 &&
        static_cast<unsigned char>(input_[0]) == 0xEF &&
        static_cast<unsigned char>(input_[1]) == 0xBB &&
        static_cast<unsigned char>(input_[2]) == 0xBF) {
      return fail("UTF-8 BOM is not allowed", error);
    }
    skip_whitespace();
    if (pos_ >= input_.size()) {
      return fail("empty input", error);
    }
    JsonValue value;
    if (!parse_value(value, 0, error)) {
      return false;
    }
    skip_whitespace();
    if (pos_ != input_.size()) {
      return fail("trailing characters after JSON value", error);
    }
    out = std::move(value);
    return true;
  }

 private:
  static constexpr int kMaxDepth = 64;

  static bool is_digit(char c) { return c >= '0' && c <= '9'; }

  bool fail(const std::string& message, std::string& error) const {
    error = "at byte " + std::to_string(pos_) + ": " + message;
    return false;
  }

  void skip_whitespace() {
    while (pos_ < input_.size()) {
      const char c = input_[pos_];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
        ++pos_;
      } else {
        break;
      }
    }
  }

  bool parse_literal(const char* literal, std::string& error) {
    const std::size_t length = std::strlen(literal);
    if (input_.compare(pos_, length, literal) != 0) {
      return fail("invalid literal", error);
    }
    pos_ += length;
    return true;
  }

  bool parse_value(JsonValue& out, int depth, std::string& error) {
    skip_whitespace();
    if (pos_ >= input_.size()) {
      return fail("unexpected end of input", error);
    }
    const char c = input_[pos_];
    if (c == '{') {
      if (depth >= kMaxDepth) {
        return fail("nesting too deep", error);
      }
      return parse_object(out, depth + 1, error);
    }
    if (c == '[') {
      if (depth >= kMaxDepth) {
        return fail("nesting too deep", error);
      }
      return parse_array(out, depth + 1, error);
    }
    if (c == '"') {
      out = JsonValue();
      out.type = JsonValue::Type::kString;
      return parse_string(out.text, error);
    }
    if (c == '-' || is_digit(c)) {
      return parse_number(out, error);
    }
    if (c == 't') {
      if (!parse_literal("true", error)) {
        return false;
      }
      out = JsonValue();
      out.type = JsonValue::Type::kBool;
      out.boolean = true;
      return true;
    }
    if (c == 'f') {
      if (!parse_literal("false", error)) {
        return false;
      }
      out = JsonValue();
      out.type = JsonValue::Type::kBool;
      out.boolean = false;
      return true;
    }
    if (c == 'n') {
      if (!parse_literal("null", error)) {
        return false;
      }
      out = JsonValue();
      out.type = JsonValue::Type::kNull;
      return true;
    }
    return fail("unexpected character", error);
  }

  bool parse_object(JsonValue& out, int depth, std::string& error) {
    ++pos_;  // consume '{'
    out = JsonValue();
    out.type = JsonValue::Type::kObject;
    skip_whitespace();
    if (pos_ < input_.size() && input_[pos_] == '}') {
      ++pos_;
      return true;
    }
    std::set<std::string> seen_keys;
    while (true) {
      if (seen_keys.size() >= kMaxObjectMembers) {
        return fail("too many object members (limit 32)", error);
      }
      skip_whitespace();
      if (pos_ >= input_.size() || input_[pos_] != '"') {
        return fail("expected string key in object", error);
      }
      std::string key;
      if (!parse_string(key, error)) {
        return false;
      }
      if (!seen_keys.insert(key).second) {
        return fail("duplicate key \"" + key + "\"", error);
      }
      skip_whitespace();
      if (pos_ >= input_.size() || input_[pos_] != ':') {
        return fail("expected ':' after object key", error);
      }
      ++pos_;
      JsonValue value;
      if (!parse_value(value, depth, error)) {
        return false;
      }
      out.object.emplace_back(std::move(key), std::move(value));
      skip_whitespace();
      if (pos_ >= input_.size()) {
        return fail("unterminated object", error);
      }
      if (input_[pos_] == ',') {
        ++pos_;
        continue;
      }
      if (input_[pos_] == '}') {
        ++pos_;
        return true;
      }
      return fail("expected ',' or '}' in object", error);
    }
  }

  bool parse_array(JsonValue& out, int depth, std::string& error) {
    ++pos_;  // consume '['
    out = JsonValue();
    out.type = JsonValue::Type::kArray;
    skip_whitespace();
    if (pos_ < input_.size() && input_[pos_] == ']') {
      ++pos_;
      return true;
    }
    while (true) {
      if (out.array.size() >= kMaxArrayElements) {
        return fail("too many array elements (limit 64)", error);
      }
      JsonValue value;
      if (!parse_value(value, depth, error)) {
        return false;
      }
      out.array.push_back(std::move(value));
      skip_whitespace();
      if (pos_ >= input_.size()) {
        return fail("unterminated array", error);
      }
      if (input_[pos_] == ',') {
        ++pos_;
        continue;
      }
      if (input_[pos_] == ']') {
        ++pos_;
        return true;
      }
      return fail("expected ',' or ']' in array", error);
    }
  }

  bool parse_hex4(std::uint32_t& out, std::string& error) {
    if (pos_ + 4 > input_.size()) {
      return fail("incomplete \\u escape", error);
    }
    std::uint32_t value = 0;
    for (int i = 0; i < 4; ++i) {
      const char c = input_[pos_++];
      std::uint32_t digit = 0;
      if (c >= '0' && c <= '9') {
        digit = static_cast<std::uint32_t>(c - '0');
      } else if (c >= 'a' && c <= 'f') {
        digit = static_cast<std::uint32_t>(c - 'a' + 10);
      } else if (c >= 'A' && c <= 'F') {
        digit = static_cast<std::uint32_t>(c - 'A' + 10);
      } else {
        return fail("invalid \\u escape", error);
      }
      value = (value << 4) | digit;
    }
    out = value;
    return true;
  }

  static void append_utf8(std::uint32_t codepoint, std::string& out) {
    if (codepoint <= 0x7F) {
      out.push_back(static_cast<char>(codepoint));
    } else if (codepoint <= 0x7FF) {
      out.push_back(static_cast<char>(0xC0 | (codepoint >> 6)));
      out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else if (codepoint <= 0xFFFF) {
      out.push_back(static_cast<char>(0xE0 | (codepoint >> 12)));
      out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xF0 | (codepoint >> 18)));
      out.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    }
  }

  bool parse_string(std::string& out, std::string& error) {
    ++pos_;  // consume opening quote
    std::string result;
    while (true) {
      if (pos_ >= input_.size()) {
        return fail("unterminated string", error);
      }
      const unsigned char c = static_cast<unsigned char>(input_[pos_++]);
      if (c == '"') {
        break;
      }
      if (c == '\\') {
        if (pos_ >= input_.size()) {
          return fail("unterminated escape sequence", error);
        }
        const char esc = input_[pos_++];
        switch (esc) {
          case '"':
            result.push_back('"');
            break;
          case '\\':
            result.push_back('\\');
            break;
          case '/':
            result.push_back('/');
            break;
          case 'b':
            result.push_back('\b');
            break;
          case 'f':
            result.push_back('\f');
            break;
          case 'n':
            result.push_back('\n');
            break;
          case 'r':
            result.push_back('\r');
            break;
          case 't':
            result.push_back('\t');
            break;
          case 'u': {
            std::uint32_t codepoint = 0;
            if (!parse_hex4(codepoint, error)) {
              return false;
            }
            if (codepoint >= 0xD800 && codepoint <= 0xDBFF) {
              if (pos_ + 6 > input_.size() || input_[pos_] != '\\' ||
                  input_[pos_ + 1] != 'u') {
                return fail("unpaired high surrogate in string", error);
              }
              pos_ += 2;
              std::uint32_t low = 0;
              if (!parse_hex4(low, error)) {
                return false;
              }
              if (low < 0xDC00 || low > 0xDFFF) {
                return fail("invalid low surrogate in string", error);
              }
              codepoint = 0x10000 + ((codepoint - 0xD800) << 10) + (low - 0xDC00);
            } else if (codepoint >= 0xDC00 && codepoint <= 0xDFFF) {
              return fail("unpaired low surrogate in string", error);
            }
            append_utf8(codepoint, result);
            break;
          }
          default:
            return fail("invalid escape sequence in string", error);
        }
      } else if (c < 0x20) {
        return fail("unescaped control character in string", error);
      } else if (c < 0x80) {
        result.push_back(static_cast<char>(c));
      } else {
        // Strict UTF-8: reject invalid lead bytes, truncated sequences, bad
        // continuations, overlong encodings, surrogates, and code points > U+10FFFF.
        int extra = 0;
        std::uint32_t codepoint = 0;
        std::uint32_t minimum = 0;
        if (c >= 0xC2 && c <= 0xDF) {
          extra = 1;
          codepoint = c & 0x1Fu;
          minimum = 0x80;
        } else if (c >= 0xE0 && c <= 0xEF) {
          extra = 2;
          codepoint = c & 0x0Fu;
          minimum = 0x800;
        } else if (c >= 0xF0 && c <= 0xF4) {
          extra = 3;
          codepoint = c & 0x07u;
          minimum = 0x10000;
        } else {
          return fail("invalid UTF-8 leading byte in string", error);
        }
        for (int i = 0; i < extra; ++i) {
          if (pos_ >= input_.size()) {
            return fail("truncated UTF-8 sequence in string", error);
          }
          const unsigned char cont = static_cast<unsigned char>(input_[pos_++]);
          if ((cont & 0xC0u) != 0x80u) {
            return fail("invalid UTF-8 continuation byte in string", error);
          }
          codepoint = (codepoint << 6) | (cont & 0x3Fu);
        }
        if (codepoint < minimum) {
          return fail("overlong UTF-8 sequence in string", error);
        }
        if (codepoint >= 0xD800 && codepoint <= 0xDFFF) {
          return fail("UTF-8 surrogate code point in string", error);
        }
        if (codepoint > 0x10FFFF) {
          return fail("UTF-8 code point out of range in string", error);
        }
        append_utf8(codepoint, result);
      }
      if (result.size() > kMaxStringBytes) {
        return fail("decoded string exceeds 4096 bytes", error);
      }
    }
    out = std::move(result);
    return true;
  }

  bool parse_number(JsonValue& out, std::string& error) {
    const std::size_t start = pos_;
    if (input_[pos_] == '-') {
      ++pos_;
      if (pos_ >= input_.size()) {
        return fail("invalid number", error);
      }
    }
    if (input_[pos_] == '0') {
      ++pos_;
      if (pos_ < input_.size() && is_digit(input_[pos_])) {
        return fail("leading zeros are not allowed in numbers", error);
      }
    } else if (input_[pos_] >= '1' && input_[pos_] <= '9') {
      while (pos_ < input_.size() && is_digit(input_[pos_])) {
        ++pos_;
      }
    } else {
      return fail("invalid number", error);
    }
    if (pos_ < input_.size() && input_[pos_] == '.') {
      ++pos_;
      if (pos_ >= input_.size() || !is_digit(input_[pos_])) {
        return fail("invalid number", error);
      }
      while (pos_ < input_.size() && is_digit(input_[pos_])) {
        ++pos_;
      }
    }
    if (pos_ < input_.size() && (input_[pos_] == 'e' || input_[pos_] == 'E')) {
      ++pos_;
      if (pos_ < input_.size() && (input_[pos_] == '+' || input_[pos_] == '-')) {
        ++pos_;
      }
      if (pos_ >= input_.size() || !is_digit(input_[pos_])) {
        return fail("invalid number", error);
      }
      while (pos_ < input_.size() && is_digit(input_[pos_])) {
        ++pos_;
      }
    }
    if (pos_ - start > kMaxNumberTokenBytes) {
      return fail("number token exceeds 64 bytes", error);
    }
    out = JsonValue();
    out.type = JsonValue::Type::kNumber;
    out.text = input_.substr(start, pos_ - start);
    return true;
  }

  const std::string& input_;
  std::size_t pos_ = 0;
};

// ------------------------------ Schema helpers --------------------------------

std::string join_path(const std::string& base, const std::string& name) {
  if (base.empty()) {
    return name;
  }
  return base + "." + name;
}

std::string object_path(const std::string& path) {
  return path.empty() ? "root" : path;
}

const JsonValue* find_member(const JsonValue& object, const std::string& key) {
  for (const auto& member : object.object) {
    if (member.first == key) {
      return &member.second;
    }
  }
  return nullptr;
}

bool require_keys(const JsonValue& value, const std::string& path,
                  std::initializer_list<const char*> keys, std::string& error) {
  if (value.type != JsonValue::Type::kObject) {
    error = object_path(path) + ": expected object";
    return false;
  }
  for (const char* key : keys) {
    if (find_member(value, key) == nullptr) {
      error = join_path(object_path(path), key) + ": missing required field";
      return false;
    }
  }
  for (const auto& member : value.object) {
    bool known = false;
    for (const char* key : keys) {
      if (member.first == key) {
        known = true;
        break;
      }
    }
    if (!known) {
      error = join_path(object_path(path), member.first) + ": unknown field";
      return false;
    }
  }
  return true;
}

bool convert_uint64(const JsonValue& value, const std::string& path,
                    std::uint64_t max_value, std::uint64_t& out, std::string& error) {
  if (value.type != JsonValue::Type::kNumber) {
    error = path + ": expected unsigned integer";
    return false;
  }
  const std::string& text = value.text;
  if (text.empty()) {
    error = path + ": expected unsigned integer";
    return false;
  }
  if (text[0] == '-') {
    error = path + ": must not be negative";
    return false;
  }
  for (const char c : text) {
    if (c < '0' || c > '9') {
      error = path + ": expected integer without fraction or exponent";
      return false;
    }
  }
  std::uint64_t result = 0;
  for (const char c : text) {
    const std::uint64_t digit = static_cast<std::uint64_t>(c - '0');
    if (result > (max_value - digit) / 10) {
      error = path + ": value out of range";
      return false;
    }
    result = result * 10 + digit;
  }
  out = result;
  return true;
}

// Validates the JSON number lexeme as a finite nonnegative decimal whose exact decimal
// value is a multiple of 0.000001, without relying on binary-float rounding.
bool analyze_decimal_lexeme(const std::string& text, double& out, std::string& error) {
  if (text.empty()) {
    error = "expected number";
    return false;
  }
  std::size_t i = 0;
  auto is_digit = [](char c) { return c >= '0' && c <= '9'; };
  if (text[i] == '-') {
    error = "must not be negative";
    return false;
  }
  if (i >= text.size() || !is_digit(text[i])) {
    error = "invalid number";
    return false;
  }
  std::string digits;
  if (text[i] == '0') {
    digits.push_back(text[i]);
    ++i;
    if (i < text.size() && is_digit(text[i])) {
      error = "leading zeros are not allowed in numbers";
      return false;
    }
  } else {
    while (i < text.size() && is_digit(text[i])) {
      digits.push_back(text[i]);
      ++i;
    }
  }
  std::size_t frac_len = 0;
  if (i < text.size() && text[i] == '.') {
    ++i;
    if (i >= text.size() || !is_digit(text[i])) {
      error = "invalid number";
      return false;
    }
    while (i < text.size() && is_digit(text[i])) {
      digits.push_back(text[i]);
      ++i;
      ++frac_len;
    }
  }
  long long exponent = 0;
  if (i < text.size() && (text[i] == 'e' || text[i] == 'E')) {
    ++i;
    int sign = 1;
    if (i < text.size() && (text[i] == '+' || text[i] == '-')) {
      if (text[i] == '-') {
        sign = -1;
      }
      ++i;
    }
    if (i >= text.size() || !is_digit(text[i])) {
      error = "invalid number";
      return false;
    }
    const long long cap = 1000000000LL;
    long long value = 0;
    while (i < text.size() && is_digit(text[i])) {
      if (value < cap) {
        value = value * 10 + (text[i] - '0');
        if (value > cap) {
          value = cap;
        }
      }
      ++i;
    }
    exponent = sign * value;
  }
  if (i != text.size()) {
    error = "invalid number";
    return false;
  }

  const std::size_t first_nonzero = digits.find_first_not_of('0');
  if (first_nonzero == std::string::npos) {
    out = 0.0;
    return true;
  }
  std::size_t trailing_zeros = 0;
  while (trailing_zeros < digits.size() &&
         digits[digits.size() - 1 - trailing_zeros] == '0') {
    ++trailing_zeros;
  }
  const long long scale = exponent - static_cast<long long>(frac_len);
  if (scale < -6) {
    const long long needed = -(scale + 6);
    if (needed > static_cast<long long>(trailing_zeros)) {
      error = "must be an exact multiple of 0.000001";
      return false;
    }
  }

  double value = 0.0;
  {
    std::istringstream stream(text);
    stream.imbue(std::locale::classic());
    stream >> value;
    if (stream.fail()) {
      error = "invalid or non-finite number";
      return false;
    }
    stream >> std::ws;
    if (!stream.eof()) {
      error = "invalid number";
      return false;
    }
  }
  if (!std::isfinite(value)) {
    error = "non-finite number";
    return false;
  }
  out = value;
  return true;
}

bool convert_double(const JsonValue& value, const std::string& path, double& out,
                    std::string& error) {
  if (value.type != JsonValue::Type::kNumber) {
    error = path + ": expected number";
    return false;
  }
  double result = 0.0;
  std::string decimal_error;
  if (!analyze_decimal_lexeme(value.text, result, decimal_error)) {
    error = path + ": " + decimal_error;
    return false;
  }
  if (!std::isfinite(result) || result < 0.0) {
    error = path + ": must be a finite non-negative number";
    return false;
  }
  out = result;
  return true;
}

bool read_uint64(const JsonValue& object, const std::string& path, const char* key,
                 std::uint64_t max_value, std::uint64_t& out, std::string& error) {
  const JsonValue* member = find_member(object, key);
  if (member == nullptr) {
    error = join_path(path, key) + ": missing required field";
    return false;
  }
  return convert_uint64(*member, join_path(path, key), max_value, out, error);
}

bool read_u32(const JsonValue& object, const std::string& path, const char* key,
              std::uint32_t& out, std::string& error) {
  std::uint64_t value = 0;
  if (!read_uint64(object, path, key, std::numeric_limits<std::uint32_t>::max(), value,
                   error)) {
    return false;
  }
  out = static_cast<std::uint32_t>(value);
  return true;
}

bool read_opt_u64(const JsonValue& object, const std::string& path, const char* key,
                  std::optional<std::uint64_t>& out, std::string& error) {
  const JsonValue* member = find_member(object, key);
  if (member == nullptr) {
    error = join_path(path, key) + ": missing required field";
    return false;
  }
  if (member->type == JsonValue::Type::kNull) {
    out = std::nullopt;
    return true;
  }
  std::uint64_t value = 0;
  if (!convert_uint64(*member, join_path(path, key),
                      std::numeric_limits<std::uint64_t>::max(), value, error)) {
    return false;
  }
  out = value;
  return true;
}

bool read_double(const JsonValue& object, const std::string& path, const char* key,
                 double& out, std::string& error) {
  const JsonValue* member = find_member(object, key);
  if (member == nullptr) {
    error = join_path(path, key) + ": missing required field";
    return false;
  }
  return convert_double(*member, join_path(path, key), out, error);
}

bool read_opt_double(const JsonValue& object, const std::string& path, const char* key,
                     std::optional<double>& out, std::string& error) {
  const JsonValue* member = find_member(object, key);
  if (member == nullptr) {
    error = join_path(path, key) + ": missing required field";
    return false;
  }
  if (member->type == JsonValue::Type::kNull) {
    out = std::nullopt;
    return true;
  }
  double value = 0.0;
  if (!convert_double(*member, join_path(path, key), value, error)) {
    return false;
  }
  out = value;
  return true;
}

bool read_bool(const JsonValue& object, const std::string& path, const char* key,
               bool& out, std::string& error) {
  const JsonValue* member = find_member(object, key);
  if (member == nullptr) {
    error = join_path(path, key) + ": missing required field";
    return false;
  }
  if (member->type != JsonValue::Type::kBool) {
    error = join_path(path, key) + ": expected boolean";
    return false;
  }
  out = member->boolean;
  return true;
}

bool read_string(const JsonValue& object, const std::string& path, const char* key,
                 std::string& out, std::string& error) {
  const JsonValue* member = find_member(object, key);
  if (member == nullptr) {
    error = join_path(path, key) + ": missing required field";
    return false;
  }
  if (member->type != JsonValue::Type::kString) {
    error = join_path(path, key) + ": expected string";
    return false;
  }
  out = member->text;
  return true;
}

bool read_string_array(const JsonValue& object, const std::string& path, const char* key,
                       std::vector<std::string>& out, std::string& error) {
  const JsonValue* member = find_member(object, key);
  if (member == nullptr) {
    error = join_path(path, key) + ": missing required field";
    return false;
  }
  if (member->type != JsonValue::Type::kArray) {
    error = join_path(path, key) + ": expected array";
    return false;
  }
  std::vector<std::string> result;
  for (const JsonValue& element : member->array) {
    if (element.type != JsonValue::Type::kString) {
      error = join_path(path, key) + ": expected array of strings";
      return false;
    }
    result.push_back(element.text);
  }
  out = std::move(result);
  return true;
}

struct TopFields {
  JsonValue config;
  JsonValue method;
  JsonValue threading;
  JsonValue traffic;
  JsonValue receiver;
  JsonValue delivery;
  JsonValue latency;
  JsonValue jitter;
  JsonValue throughput;
  JsonValue buffer;
  JsonValue completeness;
};

bool parse_config(const JsonValue& value, ReportConfig& out, std::string& error) {
  if (!require_keys(value, "config",
                    {"rate_pps", "duration_s", "payload_bytes", "seed", "loss_bp",
                     "burst_loss_bp", "burst_length", "delay_ns", "jitter_ns",
                     "reorder_bp", "playout_delay_ns", "buffer_capacity_packets"},
                    error)) {
    return false;
  }
  ReportConfig result;
  return read_u32(value, "config", "rate_pps", result.rate_pps, error) &&
         read_u32(value, "config", "duration_s", result.duration_s, error) &&
         read_u32(value, "config", "payload_bytes", result.payload_bytes, error) &&
         read_uint64(value, "config", "seed", std::numeric_limits<std::uint64_t>::max(),
                     result.seed, error) &&
         read_u32(value, "config", "loss_bp", result.loss_bp, error) &&
         read_u32(value, "config", "burst_loss_bp", result.burst_loss_bp, error) &&
         read_u32(value, "config", "burst_length", result.burst_length, error) &&
         read_uint64(value, "config", "delay_ns",
                     std::numeric_limits<std::uint64_t>::max(), result.delay_ns, error) &&
         read_uint64(value, "config", "jitter_ns",
                     std::numeric_limits<std::uint64_t>::max(), result.jitter_ns, error) &&
         read_u32(value, "config", "reorder_bp", result.reorder_bp, error) &&
         read_uint64(value, "config", "playout_delay_ns",
                     std::numeric_limits<std::uint64_t>::max(), result.playout_delay_ns,
                     error) &&
         read_u32(value, "config", "buffer_capacity_packets",
                  result.buffer_capacity_packets, error) &&
         (out = result, true);
}

bool parse_method(const JsonValue& value, ReportMethod& out, std::string& error) {
  if (!require_keys(value, "method",
                    {"network_path", "impairment_placement", "clock", "percentile_method",
                     "jitter_estimator", "protocol_version", "model_version"},
                    error)) {
    return false;
  }
  ReportMethod result;
  return read_string(value, "method", "network_path", result.network_path, error) &&
         read_string(value, "method", "impairment_placement", result.impairment_placement,
                     error) &&
         read_string(value, "method", "clock", result.clock, error) &&
         read_string(value, "method", "percentile_method", result.percentile_method,
                     error) &&
         read_string(value, "method", "jitter_estimator", result.jitter_estimator, error) &&
         read_u32(value, "method", "protocol_version", result.protocol_version, error) &&
         read_u32(value, "method", "model_version", result.model_version, error) &&
         (out = result, true);
}

bool parse_threading(const JsonValue& value, ReportThreading& out, std::string& error) {
  if (!require_keys(value, "threading", {"topology", "thread_count"}, error)) {
    return false;
  }
  ReportThreading result;
  if (!read_string(value, "threading", "topology", result.topology, error) ||
      !read_u32(value, "threading", "thread_count", result.thread_count, error)) {
    return false;
  }
  if (result.topology != "raw" && result.topology != "buffered") {
    error = "threading.topology: expected \"raw\" or \"buffered\"";
    return false;
  }
  const std::uint32_t expected_threads = result.topology == "raw" ? 3u : 4u;
  if (result.thread_count != expected_threads) {
    error = "threading.thread_count: expected " + std::to_string(expected_threads) +
            " for topology \"" + result.topology + "\"";
    return false;
  }
  out = result;
  return true;
}

bool parse_traffic(const JsonValue& value, ReportTraffic& out, std::string& error) {
  if (!require_keys(value, "traffic",
                    {"offered", "planned_loss_drops", "planned_burst_drops",
                     "planned_reorder_eligible_pairs", "planned_reorder_pairs",
                     "send_attempts", "sent_ok", "send_errors",
                     "scheduler_late_sends", "scheduler_lateness_mean_ns",
                     "scheduler_lateness_max_ns"},
                    error)) {
    return false;
  }
  ReportTraffic result;
  const auto max_u64 = std::numeric_limits<std::uint64_t>::max();
  return read_uint64(value, "traffic", "offered", max_u64, result.offered, error) &&
         read_uint64(value, "traffic", "planned_loss_drops", max_u64,
                     result.planned_loss_drops, error) &&
         read_uint64(value, "traffic", "planned_burst_drops", max_u64,
                     result.planned_burst_drops, error) &&
         read_uint64(value, "traffic", "planned_reorder_eligible_pairs", max_u64,
                     result.planned_reorder_eligible_pairs, error) &&
         read_uint64(value, "traffic", "planned_reorder_pairs", max_u64,
                     result.planned_reorder_pairs, error) &&
         read_uint64(value, "traffic", "send_attempts", max_u64, result.send_attempts,
                     error) &&
         read_uint64(value, "traffic", "sent_ok", max_u64, result.sent_ok, error) &&
         read_uint64(value, "traffic", "send_errors", max_u64, result.send_errors, error) &&
         read_uint64(value, "traffic", "scheduler_late_sends", max_u64,
                     result.scheduler_late_sends, error) &&
         read_opt_double(value, "traffic", "scheduler_lateness_mean_ns",
                         result.scheduler_lateness_mean_ns, error) &&
         read_opt_u64(value, "traffic", "scheduler_lateness_max_ns",
                      result.scheduler_lateness_max_ns, error) &&
         (out = result, true);
}

bool parse_receiver(const JsonValue& value, ReportReceiver& out, std::string& error) {
  if (!require_keys(value, "receiver",
                    {"datagrams_total", "invalid_short", "invalid_magic", "invalid_version",
                     "invalid_flags", "invalid_oversized", "invalid_payload_size",
                     "foreign_session", "valid_datagrams", "unique_arrivals",
                     "duplicates", "out_of_order", "stale_outside_window",
                     "admission_drops", "clock_violations"},
                    error)) {
    return false;
  }
  ReportReceiver result;
  const auto max_u64 = std::numeric_limits<std::uint64_t>::max();
  return read_uint64(value, "receiver", "datagrams_total", max_u64,
                     result.datagrams_total, error) &&
         read_uint64(value, "receiver", "invalid_short", max_u64, result.invalid_short,
                     error) &&
         read_uint64(value, "receiver", "invalid_magic", max_u64, result.invalid_magic,
                     error) &&
         read_uint64(value, "receiver", "invalid_version", max_u64,
                     result.invalid_version, error) &&
         read_uint64(value, "receiver", "invalid_flags", max_u64, result.invalid_flags,
                     error) &&
         read_uint64(value, "receiver", "invalid_oversized", max_u64,
                     result.invalid_oversized, error) &&
         read_uint64(value, "receiver", "invalid_payload_size", max_u64,
                     result.invalid_payload_size, error) &&
         read_uint64(value, "receiver", "foreign_session", max_u64,
                     result.foreign_session, error) &&
         read_uint64(value, "receiver", "valid_datagrams", max_u64,
                     result.valid_datagrams, error) &&
         read_uint64(value, "receiver", "unique_arrivals", max_u64,
                     result.unique_arrivals, error) &&
         read_uint64(value, "receiver", "duplicates", max_u64, result.duplicates, error) &&
         read_uint64(value, "receiver", "out_of_order", max_u64, result.out_of_order,
                     error) &&
         read_uint64(value, "receiver", "stale_outside_window", max_u64,
                     result.stale_outside_window, error) &&
         read_uint64(value, "receiver", "admission_drops", max_u64,
                     result.admission_drops, error) &&
         read_uint64(value, "receiver", "clock_violations", max_u64,
                     result.clock_violations, error) &&
         (out = result, true);
}

bool parse_delivery(const JsonValue& value, ReportDelivery& out, std::string& error) {
  if (!require_keys(value, "delivery",
                    {"delivered", "lost", "expired_missing", "late_dropped",
                     "buffer_overflow_dropped", "admission_drops",
                     "delivered_out_of_order", "ordered_delivery_ratio",
                     "wire_loss_ratio", "wire_delivery_ratio", "offered_loss_ratio",
                     "delivery_ratio"},
                    error)) {
    return false;
  }
  ReportDelivery result;
  const auto max_u64 = std::numeric_limits<std::uint64_t>::max();
  return read_uint64(value, "delivery", "delivered", max_u64, result.delivered, error) &&
         read_uint64(value, "delivery", "lost", max_u64, result.lost, error) &&
         read_uint64(value, "delivery", "expired_missing", max_u64,
                     result.expired_missing, error) &&
         read_uint64(value, "delivery", "late_dropped", max_u64, result.late_dropped,
                     error) &&
         read_uint64(value, "delivery", "buffer_overflow_dropped", max_u64,
                     result.buffer_overflow_dropped, error) &&
         read_uint64(value, "delivery", "admission_drops", max_u64,
                     result.admission_drops, error) &&
         read_uint64(value, "delivery", "delivered_out_of_order", max_u64,
                     result.delivered_out_of_order, error) &&
         read_opt_double(value, "delivery", "ordered_delivery_ratio",
                         result.ordered_delivery_ratio, error) &&
         read_opt_double(value, "delivery", "wire_loss_ratio", result.wire_loss_ratio,
                         error) &&
         read_opt_double(value, "delivery", "wire_delivery_ratio",
                         result.wire_delivery_ratio, error) &&
         read_opt_double(value, "delivery", "offered_loss_ratio",
                         result.offered_loss_ratio, error) &&
         read_opt_double(value, "delivery", "delivery_ratio", result.delivery_ratio,
                         error) &&
         (out = result, true);
}

bool parse_latency(const JsonValue& value, ReportLatency& out, std::string& error) {
  if (!require_keys(value, "latency",
                    {"unit", "percentiles_valid", "wire_samples", "wire_mean", "wire_p50",
                     "wire_p95", "wire_p99", "wire_max", "delivery_samples",
                     "delivery_mean", "delivery_p50", "delivery_p95", "delivery_p99",
                     "delivery_max"},
                    error)) {
    return false;
  }
  ReportLatency result;
  const auto max_u64 = std::numeric_limits<std::uint64_t>::max();
  if (!read_string(value, "latency", "unit", result.unit, error) ||
      !read_bool(value, "latency", "percentiles_valid", result.percentiles_valid, error) ||
      !read_uint64(value, "latency", "wire_samples", max_u64, result.wire_samples, error) ||
      !read_opt_double(value, "latency", "wire_mean", result.wire_mean, error) ||
      !read_opt_u64(value, "latency", "wire_p50", result.wire_p50, error) ||
      !read_opt_u64(value, "latency", "wire_p95", result.wire_p95, error) ||
      !read_opt_u64(value, "latency", "wire_p99", result.wire_p99, error) ||
      !read_opt_u64(value, "latency", "wire_max", result.wire_max, error) ||
      !read_uint64(value, "latency", "delivery_samples", max_u64, result.delivery_samples,
                   error) ||
      !read_opt_double(value, "latency", "delivery_mean", result.delivery_mean, error) ||
      !read_opt_u64(value, "latency", "delivery_p50", result.delivery_p50, error) ||
      !read_opt_u64(value, "latency", "delivery_p95", result.delivery_p95, error) ||
      !read_opt_u64(value, "latency", "delivery_p99", result.delivery_p99, error) ||
      !read_opt_u64(value, "latency", "delivery_max", result.delivery_max, error)) {
    return false;
  }
  if (result.unit != "ns") {
    error = "latency.unit: expected \"ns\"";
    return false;
  }
  out = result;
  return true;
}

bool parse_jitter(const JsonValue& value, ReportJitter& out, std::string& error) {
  if (!require_keys(value, "jitter", {"unit", "samples", "wire_smoothed"}, error)) {
    return false;
  }
  ReportJitter result;
  if (!read_string(value, "jitter", "unit", result.unit, error) ||
      !read_uint64(value, "jitter", "samples",
                   std::numeric_limits<std::uint64_t>::max(), result.samples, error) ||
      !read_opt_u64(value, "jitter", "wire_smoothed", result.wire_smoothed, error)) {
    return false;
  }
  if (result.unit != "ns") {
    error = "jitter.unit: expected \"ns\"";
    return false;
  }
  out = result;
  return true;
}

bool parse_throughput(const JsonValue& value, ReportThroughput& out, std::string& error) {
  if (!require_keys(value, "throughput",
                    {"window_s", "sent_payload_bytes_per_s",
                     "delivered_payload_bytes_per_s", "sent_packets_per_s",
                     "delivered_packets_per_s"},
                    error)) {
    return false;
  }
  ReportThroughput result;
  if (!read_u32(value, "throughput", "window_s", result.window_s, error) ||
      !read_double(value, "throughput", "sent_payload_bytes_per_s",
                   result.sent_payload_bytes_per_s, error) ||
      !read_double(value, "throughput", "delivered_payload_bytes_per_s",
                   result.delivered_payload_bytes_per_s, error) ||
      !read_double(value, "throughput", "sent_packets_per_s",
                   result.sent_packets_per_s, error) ||
      !read_double(value, "throughput", "delivered_packets_per_s",
                   result.delivered_packets_per_s, error)) {
    return false;
  }
  out = result;
  return true;
}

bool parse_buffer(const JsonValue& value, ReportBuffer& out, std::string& error) {
  if (!require_keys(value, "buffer",
                    {"enabled", "capacity_packets", "playout_delay_ns", "admitted",
                     "delivered", "late_dropped", "overflow_dropped", "expired_missing",
                     "occupancy_peak_packets", "occupancy_mean_packets",
                     "occupancy_end_packets"},
                    error)) {
    return false;
  }
  ReportBuffer result;
  if (!read_bool(value, "buffer", "enabled", result.enabled, error) ||
      !read_opt_u64(value, "buffer", "capacity_packets", result.capacity_packets, error) ||
      !read_uint64(value, "buffer", "playout_delay_ns",
                   std::numeric_limits<std::uint64_t>::max(), result.playout_delay_ns,
                   error) ||
      !read_opt_u64(value, "buffer", "admitted", result.admitted, error) ||
      !read_opt_u64(value, "buffer", "delivered", result.delivered, error) ||
      !read_opt_u64(value, "buffer", "late_dropped", result.late_dropped, error) ||
      !read_opt_u64(value, "buffer", "overflow_dropped", result.overflow_dropped, error) ||
      !read_opt_u64(value, "buffer", "expired_missing", result.expired_missing, error) ||
      !read_opt_u64(value, "buffer", "occupancy_peak_packets",
                    result.occupancy_peak_packets, error) ||
      !read_opt_double(value, "buffer", "occupancy_mean_packets",
                       result.occupancy_mean_packets, error) ||
      !read_opt_u64(value, "buffer", "occupancy_end_packets",
                    result.occupancy_end_packets, error)) {
    return false;
  }
  out = result;
  return true;
}

bool parse_completeness(const JsonValue& value, ReportCompleteness& out,
                        std::string& error) {
  if (!require_keys(value, "completeness",
                    {"all_offers_resolved", "stats_queue_overflow", "checks"}, error)) {
    return false;
  }
  ReportCompleteness result;
  if (!read_bool(value, "completeness", "all_offers_resolved",
                 result.all_offers_resolved, error) ||
      !read_bool(value, "completeness", "stats_queue_overflow",
                 result.stats_queue_overflow, error) ||
      !read_string_array(value, "completeness", "checks", result.checks, error)) {
    return false;
  }
  out = result;
  return true;
}

}  // namespace

// ---------------------------------- Writer ------------------------------------

std::string serialize_report_json(const Report& r) {
  std::string s;
  s.reserve(4096);
  s += "{\n";
  s += "  \"schema_version\": " + std::to_string(r.schema_version) + ",\n";
  s += "  \"kind\": " + json_escape(r.kind) + ",\n";
  s += "  \"status\": " + json_escape(r.status) + ",\n";

  s += "  \"config\": {\n";
  s += "    \"rate_pps\": " + std::to_string(r.config.rate_pps) + ",\n";
  s += "    \"duration_s\": " + std::to_string(r.config.duration_s) + ",\n";
  s += "    \"payload_bytes\": " + std::to_string(r.config.payload_bytes) + ",\n";
  s += "    \"seed\": " + std::to_string(r.config.seed) + ",\n";
  s += "    \"loss_bp\": " + std::to_string(r.config.loss_bp) + ",\n";
  s += "    \"burst_loss_bp\": " + std::to_string(r.config.burst_loss_bp) + ",\n";
  s += "    \"burst_length\": " + std::to_string(r.config.burst_length) + ",\n";
  s += "    \"delay_ns\": " + std::to_string(r.config.delay_ns) + ",\n";
  s += "    \"jitter_ns\": " + std::to_string(r.config.jitter_ns) + ",\n";
  s += "    \"reorder_bp\": " + std::to_string(r.config.reorder_bp) + ",\n";
  s += "    \"playout_delay_ns\": " + std::to_string(r.config.playout_delay_ns) + ",\n";
  s += "    \"buffer_capacity_packets\": " +
       std::to_string(r.config.buffer_capacity_packets) + "\n";
  s += "  },\n";

  s += "  \"method\": {\n";
  s += "    \"network_path\": " + json_escape(r.method.network_path) + ",\n";
  s += "    \"impairment_placement\": " + json_escape(r.method.impairment_placement) +
       ",\n";
  s += "    \"clock\": " + json_escape(r.method.clock) + ",\n";
  s += "    \"percentile_method\": " + json_escape(r.method.percentile_method) + ",\n";
  s += "    \"jitter_estimator\": " + json_escape(r.method.jitter_estimator) + ",\n";
  s += "    \"protocol_version\": " + std::to_string(r.method.protocol_version) + ",\n";
  s += "    \"model_version\": " + std::to_string(r.method.model_version) + "\n";
  s += "  },\n";

  s += "  \"threading\": {\n";
  s += "    \"topology\": " + json_escape(r.threading.topology) + ",\n";
  s += "    \"thread_count\": " + std::to_string(r.threading.thread_count) + "\n";
  s += "  },\n";

  s += "  \"traffic\": {\n";
  s += "    \"offered\": " + std::to_string(r.traffic.offered) + ",\n";
  s += "    \"planned_loss_drops\": " + std::to_string(r.traffic.planned_loss_drops) +
       ",\n";
  s += "    \"planned_burst_drops\": " + std::to_string(r.traffic.planned_burst_drops) +
       ",\n";
  s += "    \"planned_reorder_eligible_pairs\": " +
       std::to_string(r.traffic.planned_reorder_eligible_pairs) + ",\n";
  s += "    \"planned_reorder_pairs\": " +
       std::to_string(r.traffic.planned_reorder_pairs) + ",\n";
  s += "    \"send_attempts\": " + std::to_string(r.traffic.send_attempts) + ",\n";
  s += "    \"sent_ok\": " + std::to_string(r.traffic.sent_ok) + ",\n";
  s += "    \"send_errors\": " + std::to_string(r.traffic.send_errors) + ",\n";
  s += "    \"scheduler_late_sends\": " + std::to_string(r.traffic.scheduler_late_sends) +
       ",\n";
  s += "    \"scheduler_lateness_mean_ns\": " +
       json_opt_double(r.traffic.scheduler_lateness_mean_ns,
                       "traffic.scheduler_lateness_mean_ns") +
       ",\n";
  s += "    \"scheduler_lateness_max_ns\": " +
       json_opt_u64(r.traffic.scheduler_lateness_max_ns) + "\n";
  s += "  },\n";

  s += "  \"receiver\": {\n";
  s += "    \"datagrams_total\": " + std::to_string(r.receiver.datagrams_total) + ",\n";
  s += "    \"invalid_short\": " + std::to_string(r.receiver.invalid_short) + ",\n";
  s += "    \"invalid_magic\": " + std::to_string(r.receiver.invalid_magic) + ",\n";
  s += "    \"invalid_version\": " + std::to_string(r.receiver.invalid_version) + ",\n";
  s += "    \"invalid_flags\": " + std::to_string(r.receiver.invalid_flags) + ",\n";
  s += "    \"invalid_oversized\": " + std::to_string(r.receiver.invalid_oversized) +
       ",\n";
  s += "    \"invalid_payload_size\": " + std::to_string(r.receiver.invalid_payload_size) +
       ",\n";
  s += "    \"foreign_session\": " + std::to_string(r.receiver.foreign_session) + ",\n";
  s += "    \"valid_datagrams\": " + std::to_string(r.receiver.valid_datagrams) + ",\n";
  s += "    \"unique_arrivals\": " + std::to_string(r.receiver.unique_arrivals) + ",\n";
  s += "    \"duplicates\": " + std::to_string(r.receiver.duplicates) + ",\n";
  s += "    \"out_of_order\": " + std::to_string(r.receiver.out_of_order) + ",\n";
  s += "    \"stale_outside_window\": " + std::to_string(r.receiver.stale_outside_window) +
       ",\n";
  s += "    \"admission_drops\": " + std::to_string(r.receiver.admission_drops) + ",\n";
  s += "    \"clock_violations\": " + std::to_string(r.receiver.clock_violations) + "\n";
  s += "  },\n";

  s += "  \"delivery\": {\n";
  s += "    \"delivered\": " + std::to_string(r.delivery.delivered) + ",\n";
  s += "    \"lost\": " + std::to_string(r.delivery.lost) + ",\n";
  s += "    \"expired_missing\": " + std::to_string(r.delivery.expired_missing) + ",\n";
  s += "    \"late_dropped\": " + std::to_string(r.delivery.late_dropped) + ",\n";
  s += "    \"buffer_overflow_dropped\": " +
       std::to_string(r.delivery.buffer_overflow_dropped) + ",\n";
  s += "    \"admission_drops\": " + std::to_string(r.delivery.admission_drops) + ",\n";
  s += "    \"delivered_out_of_order\": " +
       std::to_string(r.delivery.delivered_out_of_order) + ",\n";
  s += "    \"ordered_delivery_ratio\": " +
       json_opt_double(r.delivery.ordered_delivery_ratio, "delivery.ordered_delivery_ratio") +
       ",\n";
  s += "    \"wire_loss_ratio\": " +
       json_opt_double(r.delivery.wire_loss_ratio, "delivery.wire_loss_ratio") + ",\n";
  s += "    \"wire_delivery_ratio\": " +
       json_opt_double(r.delivery.wire_delivery_ratio, "delivery.wire_delivery_ratio") +
       ",\n";
  s += "    \"offered_loss_ratio\": " +
       json_opt_double(r.delivery.offered_loss_ratio, "delivery.offered_loss_ratio") +
       ",\n";
  s += "    \"delivery_ratio\": " +
       json_opt_double(r.delivery.delivery_ratio, "delivery.delivery_ratio") + "\n";
  s += "  },\n";

  s += "  \"latency\": {\n";
  s += "    \"unit\": " + json_escape(r.latency.unit) + ",\n";
  s += "    \"percentiles_valid\": " + std::string(r.latency.percentiles_valid ? "true" : "false") +
       ",\n";
  s += "    \"wire_samples\": " + std::to_string(r.latency.wire_samples) + ",\n";
  s += "    \"wire_mean\": " + json_opt_double(r.latency.wire_mean, "latency.wire_mean") +
       ",\n";
  s += "    \"wire_p50\": " + json_opt_u64(r.latency.wire_p50) + ",\n";
  s += "    \"wire_p95\": " + json_opt_u64(r.latency.wire_p95) + ",\n";
  s += "    \"wire_p99\": " + json_opt_u64(r.latency.wire_p99) + ",\n";
  s += "    \"wire_max\": " + json_opt_u64(r.latency.wire_max) + ",\n";
  s += "    \"delivery_samples\": " + std::to_string(r.latency.delivery_samples) + ",\n";
  s += "    \"delivery_mean\": " +
       json_opt_double(r.latency.delivery_mean, "latency.delivery_mean") + ",\n";
  s += "    \"delivery_p50\": " + json_opt_u64(r.latency.delivery_p50) + ",\n";
  s += "    \"delivery_p95\": " + json_opt_u64(r.latency.delivery_p95) + ",\n";
  s += "    \"delivery_p99\": " + json_opt_u64(r.latency.delivery_p99) + ",\n";
  s += "    \"delivery_max\": " + json_opt_u64(r.latency.delivery_max) + "\n";
  s += "  },\n";

  s += "  \"jitter\": {\n";
  s += "    \"unit\": " + json_escape(r.jitter.unit) + ",\n";
  s += "    \"samples\": " + std::to_string(r.jitter.samples) + ",\n";
  s += "    \"wire_smoothed\": " + json_opt_u64(r.jitter.wire_smoothed) + "\n";
  s += "  },\n";

  s += "  \"throughput\": {\n";
  s += "    \"window_s\": " + std::to_string(r.throughput.window_s) + ",\n";
  s += "    \"sent_payload_bytes_per_s\": " +
       fixed6_or_throw(r.throughput.sent_payload_bytes_per_s,
                       "throughput.sent_payload_bytes_per_s") +
       ",\n";
  s += "    \"delivered_payload_bytes_per_s\": " +
       fixed6_or_throw(r.throughput.delivered_payload_bytes_per_s,
                       "throughput.delivered_payload_bytes_per_s") +
       ",\n";
  s += "    \"sent_packets_per_s\": " +
       fixed6_or_throw(r.throughput.sent_packets_per_s,
                       "throughput.sent_packets_per_s") +
       ",\n";
  s += "    \"delivered_packets_per_s\": " +
       fixed6_or_throw(r.throughput.delivered_packets_per_s,
                       "throughput.delivered_packets_per_s") +
       "\n";
  s += "  },\n";

  s += "  \"buffer\": {\n";
  s += "    \"enabled\": " + std::string(r.buffer.enabled ? "true" : "false") + ",\n";
  s += "    \"capacity_packets\": " + json_opt_u64(r.buffer.capacity_packets) + ",\n";
  s += "    \"playout_delay_ns\": " + std::to_string(r.buffer.playout_delay_ns) + ",\n";
  s += "    \"admitted\": " + json_opt_u64(r.buffer.admitted) + ",\n";
  s += "    \"delivered\": " + json_opt_u64(r.buffer.delivered) + ",\n";
  s += "    \"late_dropped\": " + json_opt_u64(r.buffer.late_dropped) + ",\n";
  s += "    \"overflow_dropped\": " + json_opt_u64(r.buffer.overflow_dropped) + ",\n";
  s += "    \"expired_missing\": " + json_opt_u64(r.buffer.expired_missing) + ",\n";
  s += "    \"occupancy_peak_packets\": " + json_opt_u64(r.buffer.occupancy_peak_packets) +
       ",\n";
  s += "    \"occupancy_mean_packets\": " +
       json_opt_double(r.buffer.occupancy_mean_packets, "buffer.occupancy_mean_packets") +
       ",\n";
  s += "    \"occupancy_end_packets\": " + json_opt_u64(r.buffer.occupancy_end_packets) +
       "\n";
  s += "  },\n";

  s += "  \"completeness\": {\n";
  s += "    \"all_offers_resolved\": " +
       std::string(r.completeness.all_offers_resolved ? "true" : "false") + ",\n";
  s += "    \"stats_queue_overflow\": " +
       std::string(r.completeness.stats_queue_overflow ? "true" : "false") + ",\n";
  if (r.completeness.checks.empty()) {
    s += "    \"checks\": []\n";
  } else {
    s += "    \"checks\": [\n";
    for (std::size_t i = 0; i < r.completeness.checks.size(); ++i) {
      s += "      " + json_escape(r.completeness.checks[i]);
      s += (i + 1 < r.completeness.checks.size()) ? ",\n" : "\n";
    }
    s += "    ]\n";
  }
  s += "  }\n";
  s += "}\n";
  return s;
}

// ---------------------------------- Parser ------------------------------------

ReportParseResult parse_report_json(const std::string& json) {
  ReportParseResult result;
  if (json.size() > kMaxReportJsonBytes) {
    result.error = "input exceeds 1 MiB limit";
    return result;
  }
  try {
    JsonValue root;
    std::string error;
    JsonParser parser(json);
    if (!parser.parse(root, error)) {
      result.error = std::move(error);
      return result;
    }
    if (!require_keys(root, "",
                      {"schema_version", "kind", "status", "config", "method",
                       "threading", "traffic", "receiver", "delivery", "latency",
                       "jitter", "throughput", "buffer", "completeness"},
                      error)) {
      result.error = std::move(error);
      return result;
    }

    Report report;
    std::uint32_t schema_version = 0;
    if (!read_u32(root, "", "schema_version", schema_version, error)) {
      result.error = std::move(error);
      return result;
    }
    if (schema_version != kReportSchemaVersion) {
      result.error = "schema_version: unsupported version " +
                     std::to_string(schema_version) + " (expected " +
                     std::to_string(kReportSchemaVersion) + ")";
      return result;
    }
    report.schema_version = schema_version;

    if (!read_string(root, "", "kind", report.kind, error)) {
      result.error = std::move(error);
      return result;
    }
    if (report.kind != "jitterlab.benchmark") {
      result.error = "kind: expected \"jitterlab.benchmark\"";
      return result;
    }

    if (!read_string(root, "", "status", report.status, error)) {
      result.error = std::move(error);
      return result;
    }
    if (report.status != "completed" && report.status != "incomplete" &&
        report.status != "aborted") {
      result.error = "status: expected \"completed\", \"incomplete\", or \"aborted\"";
      return result;
    }

    if (!parse_config(*find_member(root, "config"), report.config, error) ||
        !parse_method(*find_member(root, "method"), report.method, error) ||
        !parse_threading(*find_member(root, "threading"), report.threading, error) ||
        !parse_traffic(*find_member(root, "traffic"), report.traffic, error) ||
        !parse_receiver(*find_member(root, "receiver"), report.receiver, error) ||
        !parse_delivery(*find_member(root, "delivery"), report.delivery, error) ||
        !parse_latency(*find_member(root, "latency"), report.latency, error) ||
        !parse_jitter(*find_member(root, "jitter"), report.jitter, error) ||
        !parse_throughput(*find_member(root, "throughput"), report.throughput, error) ||
        !parse_buffer(*find_member(root, "buffer"), report.buffer, error) ||
        !parse_completeness(*find_member(root, "completeness"), report.completeness,
                            error)) {
      result.error = std::move(error);
      return result;
    }

    const bool buffered = report.threading.topology == "buffered";
    if (report.buffer.enabled != buffered) {
      result.error = "buffer.enabled: must be " +
                     std::string(buffered ? "true" : "false") +
                     " for topology \"" + report.threading.topology + "\"";
      return result;
    }
    if (report.throughput.window_s != report.config.duration_s) {
      result.error = "throughput.window_s: must equal config.duration_s";
      return result;
    }

    result.ok = true;
    result.report = std::move(report);
    return result;
  } catch (const std::exception& ex) {
    result.ok = false;
    result.error = std::string("internal parse error: ") + ex.what();
    return result;
  } catch (...) {
    result.ok = false;
    result.error = "internal parse error";
    return result;
  }
}

ReportLoadResult load_report_file(const std::string& path) {
  ReportLoadResult result;
  std::ifstream file(path, std::ios::binary);
  if (!file.is_open()) {
    result.error_kind = ReportErrorKind::kIo;
    result.error = "cannot open report file: " + path;
    return result;
  }
  std::string content;
  char chunk[4096];
  bool oversized = false;
  while (file) {
    if (content.size() > kMaxReportJsonBytes) {
      oversized = true;
      break;
    }
    const std::size_t remaining = kMaxReportJsonBytes + 1 - content.size();
    const std::size_t want =
        remaining < sizeof(chunk) ? remaining : sizeof(chunk);
    file.read(chunk, static_cast<std::streamsize>(want));
    const std::streamsize got = file.gcount();
    if (got > 0) {
      content.append(chunk, static_cast<std::size_t>(got));
    }
    if (file.eof()) {
      break;
    }
    if (file.fail()) {
      break;
    }
    if (want == 0) {
      oversized = true;
      break;
    }
  }
  if (!oversized && file.fail() && !file.eof()) {
    result.error_kind = ReportErrorKind::kIo;
    result.error = "cannot read report file: " + path;
    return result;
  }
  ReportParseResult parsed = parse_report_json(content);
  if (!parsed.ok) {
    result.error_kind = ReportErrorKind::kSchema;
    result.error = std::move(parsed.error);
    return result;
  }
  result.ok = true;
  result.error_kind = ReportErrorKind::kNone;
  result.report = std::move(parsed.report);
  return result;
}

// --------------------------- Comparison JSON output ---------------------------

std::string serialize_comparison_json(const ComparisonResult& comparison) {
  if (!comparison.compatible) {
    throw std::logic_error(
        "serialize_comparison_json requires a compatible comparison result");
  }
  std::string s;
  s.reserve(8192);
  s += "{\n";
  s += "  \"schema_version\": 1,\n";
  s += "  \"kind\": \"jitterlab.comparison\",\n";
  s += "  \"compatible\": true,\n";

  const std::string baseline_json =
      strip_trailing_newline(serialize_report_json(comparison.baseline));
  const std::string candidate_json =
      strip_trailing_newline(serialize_report_json(comparison.candidate));
  s += "  \"baseline\": " + indent_subsequent_lines(baseline_json, "  ") + ",\n";
  s += "  \"candidate\": " + indent_subsequent_lines(candidate_json, "  ") + ",\n";
  s += "  \"deltas\": {\n";
  for (std::size_t i = 0; i < comparison.deltas.size(); ++i) {
    const ComparisonDelta& delta = comparison.deltas[i];
    // ComparisonDelta already carries exact decimal text (signed integer or fixed-6).
    const std::string value = delta.value.has_value() ? *delta.value : "null";
    s += "    " + json_escape(delta.field) + ": " + value;
    s += (i + 1 < comparison.deltas.size()) ? ",\n" : "\n";
  }
  s += "  }\n";
  s += "}\n";
  return s;
}

}  // namespace jitterlab
