#include "record_v4.h"

#include "json.h"
#include "rule.h"
#include "sha256.h"
#include "utf8.h"

namespace datadog::nginx::capture {
namespace {

void append_str(std::string &out, std::string_view s) {
  out += '"';
  out += json_escape(s);
  out += '"';
}

void append_text(std::string &out, std::string_view s) {
  bool lossy = false;
  append_str(out, decode_utf8_lossy(s, &lossy));
}

void append_headers(std::string &out, const std::vector<HeaderEntry> &headers) {
  out += '[';
  size_t used = 0;
  bool first = true;
  for (const auto &header : headers) {
    const size_t cost = header.name.size() + header.value.size();
    if (used + cost > kMaxHeaderBytes) break;
    used += cost;
    if (!first) out += ',';
    first = false;
    out += "{\"name\":";
    append_text(out, header.name);
    out += ",\"value\":";
    append_text(out, header.value);
    out += ",\"size\":" + std::to_string(header.size);
    if (header.masked) out += ",\"masked\":true";
    out += '}';
  }
  out += ']';
}

bool headers_cut(const std::vector<HeaderEntry> &headers) {
  size_t used = 0;
  for (const auto &header : headers) {
    used += header.name.size() + header.value.size();
    if (used > kMaxHeaderBytes) return true;
  }
  return false;
}

std::string build(const SnapshotV4 &s, const OutcomeV4 &o, bool include_body) {
  std::string out;
  out.reserve(1024 + s.body.size() * 2);
  const std::string path = s.url.substr(0, s.url.find('?'));
  const std::string message = "http capture: " + s.method + " " + path +
                              " -> " +
                              (o.status ? std::to_string(o.status) : "none");

  out += "{\"message\":";
  append_text(out, message);
  out += ",\"timestamp\":\"" + format_iso_utc(s.timestamp_ms) + "\"";
  out +=
      ",\"capture\":{\"schema\":\"poc.v4\",\"source\":\"nginx-module\",\"rule_"
      "id\":";
  append_text(out, s.rule_id);
  out += ",\"server\":";
  append_text(out, s.server);
  out += ",\"pid\":" + std::to_string(s.pid) + ",\"request_id\":";
  append_text(out, s.request_id);
  out += ",\"connection\":" + std::to_string(s.connection);
  out += ",\"connection_request\":" + std::to_string(s.connection_request);
  out += ",\"h2_stream_id\":" + (s.h2_stream_id >= 0
                                     ? std::to_string(s.h2_stream_id)
                                     : std::string("null"));
  if (!o.reason.empty()) {
    out += ",\"rejected_by\":";
    append_str(out, o.rejected_by);
    out += ",\"reason\":";
    append_str(out, o.reason);
  } else {
    out += ",\"rejected_by\":null,\"reason\":null";
  }
  out += "},\"network\":{\"client\":{\"ip\":";
  append_text(out, s.client_ip);
  out += ",\"port\":" + std::to_string(s.client_port) + "}}";

  out += ",\"http\":{\"method\":";
  append_text(out, s.method);
  out += ",\"url\":";
  append_text(out, s.url);
  out += ",\"version\":";
  append_str(out, s.version);
  out += std::string(",\"tls\":") + (s.tls ? "true" : "false");
  out += ",\"status_code\":" +
         (o.status ? std::to_string(o.status) : std::string("null"));

  out += ",\"request\":{\"headers\":";
  append_headers(out, s.headers);
  out += ",\"headers_total_bytes\":" + std::to_string(s.headers_total_bytes);
  out += std::string(",\"headers_truncated\":") +
         (headers_cut(s.headers) ? "true" : "false");
  if (s.breaking) {
    const auto &breaking = *s.breaking;
    out += ",\"breaking_header\":{\"name\":";
    append_text(out, breaking.name);
    out += ",\"value\":";
    if (breaking.value) {
      append_text(out, *breaking.value);
    } else {
      out += "null";
    }
    out += ",\"bytes_seen\":" + (breaking.bytes_seen
                                     ? std::to_string(*breaking.bytes_seen)
                                     : std::string("null"));
    out += std::string(",\"masked\":") + (breaking.masked ? "true" : "false") +
           "}";
  }

  const size_t captured =
      s.body.size() > kMaxBodyBytes ? kMaxBodyBytes : s.body.size();
  const std::string_view raw(s.body.data(), captured);
  bool body_lossy = false;
  out += ",\"body\":";
  if (include_body) {
    append_str(out, decode_utf8_lossy(raw, &body_lossy));
  } else {
    out += "\"\"";
  }
  if (!include_body) decode_utf8_lossy(raw, &body_lossy);
  out += ",\"body_declared_size\":";
  out += s.body_declared_size ? std::to_string(*s.body_declared_size) : "null";
  out += ",\"body_captured_size\":" + std::to_string(captured);
  const bool cut = s.body_cut_at_cap ||
                   (s.body_declared_size &&
                    static_cast<int64_t>(captured) < *s.body_declared_size);
  out += ",\"body_source\":";
  append_str(out, s.body_source);
  out += std::string(",\"body_truncated\":") + (cut ? "true" : "false");
  out += std::string(",\"body_lossy_utf8\":") + (body_lossy ? "true" : "false");
  out += ",\"body_sha256\":";
  if (captured == 0) {
    out += "null";
  } else {
    append_str(out, sha256_hex(raw));
  }
  if (!include_body && captured > 0) {
    out += ",\"body_dropped\":\"line_too_large\"";
  }
  out += "},\"response\":{\"headers\":";
  append_headers(out, o.response_headers);
  out += "}}}\n";
  return out;
}

}  // namespace

std::string build_record_line_v4(const SnapshotV4 &snap,
                                 const OutcomeV4 &outcome,
                                 size_t max_line_bytes) {
  std::string line = build(snap, outcome, true);
  if (line.size() <= max_line_bytes) return line;
  line = build(snap, outcome, false);
  return line.size() <= max_line_bytes ? line : std::string();
}

}  // namespace datadog::nginx::capture
