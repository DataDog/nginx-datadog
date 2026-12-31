#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

#include "capture/core/mask.h"
#include "capture/core/record.h"

namespace capture = datadog::nginx::capture;

TEST_CASE("effective_mask_list always includes the built-ins",
          "[capture][mask]") {
  capture::Rule rule;
  rule.rule_id = "r";
  const auto masks = capture::effective_mask_list(rule);
  const std::vector<std::string> builtins = {
      "authorization", "proxy-authorization", "cookie", "set-cookie"};
  for (const auto& builtin : builtins) {
    bool found = false;
    for (const auto& name : masks) found = found || name == builtin;
    CHECK(found);
  }
}

TEST_CASE(
    "effective_mask_list adds the rule's names lower-cased, without "
    "duplicates",
    "[capture][mask]") {
  capture::Rule rule;
  rule.rule_id = "r";
  rule.mask_headers = {"X-Secret", "AUTHORIZATION", "x-secret"};
  const auto masks = capture::effective_mask_list(rule);
  REQUIRE(masks.size() == 5);
  CHECK(masks[4] == "x-secret");
  // "authorization" was already present, so only one extra name was added.
  size_t authorization_count = 0;
  for (const auto& name : masks) {
    if (name == "authorization") authorization_count++;
  }
  CHECK(authorization_count == 1);
}

TEST_CASE("make_header masks by lower-case name and keeps the original size",
          "[capture][mask]") {
  const std::vector<std::string> masks = {"authorization", "cookie"};

  auto header = capture::make_header("Authorization", "Bearer secret", masks);
  CHECK(header.name == "Authorization");
  CHECK(header.masked);
  CHECK(header.value == "<masked>");
  CHECK(header.size == 13);

  header = capture::make_header("COOKIE", "a=b", masks);
  CHECK(header.masked);
  CHECK(header.value == "<masked>");
  CHECK(header.size == 3);

  header = capture::make_header("Accept", "*/*", masks);
  CHECK(!header.masked);
  CHECK(header.value == "*/*");
  CHECK(header.size == 3);
}
