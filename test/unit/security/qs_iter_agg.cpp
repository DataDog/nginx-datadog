#include <catch2/catch_test_macros.hpp>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "security/decode.h"

namespace dnsec = datadog::nginx::security;

using namespace std::literals::string_view_literals;

namespace {
using Pairs = std::vector<std::pair<std::string, std::string>>;

// Builds an aggregate with one iter per input string.
dnsec::qs_iter_agg make_agg(std::vector<std::string_view> inputs,
                            dnsec::DdwafMemres &memres) {
  dnsec::qs_iter_agg agg;
  for (std::string_view input : inputs) {
    agg.add(std::make_unique<dnsec::QueryStringIter>(
        input, memres, ';', dnsec::QueryStringIter::trim_mode::do_trim));
  }
  return agg;
}

// Reads all pairs from the current position to the end.
Pairs drain(dnsec::qs_iter_agg &agg) {
  Pairs result;
  for (; !agg.ended(); ++agg) {
    std::pair<std::string_view, std::string_view> kv = *agg;
    result.emplace_back(kv.first, kv.second);
  }
  return result;
}

// Iterating right after add() and after reset() must give the same pairs.
Pairs drain_twice(dnsec::qs_iter_agg &agg) {
  Pairs first = drain(agg);
  agg.reset();
  Pairs second = drain(agg);
  CHECK(first == second);
  return first;
}
}  // namespace

TEST_CASE("qs_iter_agg: no iters", "[qs_iter_agg]") {
  dnsec::DdwafMemres memres;
  dnsec::qs_iter_agg agg = make_agg({}, memres);
  CHECK(agg.ended());
  CHECK(drain_twice(agg).empty());
}

TEST_CASE("qs_iter_agg: one empty iter", "[qs_iter_agg]") {
  dnsec::DdwafMemres memres;
  dnsec::qs_iter_agg agg = make_agg({""sv}, memres);
  CHECK(agg.ended());
  CHECK(drain_twice(agg).empty());
}

TEST_CASE("qs_iter_agg: only empty iters", "[qs_iter_agg]") {
  dnsec::DdwafMemres memres;
  dnsec::qs_iter_agg agg = make_agg({""sv, ""sv, ""sv}, memres);
  CHECK(agg.ended());
  CHECK(drain_twice(agg).empty());
}

TEST_CASE("qs_iter_agg: empty iter first", "[qs_iter_agg]") {
  dnsec::DdwafMemres memres;
  dnsec::qs_iter_agg agg = make_agg({""sv, "a=b"sv}, memres);
  REQUIRE(!agg.ended());
  CHECK(agg.cur_key() == "a");
  CHECK(drain_twice(agg) == Pairs{{"a", "b"}});
}

TEST_CASE("qs_iter_agg: empty iter last", "[qs_iter_agg]") {
  dnsec::DdwafMemres memres;
  dnsec::qs_iter_agg agg = make_agg({"a=b"sv, ""sv}, memres);
  CHECK(drain_twice(agg) == Pairs{{"a", "b"}});
}

TEST_CASE("qs_iter_agg: empty iters between others", "[qs_iter_agg]") {
  dnsec::DdwafMemres memres;
  dnsec::qs_iter_agg agg =
      make_agg({""sv, ""sv, "a=b"sv, ""sv, "c=d; a=e"sv, ""sv}, memres);
  CHECK(drain_twice(agg) == Pairs{{"a", "b"}, {"c", "d"}, {"a", "e"}});
}

TEST_CASE("qs_iter_agg: add after the end", "[qs_iter_agg]") {
  dnsec::DdwafMemres memres;
  dnsec::qs_iter_agg agg = make_agg({"a=b"sv}, memres);
  CHECK(drain(agg) == Pairs{{"a", "b"}});
  REQUIRE(agg.ended());

  // An empty iter added at the end keeps the aggregate ended.
  agg.add(std::make_unique<dnsec::QueryStringIter>(
      ""sv, memres, ';', dnsec::QueryStringIter::trim_mode::do_trim));
  CHECK(agg.ended());

  // A non-empty iter added at the end becomes the current one.
  agg.add(std::make_unique<dnsec::QueryStringIter>(
      "c=d"sv, memres, ';', dnsec::QueryStringIter::trim_mode::do_trim));
  REQUIRE(!agg.ended());
  CHECK(drain(agg) == Pairs{{"c", "d"}});
}
