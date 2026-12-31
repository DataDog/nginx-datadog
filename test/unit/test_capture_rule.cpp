#include <catch2/catch_test_macros.hpp>
#include <string>

#include "capture/core/rule.h"

namespace capture = datadog::nginx::capture;

namespace {

capture::Rule parse_ok(const std::string& json) {
  std::string error;
  auto rule = capture::parse_rule(json, &error);
  REQUIRE(rule.has_value());
  INFO(error);
  return *rule;
}

std::string parse_error(const std::string& json) {
  std::string error;
  auto rule = capture::parse_rule(json, &error);
  REQUIRE(!rule.has_value());
  return error;
}

}  // namespace

TEST_CASE("parse_rule defaults", "[capture][rule]") {
  const auto rule = parse_ok(R"({"rule_id":"r1"})");
  CHECK(rule.rule_id == "r1");
  CHECK(rule.enabled);
  CHECK(!rule.expires_at_ms.has_value());
  CHECK(rule.path_prefix == "/");
  CHECK(rule.status_min == 0);
  CHECK(rule.max_body_bytes == 65536);
  CHECK(rule.max_records == 1000);
  CHECK(rule.mask_headers.size() == 4);
}

TEST_CASE("parse_rule full object", "[capture][rule]") {
  const auto rule = parse_ok(
      R"({"rule_id":"r2","enabled":true,"expires_at":"2030-01-02T03:04:05Z",)"
      R"("path_prefix":"/api/","status_min":400,"max_body_bytes":1024,)"
      R"("max_records":7,"mask_headers":["X-Secret","authorization"]})");
  CHECK(rule.enabled);
  REQUIRE(rule.expires_at_ms.has_value());
  // 2030-01-02T03:04:05Z
  CHECK(*rule.expires_at_ms == 1893553445000);
  CHECK(rule.path_prefix == "/api/");
  CHECK(rule.status_min == 400);
  CHECK(rule.max_body_bytes == 1024);
  CHECK(rule.max_records == 7);
  // Lower-cased by the parser.
  REQUIRE(rule.mask_headers.size() == 2);
  CHECK(rule.mask_headers[0] == "x-secret");
  CHECK(rule.mask_headers[1] == "authorization");
}

TEST_CASE("parse_rule caps max_body_bytes at 65536", "[capture][rule]") {
  CHECK(
      parse_ok(R"({"rule_id":"r","max_body_bytes":1000000})").max_body_bytes ==
      65536);
  CHECK(parse_ok(R"({"rule_id":"r","max_body_bytes":0})").max_body_bytes == 0);
}

TEST_CASE("parse_rule rejects invalid input", "[capture][rule]") {
  CHECK(!parse_error("").empty());
  CHECK(!parse_error("not json").empty());
  CHECK(!parse_error("{}").empty());  // no rule_id
  CHECK(!parse_error(R"({"rule_id":""})").empty());
  CHECK(!parse_error(R"({"rule_id":42})").empty());
  CHECK(!parse_error(R"({"rule_id":"r","enabled":"yes"})").empty());
  CHECK(!parse_error(R"({"rule_id":"r","expires_at":"tomorrow"})").empty());
  CHECK(!parse_error(R"({"rule_id":"r","path_prefix":"api"})").empty());
  CHECK(!parse_error(R"({"rule_id":"r","status_min":1000})").empty());
  CHECK(!parse_error(R"({"rule_id":"r","max_body_bytes":-1})").empty());
  CHECK(!parse_error(R"({"rule_id":"r","max_records":0})").empty());
  CHECK(!parse_error(R"({"rule_id":"r","mask_headers":{}})").empty());
  // Trailing garbage.
  CHECK(!parse_error(R"({"rule_id":"r"} junk)").empty());
}

TEST_CASE("parse_rule accepts null expires_at", "[capture][rule]") {
  const auto rule = parse_ok(R"({"rule_id":"r","expires_at":null})");
  CHECK(!rule.expires_at_ms.has_value());
}

TEST_CASE("rule_active honors enabled and expiry", "[capture][rule]") {
  capture::Rule rule;
  rule.rule_id = "r";
  CHECK(capture::rule_active(rule, 1000));

  rule.enabled = false;
  CHECK(!capture::rule_active(rule, 1000));

  rule.enabled = true;
  rule.expires_at_ms = 2000;
  CHECK(capture::rule_active(rule, 1999));
  CHECK(!capture::rule_active(rule, 2000));
}

TEST_CASE("should_check_rule_file throttles to two seconds",
          "[capture][rule]") {
  CHECK(!capture::should_check_rule_file(1000, 999));
  CHECK(!capture::should_check_rule_file(2999, 1000));
  CHECK(capture::should_check_rule_file(3000, 1000));
}

TEST_CASE("ISO UTC timestamps round-trip", "[capture][rule]") {
  const auto ms = capture::parse_iso_utc("2026-12-31T23:59:59Z");
  REQUIRE(ms.has_value());
  CHECK(capture::format_iso_utc(*ms) == "2026-12-31T23:59:59.000Z");

  const auto with_millis = capture::parse_iso_utc("2026-01-01T00:00:00.500Z");
  REQUIRE(with_millis.has_value());
  CHECK(*with_millis == 1767225600500);
  CHECK(*ms == 1798761599000);  // 2026-12-31T23:59:59Z

  CHECK(!capture::parse_iso_utc("2026-12-31T23:59:59").has_value());
  CHECK(!capture::parse_iso_utc("2026-13-01T00:00:00Z").has_value());
  CHECK(!capture::parse_iso_utc("2026-02-30T00:00:00Z").has_value());
  CHECK(!capture::parse_iso_utc("2026-12-31T24:00:00Z").has_value());
}

TEST_CASE("stamp_changed detects every identity change", "[capture][rule]") {
  const capture::FileStamp base{100, 500, 12345, 42};

  capture::FileStamp same = base;
  CHECK(!capture::stamp_changed(base, same));

  // A rule switched within the same second: only the nanoseconds differ.
  same = base;
  same.mtime_nsec = 501;
  CHECK(capture::stamp_changed(base, same));

  same = base;
  same.inode = 12346;
  CHECK(capture::stamp_changed(base, same));

  same = base;
  same.size = 43;
  CHECK(capture::stamp_changed(base, same));

  same = base;
  same.mtime_sec = 101;
  CHECK(capture::stamp_changed(base, same));
}
