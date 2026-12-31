#include <catch2/catch_test_macros.hpp>

#include "capture/core/reason.h"

namespace capture = datadog::nginx::capture;

TEST_CASE("classify_reason: an upstream request is never captured",
          "[capture][reason]") {
  capture::ReasonInputs in;
  in.status = 413;
  in.upstream_made = true;
  const auto result = capture::classify_reason(in);
  CHECK(result.reason.empty());
  CHECK(result.rejected_by.empty());
}

TEST_CASE("classify_reason: 413 is body_too_large", "[capture][reason]") {
  capture::ReasonInputs in;
  in.status = 413;
  const auto result = capture::classify_reason(in);
  CHECK(result.reason == "body_too_large");
  CHECK(result.rejected_by == "nginx");
}

TEST_CASE("classify_reason: an incomplete HTTP/2 header section",
          "[capture][reason]") {
  capture::ReasonInputs in;
  in.is_h2 = true;
  in.state_reading = true;
  auto result = capture::classify_reason(in);
  CHECK(result.reason == "h2_headers_incomplete");
  CHECK(result.rejected_by == "nginx");

  // A status means the stream completed its headers; the h2 reason no longer
  // applies.
  in.status = 400;
  result = capture::classify_reason(in);
  CHECK(result.reason == "bad_request");
}

TEST_CASE("classify_reason: oversized HTTP/1.1 header line and section",
          "[capture][reason]") {
  capture::ReasonInputs in;
  in.status = 400;
  in.state_reading = true;
  in.header_buffer_full = true;

  in.breaking_line_known = true;
  auto result = capture::classify_reason(in);
  CHECK(result.reason == "header_line_too_large");

  in.breaking_line_known = false;
  in.header_name_start_null = true;
  result = capture::classify_reason(in);
  CHECK(result.reason == "header_section_too_large");

  // A full buffer without either signal falls back to bad_request.
  in.header_name_start_null = false;
  result = capture::classify_reason(in);
  CHECK(result.reason == "bad_request");
}

TEST_CASE("classify_reason: a 400 outside the reading state is bad_request",
          "[capture][reason]") {
  capture::ReasonInputs in;
  in.status = 400;
  const auto result = capture::classify_reason(in);
  CHECK(result.reason == "bad_request");
}

TEST_CASE("classify_reason: accepted requests have no reason",
          "[capture][reason]") {
  capture::ReasonInputs in;
  in.status = 200;
  const auto result = capture::classify_reason(in);
  CHECK(result.reason.empty());
  CHECK(result.rejected_by.empty());
}

TEST_CASE("classify_reason: status 0 with no other signal has no reason",
          "[capture][reason]") {
  capture::ReasonInputs in;
  const auto result = capture::classify_reason(in);
  CHECK(result.reason.empty());
}
