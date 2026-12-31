#include "record.h"

#include "json.h"
#include "rf_status.h"
#include "rule.h"
#include "sha256.h"
#include "utf8.h"

namespace datadog::nginx::capture {
namespace {

bool equals_lower(std::string_view name, const std::string &lower) {
  if (name.size() != lower.size()) return false;
  for (size_t i = 0; i < name.size(); ++i) {
    char c = name[i];
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (c != lower[i]) return false;
  }
  return true;
}

void append_str(std::string &out, std::string_view s) {
  out += '"';
  out += json_escape(s);
  out += '"';
}

// Header values are text; make sure they are valid UTF-8 before they go into
// JSON.
void append_headers(std::string &out, const std::vector<HeaderEntry> &headers,
                    bool *truncated) {
  out += '[';
  size_t used = 0;
  bool first = true;
  *truncated = false;
  for (const auto &header : headers) {
    const size_t cost = header.name.size() + header.value.size();
    if (used + cost > kMaxHeaderBytes) {
      *truncated = true;
      break;
    }
    used += cost;
    if (!first) out += ',';
    first = false;
    bool lossy = false;
    out += "{\"name\":";
    append_str(out, decode_utf8_lossy(header.name, &lossy));
    out += ",\"value\":";
    append_str(out, decode_utf8_lossy(header.value, &lossy));
    out += ",\"size\":" + std::to_string(header.size);
    if (header.masked) out += ",\"masked\":true";
    out += '}';
  }
  out += ']';
}

std::string build(const CaptureSnapshot &s, const CaptureOutcome &o,
                  bool include_body) {
  std::string out;
  out.reserve(1024 + s.body.size() * 2);
  // Path without the query string for the message.
  const std::string path = s.url.substr(0, s.url.find('?'));
  const std::string message = "http capture: " + s.method + " " + path +
                              " -> " + std::to_string(o.status);

  const auto reason = request_filtering_reason(o.status, o.substatus);

  out += "{\"message\":";
  append_str(out, message);
  out += ",\"timestamp\":\"" + format_iso_utc(s.timestamp_ms) + "\"";
  out +=
      ",\"capture\":{\"schema\":\"poc.v3\",\"source\":\"iis-module\",\"rule_"
      "id\":";
  append_str(out, s.rule_id);
  out += ",\"site_id\":" + std::to_string(s.site_id) + ",\"app_pool\":";
  append_str(out, s.app_pool);
  out += ",\"pipeline\":";
  append_str(out, s.pipeline);
  out += ",\"pid\":" + std::to_string(s.pid) + ",\"request_id\":";
  append_str(out, s.request_id);
  if (reason) {
    out += ",\"rejected_by\":\"request_filtering\",\"reason\":";
    append_str(out, *reason);
  } else {
    out += ",\"rejected_by\":null,\"reason\":null";
  }
  out += "},\"network\":{\"client\":{\"ip\":";
  append_str(out, s.client_ip);
  out += ",\"port\":" + std::to_string(s.client_port) + "}}";

  out += ",\"http\":{\"method\":";
  append_str(out, s.method);
  out += ",\"url\":";
  bool lossy = false;
  append_str(out, decode_utf8_lossy(s.url, &lossy));
  out += ",\"version\":";
  append_str(out, s.version);
  out += std::string(",\"tls\":") + (s.tls ? "true" : "false");
  out += ",\"status_code\":" + std::to_string(o.status) +
         ",\"substatus\":" + std::to_string(o.substatus);

  bool truncated = false;
  out += ",\"request\":{\"headers\":";
  append_headers(out, s.headers, &truncated);
  out += ",\"headers_total_bytes\":" + std::to_string(s.headers_total_bytes);
  out +=
      std::string(",\"headers_truncated\":") + (truncated ? "true" : "false");

  const size_t captured =
      s.body.size() > kMaxBodyBytes ? kMaxBodyBytes : s.body.size();
  const std::string_view raw(s.body.data(), captured);
  bool body_lossy = false;
  out += ",\"body\":";
  if (include_body && !s.body_skipped_over_cap) {
    append_str(out, decode_utf8_lossy(raw, &body_lossy));
  } else {
    out += "\"\"";
  }
  out += ",\"body_declared_size\":";
  out += s.body_declared_size ? std::to_string(*s.body_declared_size) : "null";
  out += ",\"body_captured_size\":" +
         std::to_string(s.body_skipped_over_cap ? 0 : captured);
  const bool cut = s.body_skipped_over_cap || s.body_cut_at_cap ||
                   (s.body_declared_size &&
                    static_cast<int64_t>(captured) < *s.body_declared_size);
  out += std::string(",\"body_truncated\":") + (cut ? "true" : "false");
  out += std::string(",\"body_lossy_utf8\":") + (body_lossy ? "true" : "false");
  out += ",\"body_sha256\":";
  if (s.body_skipped_over_cap || captured == 0) {
    out += "null";
  } else {
    append_str(out, sha256_hex(raw));
  }
  if (s.body_skipped_over_cap) out += ",\"body_skipped\":\"over_cap\"";
  if (!include_body && !s.body_skipped_over_cap && captured > 0) {
    out += ",\"body_dropped\":\"line_too_large\"";
  }
  out += "},\"response\":{\"headers\":";
  append_headers(out, o.response_headers, &truncated);
  out += "}}}\n";
  return out;
}

}  // namespace

HeaderEntry make_header(std::string_view name, std::string_view value,
                        const std::vector<std::string> &mask_lower) {
  HeaderEntry header;
  header.name = std::string(name);
  header.size = value.size();
  for (const auto &entry : mask_lower) {
    if (equals_lower(name, entry)) {
      header.masked = true;
      break;
    }
  }
  header.value = header.masked ? std::string("<masked>") : std::string(value);
  return header;
}

size_t headers_total_bytes(std::string_view method, std::string_view url,
                           std::string_view version,
                           const std::vector<HeaderEntry> &headers) {
  size_t total =
      method.size() + 1 + url.size() + 1 + 5 /* "HTTP/" */ + version.size() + 2;
  for (const auto &header : headers) {
    total += header.name.size() + 2 + header.size + 2;
  }
  return total + 2;
}

std::string build_record_line(const CaptureSnapshot &snap,
                              const CaptureOutcome &outcome,
                              size_t max_line_bytes) {
  std::string line = build(snap, outcome, true);
  if (line.size() <= max_line_bytes) return line;
  line = build(snap, outcome, false);
  return line.size() <= max_line_bytes ? line : std::string();
}

}  // namespace datadog::nginx::capture
