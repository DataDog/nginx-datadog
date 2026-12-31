#include "rule.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>

namespace datadog::nginx::capture {
namespace {

// A minimal JSON reader: one flat object; values are string, number, bool,
// null or array of strings.

struct Value {
  enum Kind { NULL_, BOOL, NUMBER, STRING, ARRAY } kind = NULL_;
  bool b = false;
  double n = 0;
  std::string s;
  std::vector<std::string> a;
};

class Reader {
 public:
  explicit Reader(std::string_view text) : text_(text) {}

  bool parse_object(std::map<std::string, Value> *out, std::string *err) {
    skip_space();
    if (!eat('{')) return fail(err, "expected '{'");
    skip_space();
    if (eat('}')) return finish(err);
    for (;;) {
      skip_space();
      std::string key;
      if (!parse_string(&key)) return fail(err, "expected a string key");
      skip_space();
      if (!eat(':')) return fail(err, "expected ':'");
      skip_space();
      Value value;
      if (!parse_value(&value)) {
        return fail(err, "invalid value for '" + key + "'");
      }
      (*out)[key] = std::move(value);
      skip_space();
      if (eat(',')) continue;
      if (eat('}')) break;
      return fail(err, "expected ',' or '}'");
    }
    return finish(err);
  }

 private:
  std::string_view text_;
  size_t index_ = 0;

  bool fail(std::string *err, const std::string &message) {
    if (err) *err = message + " at offset " + std::to_string(index_);
    return false;
  }

  bool finish(std::string *err) {
    skip_space();
    return index_ == text_.size() ? true : fail(err, "trailing characters");
  }

  void skip_space() {
    while (index_ < text_.size() &&
           (text_[index_] == ' ' || text_[index_] == '\t' ||
            text_[index_] == '\r' || text_[index_] == '\n')) {
      index_++;
    }
  }

  bool eat(char c) {
    if (index_ < text_.size() && text_[index_] == c) {
      index_++;
      return true;
    }
    return false;
  }

  bool eat_literal(const char *word) {
    const size_t length = std::char_traits<char>::length(word);
    if (text_.compare(index_, length, word) == 0) {
      index_ += length;
      return true;
    }
    return false;
  }

  bool parse_string(std::string *out) {
    if (!eat('"')) return false;
    out->clear();
    while (index_ < text_.size()) {
      const unsigned char c = static_cast<unsigned char>(text_[index_++]);
      if (c == '"') return true;
      if (c < 0x20) return false;
      if (c != '\\') {
        out->push_back(static_cast<char>(c));
        continue;
      }
      if (index_ >= text_.size()) return false;
      const char escaped = text_[index_++];
      switch (escaped) {
        case '"':
        case '\\':
        case '/':
          out->push_back(escaped);
          break;
        case 'b':
          out->push_back('\b');
          break;
        case 'f':
          out->push_back('\f');
          break;
        case 'n':
          out->push_back('\n');
          break;
        case 'r':
          out->push_back('\r');
          break;
        case 't':
          out->push_back('\t');
          break;
        case 'u': {
          if (index_ + 4 > text_.size()) return false;
          unsigned code_point = 0;
          for (int i = 0; i < 4; ++i) {
            const char h = text_[index_++];
            code_point <<= 4;
            if (h >= '0' && h <= '9') {
              code_point |= static_cast<unsigned>(h - '0');
            } else if (h >= 'a' && h <= 'f') {
              code_point |= static_cast<unsigned>(h - 'a' + 10);
            } else if (h >= 'A' && h <= 'F') {
              code_point |= static_cast<unsigned>(h - 'A' + 10);
            } else {
              return false;
            }
          }
          // Surrogates are not needed in a rule.
          if (code_point >= 0xD800 && code_point <= 0xDFFF) return false;
          if (code_point < 0x80) {
            out->push_back(static_cast<char>(code_point));
          } else if (code_point < 0x800) {
            out->push_back(static_cast<char>(0xC0 | (code_point >> 6)));
            out->push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
          } else {
            out->push_back(static_cast<char>(0xE0 | (code_point >> 12)));
            out->push_back(
                static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
            out->push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
          }
          break;
        }
        default:
          return false;
      }
    }
    return false;
  }

  bool parse_value(Value *value) {
    if (index_ >= text_.size()) return false;
    const char c = text_[index_];
    if (c == '"') {
      value->kind = Value::STRING;
      return parse_string(&value->s);
    }
    if (c == '[') {
      index_++;
      value->kind = Value::ARRAY;
      skip_space();
      if (eat(']')) return true;
      for (;;) {
        skip_space();
        std::string item;
        if (!parse_string(&item)) return false;
        value->a.push_back(std::move(item));
        skip_space();
        if (eat(',')) continue;
        return eat(']');
      }
    }
    if (eat_literal("true")) {
      value->kind = Value::BOOL;
      value->b = true;
      return true;
    }
    if (eat_literal("false")) {
      value->kind = Value::BOOL;
      value->b = false;
      return true;
    }
    if (eat_literal("null")) {
      value->kind = Value::NULL_;
      return true;
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
      const size_t start = index_;
      if (text_[index_] == '-') index_++;
      while (index_ < text_.size() &&
             (std::isdigit(static_cast<unsigned char>(text_[index_])) ||
              text_[index_] == '.' || text_[index_] == 'e' ||
              text_[index_] == 'E' || text_[index_] == '+' ||
              text_[index_] == '-')) {
        index_++;
      }
      const std::string number(text_.substr(start, index_ - start));
      char *end = nullptr;
      value->n = std::strtod(number.c_str(), &end);
      if (end == nullptr || *end != 0 || !std::isfinite(value->n)) return false;
      value->kind = Value::NUMBER;
      return true;
    }
    // Nested objects are not part of the rule format.
    return false;
  }
};

std::string to_lower(std::string s) {
  for (char &c : s) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return s;
}

bool is_integer(double d) { return d == std::floor(d) && std::fabs(d) < 9e15; }

// Days since 1970-01-01 for a civil date (proleptic Gregorian).
int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned year_of_era = static_cast<unsigned>(y - era * 400);
  const unsigned day_of_year = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
  const unsigned day_of_era =
      year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
  return era * 146097 + static_cast<int64_t>(day_of_era) - 719468;
}

void civil_from_days(int64_t z, int64_t *y, unsigned *m, unsigned *d) {
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned day_of_era = static_cast<unsigned>(z - era * 146097);
  const unsigned year_of_era = (day_of_era - day_of_era / 1460 +
                                day_of_era / 36524 - day_of_era / 146096) /
                               365;
  *y = static_cast<int64_t>(year_of_era) + era * 400;
  const unsigned day_of_year =
      day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
  const unsigned mp = (5 * day_of_year + 2) / 153;
  *d = day_of_year - (153 * mp + 2) / 5 + 1;
  *m = mp < 10 ? mp + 3 : mp - 9;
  *y += *m <= 2;
}

}  // namespace

std::optional<int64_t> parse_iso_utc(std::string_view t) {
  // YYYY-MM-DDTHH:MM:SS[.fff]Z
  if (t.size() < 20 || t.back() != 'Z') return std::nullopt;
  const auto digit = [&](size_t pos, size_t len) -> int {
    int value = 0;
    for (size_t i = 0; i < len; ++i) {
      if (pos + i >= t.size() ||
          !std::isdigit(static_cast<unsigned char>(t[pos + i]))) {
        return -1;
      }
      value = value * 10 + (t[pos + i] - '0');
    }
    return value;
  };
  if (t[4] != '-' || t[7] != '-' || t[10] != 'T' || t[13] != ':' ||
      t[16] != ':') {
    return std::nullopt;
  }
  const int year = digit(0, 4);
  const int month = digit(5, 2);
  const int day = digit(8, 2);
  const int hour = digit(11, 2);
  const int minute = digit(14, 2);
  const int second = digit(17, 2);
  if (year < 0 || month < 1 || month > 12 || day < 1 || day > 31 || hour < 0 ||
      hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 60) {
    return std::nullopt;
  }
  int millis = 0;
  size_t pos = 19;
  if (t[pos] == '.') {
    pos++;
    int digits = 0;
    while (pos < t.size() - 1 &&
           std::isdigit(static_cast<unsigned char>(t[pos]))) {
      if (digits < 3) {
        millis = millis * 10 + (t[pos] - '0');
        digits++;
      }
      pos++;
    }
    if (digits == 0) return std::nullopt;
    while (digits++ < 3) millis *= 10;
  }
  if (pos != t.size() - 1) return std::nullopt;
  // Reject impossible dates such as February 30th.
  const int64_t days = days_from_civil(year, static_cast<unsigned>(month),
                                       static_cast<unsigned>(day));
  int64_t year_roundtrip = 0;
  unsigned month_roundtrip = 0;
  unsigned day_roundtrip = 0;
  civil_from_days(days, &year_roundtrip, &month_roundtrip, &day_roundtrip);
  if (year_roundtrip != year || static_cast<int>(month_roundtrip) != month ||
      static_cast<int>(day_roundtrip) != day) {
    return std::nullopt;
  }
  return ((days * 24 + hour) * 60 + minute) * 60 * 1000 +
         static_cast<int64_t>(second) * 1000 + millis;
}

std::string format_iso_utc(int64_t ms) {
  const int64_t secs = ms >= 0 ? ms / 1000 : -((-ms + 999) / 1000);
  const int millis = static_cast<int>(ms - secs * 1000);
  const int64_t days = secs >= 0 ? secs / 86400 : -((-secs + 86399) / 86400);
  const int64_t remainder = secs - days * 86400;
  int64_t year = 0;
  unsigned month = 0;
  unsigned day = 0;
  civil_from_days(days, &year, &month, &day);
  char buffer[40];
  snprintf(buffer, sizeof(buffer), "%04lld-%02u-%02uT%02d:%02d:%02d.%03dZ",
           static_cast<long long>(year), month, day,
           static_cast<int>(remainder / 3600),
           static_cast<int>(remainder % 3600 / 60),
           static_cast<int>(remainder % 60), millis);
  return buffer;
}

std::optional<Rule> parse_rule(std::string_view json, std::string *error) {
  std::map<std::string, Value> object;
  std::string reader_error;
  Reader reader(json);
  const auto fail = [&](const std::string &message) -> std::optional<Rule> {
    if (error) *error = message;
    return std::nullopt;
  };
  if (!reader.parse_object(&object, &reader_error)) return fail(reader_error);

  Rule rule;
  auto entry = object.find("rule_id");
  if (entry == object.end() || entry->second.kind != Value::STRING ||
      entry->second.s.empty()) {
    return fail("rule_id must be a non-empty string");
  }
  rule.rule_id = entry->second.s;

  if ((entry = object.find("enabled")) != object.end()) {
    if (entry->second.kind != Value::BOOL) {
      return fail("enabled must be a boolean");
    }
    rule.enabled = entry->second.b;
  }
  if ((entry = object.find("expires_at")) != object.end() &&
      entry->second.kind != Value::NULL_) {
    if (entry->second.kind != Value::STRING) {
      return fail("expires_at must be a string");
    }
    const auto expires_at_ms = parse_iso_utc(entry->second.s);
    if (!expires_at_ms) {
      return fail("expires_at must look like 2026-12-31T23:59:59Z");
    }
    rule.expires_at_ms = *expires_at_ms;
  }
  if ((entry = object.find("path_prefix")) != object.end()) {
    if (entry->second.kind != Value::STRING || entry->second.s.empty() ||
        entry->second.s[0] != '/') {
      return fail("path_prefix must start with '/'");
    }
    rule.path_prefix = entry->second.s;
  }
  if ((entry = object.find("status_min")) != object.end()) {
    if (entry->second.kind != Value::NUMBER || !is_integer(entry->second.n) ||
        entry->second.n < 0 || entry->second.n > 999) {
      return fail("status_min must be an integer from 0 to 999");
    }
    rule.status_min = static_cast<int>(entry->second.n);
  }
  if ((entry = object.find("max_body_bytes")) != object.end()) {
    if (entry->second.kind != Value::NUMBER || !is_integer(entry->second.n) ||
        entry->second.n < 0) {
      return fail("max_body_bytes must be a non-negative integer");
    }
    rule.max_body_bytes =
        entry->second.n > 65536 ? 65536 : static_cast<size_t>(entry->second.n);
  }
  if ((entry = object.find("max_records")) != object.end()) {
    if (entry->second.kind != Value::NUMBER || !is_integer(entry->second.n) ||
        entry->second.n < 1) {
      return fail("max_records must be a positive integer");
    }
    rule.max_records = static_cast<size_t>(entry->second.n);
  }
  if ((entry = object.find("mask_headers")) != object.end()) {
    if (entry->second.kind != Value::ARRAY) {
      return fail("mask_headers must be an array of strings");
    }
    rule.mask_headers.clear();
    for (const auto &header : entry->second.a) {
      rule.mask_headers.push_back(to_lower(header));
    }
  }
  return rule;
}

bool rule_active(const Rule &rule, int64_t now_ms) {
  if (!rule.enabled) return false;
  if (rule.expires_at_ms && now_ms >= *rule.expires_at_ms) return false;
  return true;
}

bool should_check_rule_file(int64_t now_ms, int64_t last_check_ms) {
  return now_ms - last_check_ms >= 2000;
}

bool should_reload_rule(int64_t file_mtime_ms, int64_t loaded_mtime_ms) {
  return file_mtime_ms != loaded_mtime_ms;
}

bool stamp_changed(const FileStamp &loaded, const FileStamp &now) {
  return loaded.mtime_sec != now.mtime_sec ||
         loaded.mtime_nsec != now.mtime_nsec || loaded.inode != now.inode ||
         loaded.size != now.size;
}

}  // namespace datadog::nginx::capture
