#pragma once

#include <string_view>

namespace datadog::nginx::capture {

struct ReasonInputs {
  int status = 0;  // 0: no status (HTTP/2 stream closed mid-headers)
  bool upstream_made = false;  // NGINX started an upstream request
  bool is_h2 = false;
  bool state_reading = false;  // the request never got past header parsing
  bool header_buffer_full =
      false;  // HTTP/1.1: header_in->last == header_in->end
  bool breaking_line_known = false;
  bool header_name_start_null = false;
};

struct ReasonResult {
  std::string_view reason;       // empty: none
  std::string_view rejected_by;  // "nginx" or empty
};

ReasonResult classify_reason(const ReasonInputs &in);

}  // namespace datadog::nginx::capture
