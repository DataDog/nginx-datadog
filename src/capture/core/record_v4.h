#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "record.h"

namespace datadog::nginx::capture {

struct BreakingV4 {
  std::string name;
  // nullopt on HTTP/2.
  std::optional<std::string> value;
  // nullopt on HTTP/2.
  std::optional<size_t> bytes_seen;
  bool masked = false;
};

struct SnapshotV4 {
  int64_t timestamp_ms = 0;
  std::string rule_id;
  // "nginx/1.30.9".
  std::string server;
  unsigned long pid = 0;
  std::string request_id;
  int64_t connection = 0;
  int64_t connection_request = 0;
  // -1: HTTP/1.1 (null).
  int64_t h2_stream_id = -1;
  std::string client_ip;
  int client_port = 0;
  std::string method;
  std::string url;
  // "1.1" or "2.0".
  std::string version;
  bool tls = false;
  std::vector<HeaderEntry> headers;
  size_t headers_total_bytes = 0;
  std::optional<BreakingV4> breaking;
  std::optional<int64_t> body_declared_size;
  // Captured bytes, already cut at the cap.
  std::string body;
  bool body_cut_at_cap = false;
  // "body_filter", "with_headers" or "none".
  std::string body_source = "none";
};

struct OutcomeV4 {
  // 0: null.
  int status = 0;
  // empty: null.
  std::string reason;
  // empty: null.
  std::string rejected_by;
  std::vector<HeaderEntry> response_headers;
};

// One poc.v4 JSON line ending with '\n'. Over `max_line_bytes` the body is
// dropped ("body_dropped": "line_too_large"); an empty string if even that
// does not fit.
std::string build_record_line_v4(const SnapshotV4 &snap,
                                 const OutcomeV4 &outcome,
                                 size_t max_line_bytes);

}  // namespace datadog::nginx::capture
