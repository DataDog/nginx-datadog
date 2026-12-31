#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

#include "capture/core/breaking_line.h"

namespace capture = datadog::nginx::capture;

TEST_CASE("parse_breaking_line parses a header token line",
          "[capture][breaking]") {
  const std::vector<std::string> no_masks;
  auto header = capture::parse_breaking_line(
      "X-Big-Header: start-of-a-very-long-value", 8192, no_masks);
  CHECK(header.valid);
  CHECK(header.name == "X-Big-Header");
  CHECK(header.value == "start-of-a-very-long-value");
  CHECK(header.bytes_seen == 26);
  CHECK(!header.masked);
}

TEST_CASE("parse_breaking_line stops at CR or LF", "[capture][breaking]") {
  const std::vector<std::string> no_masks;
  auto header =
      capture::parse_breaking_line("Name: value\r\nNext: line", 8192, no_masks);
  CHECK(header.valid);
  CHECK(header.name == "Name");
  CHECK(header.value == "value");
}

TEST_CASE("parse_breaking_line strips leading whitespace from the value",
          "[capture][breaking]") {
  const std::vector<std::string> no_masks;
  auto header = capture::parse_breaking_line("Name: \t value", 8192, no_masks);
  CHECK(header.valid);
  CHECK(header.value == "value");
  // The bytes are counted after the leading whitespace is stripped, as in
  // the POC.
  CHECK(header.bytes_seen == 5);
}

TEST_CASE("parse_breaking_line cuts the value at value_cap",
          "[capture][breaking]") {
  const std::vector<std::string> no_masks;
  auto header = capture::parse_breaking_line("Name: 0123456789", 4, no_masks);
  CHECK(header.valid);
  CHECK(header.value == "0123");
  CHECK(header.bytes_seen == 10);
}

TEST_CASE("parse_breaking_line masks by lower-case name",
          "[capture][breaking]") {
  const std::vector<std::string> masks = {"authorization"};
  auto header =
      capture::parse_breaking_line("Authorization: Bearer xyz", 8192, masks);
  CHECK(header.valid);
  CHECK(header.masked);
  CHECK(header.value == "<masked>");
  CHECK(header.bytes_seen == 10);
}

TEST_CASE("parse_breaking_line rejects lines that are not a header token",
          "[capture][breaking]") {
  const std::vector<std::string> no_masks;
  // No colon.
  CHECK(!capture::parse_breaking_line("no colon here", 8192, no_masks).valid);
  // A space inside the name: not a token.
  CHECK(!capture::parse_breaking_line("GET /path HTTP/1.1", 8192, no_masks)
             .valid);
  // A colon but an invalid token name (control character).
  CHECK(!capture::parse_breaking_line(std::string("Na\tme: value"), 8192,
                                      no_masks)
             .valid);
  // An empty name.
  CHECK(!capture::parse_breaking_line(": value", 8192, no_masks).valid);
  // A name over 256 bytes.
  CHECK(!capture::parse_breaking_line(std::string(257, 'a') + ": v", 8192,
                                      no_masks)
             .valid);
}

TEST_CASE("parse_breaking_line accepts the longest valid token",
          "[capture][breaking]") {
  const std::vector<std::string> no_masks;
  const std::string name(256, 'a');
  auto header = capture::parse_breaking_line(name + ": v", 8192, no_masks);
  CHECK(header.valid);
  CHECK(header.name == name);
}
