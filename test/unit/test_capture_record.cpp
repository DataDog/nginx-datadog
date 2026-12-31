#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

#include "capture/core/filters.h"
#include "capture/core/reason.h"
#include "capture/core/record_v4.h"
#include "capture/core/rule.h"

namespace capture = datadog::nginx::capture;

namespace {

capture::SnapshotV4 basic_snapshot() {
  capture::SnapshotV4 snap;
  snap.timestamp_ms = 1767225600000;  // 2026-01-01T00:00:00.000Z
  snap.rule_id = "rule-1";
  snap.server = "nginx/1.30.9";
  snap.pid = 42;
  snap.request_id = "req-1";
  snap.connection = 7;
  snap.connection_request = 3;
  snap.client_ip = "10.0.0.1";
  snap.client_port = 55555;
  snap.method = "POST";
  snap.url = "/api/echo?x=1";
  snap.version = "1.1";
  snap.headers.push_back(
      capture::make_header("Host", "example.com", {"authorization"}));
  snap.headers.push_back(capture::make_header("Authorization", "Bearer secret",
                                              {"authorization"}));
  snap.headers_total_bytes = capture::headers_total_bytes(
      snap.method, snap.url, snap.version, snap.headers);
  snap.body = "hello";
  return snap;
}

std::string field(const std::string& line, const std::string& name) {
  const auto pos = line.find("\"" + name + "\":");
  if (pos == std::string::npos) return "";
  auto value = line.substr(pos + name.size() + 3);
  if (value[0] == '"') {
    return value.substr(1, value.find('"', 1) - 1);
  }
  const auto end = value.find_first_of(",}\n");
  return value.substr(0, end);
}

}  // namespace

TEST_CASE("build_record_line_v4 emits one poc.v4 JSON line",
          "[capture][record]") {
  const auto snap = basic_snapshot();
  capture::OutcomeV4 outcome;
  outcome.status = 200;

  const std::string line =
      capture::build_record_line_v4(snap, outcome, capture::kMaxLineBytes);
  REQUIRE(!line.empty());
  CHECK(line.back() == '\n');
  CHECK(line.find(R"("schema":"poc.v4")") != std::string::npos);
  CHECK(line.find(R"("source":"nginx-module")") != std::string::npos);
  CHECK(field(line, "rule_id") == "rule-1");
  CHECK(field(line, "server") == "nginx/1.30.9");
  CHECK(field(line, "method") == "POST");
  CHECK(field(line, "url") == "/api/echo?x=1");
  CHECK(field(line, "version") == "1.1");
  CHECK(field(line, "status_code") == "200");
  CHECK(field(line, "timestamp") == "2026-01-01T00:00:00.000Z");
  CHECK(field(line, "message") == "http capture: POST /api/echo -> 200");
  CHECK(field(line, "body") == "hello");
  CHECK(field(line, "body_source") == "none");
  CHECK(field(line, "body_truncated") == "false");
  // SHA-256 of "hello".
  CHECK(field(line, "body_sha256") ==
        "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824");
  // Authorization is masked, Host is not.
  CHECK(
      line.find(
          R"({"name":"Authorization","value":"<masked>","size":13,"masked":true})") !=
      std::string::npos);
  CHECK(line.find(R"({"name":"Host","value":"example.com","size":11})") !=
        std::string::npos);
  // HTTP/1.1: no stream id, no reason.
  CHECK(field(line, "h2_stream_id") == "null");
  CHECK(field(line, "reason") == "null");
  CHECK(field(line, "rejected_by") == "null");
}

TEST_CASE("build_record_line_v4 reports a reason when set",
          "[capture][record]") {
  const auto snap = basic_snapshot();
  capture::OutcomeV4 outcome;
  outcome.status = 413;

  capture::ReasonInputs in;
  in.status = 413;
  const auto classified = capture::classify_reason(in);
  outcome.reason = std::string(classified.reason);
  outcome.rejected_by = std::string(classified.rejected_by);

  const std::string line =
      capture::build_record_line_v4(snap, outcome, capture::kMaxLineBytes);
  CHECK(field(line, "reason") == "body_too_large");
  CHECK(field(line, "rejected_by") == "nginx");
}

TEST_CASE("build_record_line_v4 reports an HTTP/2 stream id",
          "[capture][record]") {
  auto snap = basic_snapshot();
  snap.version = "2.0";
  snap.h2_stream_id = 11;
  const std::string line = capture::build_record_line_v4(
      snap, capture::OutcomeV4{}, capture::kMaxLineBytes);
  CHECK(field(line, "h2_stream_id") == "11");
}

TEST_CASE("build_record_line_v4 marks a body cut at the cap",
          "[capture][record]") {
  auto snap = basic_snapshot();
  snap.body = std::string(65536, 'a') + "overflow";
  snap.body_cut_at_cap = true;
  const std::string line = capture::build_record_line_v4(
      snap, capture::OutcomeV4{}, capture::kMaxLineBytes);
  CHECK(field(line, "body_captured_size") == "65536");
  CHECK(field(line, "body_truncated") == "true");
}

TEST_CASE("build_record_line_v4 drops the body when the line is too large",
          "[capture][record]") {
  auto snap = basic_snapshot();
  snap.body = std::string(2000, 'a');
  const capture::OutcomeV4 outcome;

  // Fits with the body.
  std::string line = capture::build_record_line_v4(snap, outcome, 100000);
  CHECK(field(line, "body") == std::string(2000, 'a'));
  CHECK(line.find("\"body_dropped\"") == std::string::npos);

  // Does not fit with the body, but fits without it: the line without the
  // body is 2000 bytes shorter (the quotes stay).
  const size_t limit_without_body = line.size() - 1;
  line = capture::build_record_line_v4(snap, outcome, limit_without_body);
  CHECK(field(line, "body") == "");
  CHECK(line.find(R"("body_dropped":"line_too_large")") != std::string::npos);

  // Does not fit even without the body.
  line = capture::build_record_line_v4(snap, outcome, 10);
  CHECK(line.empty());
}

TEST_CASE("build_record_line_v4 truncates header lists over 64 KiB",
          "[capture][record]") {
  auto snap = basic_snapshot();
  snap.headers.clear();
  snap.headers.push_back(
      capture::make_header("X-Big", std::string(70000, 'b'), {}));
  const std::string line = capture::build_record_line_v4(
      snap, capture::OutcomeV4{}, capture::kMaxLineBytes);
  CHECK(field(line, "headers_truncated") == "true");
}

TEST_CASE("build_record_line_v4 reports a declared body size and a cut body",
          "[capture][record]") {
  auto snap = basic_snapshot();
  snap.body_declared_size = 1000;
  snap.body = "partial";
  const std::string line = capture::build_record_line_v4(
      snap, capture::OutcomeV4{}, capture::kMaxLineBytes);
  CHECK(field(line, "body_declared_size") == "1000");
  CHECK(field(line, "body_truncated") == "true");
}

TEST_CASE("build_record_line_v4 includes a breaking header",
          "[capture][record]") {
  auto snap = basic_snapshot();
  capture::BreakingV4 breaking;
  breaking.name = "X-Big";
  breaking.value = "partial-value";
  breaking.bytes_seen = 5000;
  snap.breaking = breaking;
  const std::string line = capture::build_record_line_v4(
      snap, capture::OutcomeV4{}, capture::kMaxLineBytes);
  CHECK(
      line.find(R"("breaking_header":{"name":"X-Big","value":"partial-value",)"
                R"("bytes_seen":5000,"masked":false})") != std::string::npos);
}

TEST_CASE("path_matches matches the path prefix case-insensitively",
          "[capture][filters]") {
  CHECK(capture::path_matches("/", "/anything?query=1"));
  CHECK(capture::path_matches("/api/", "/API/echo?x=1"));
  CHECK(capture::path_matches("/api", "/api"));
  CHECK(!capture::path_matches("/api/", "/apix/echo"));
  CHECK(!capture::path_matches("/longer-prefix", "/short"));
  // The query string is not part of the match.
  CHECK(capture::path_matches("/api", "/api?x=/other"));
}

TEST_CASE("status_passes honors the minimum", "[capture][filters]") {
  CHECK(capture::status_passes(0, 200));
  CHECK(capture::status_passes(400, 413));
  CHECK(!capture::status_passes(500, 413));
}
