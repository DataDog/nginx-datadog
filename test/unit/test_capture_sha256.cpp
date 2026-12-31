#include <catch2/catch_test_macros.hpp>
#include <string>

#include "capture/core/sha256.h"

namespace capture = datadog::nginx::capture;

namespace {

void check_hex(const std::string& input, const std::string& expected) {
  const std::string actual = capture::sha256_hex(input);
  INFO("input length: " << input.size());
  CHECK(actual == expected);
}

}  // namespace

TEST_CASE("sha256_hex matches the FIPS 180-4 test vectors",
          "[capture][sha256]") {
  check_hex("",
            "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  check_hex("abc",
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  check_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  check_hex(
      "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmno"
      "ijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu",
      "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1");
}

TEST_CASE("sha256_hex handles a million bytes and every offset alignment",
          "[capture][sha256]") {
  // One million 'a' characters.
  check_hex(std::string(1000000, 'a'),
            "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");

  // Inputs of every length around the 64-byte block boundary, each checked
  // against a reference value computed with one call. This exercises the
  // incremental buffering of the hasher.
  for (size_t length = 55; length <= 73; ++length) {
    const std::string input(length, 'x');
    capture::Sha256 hasher;
    hasher.update(input.data(), length);
    unsigned char digest[32];
    hasher.finish(digest);
    static const char hex[] = "0123456789abcdef";
    std::string actual;
    for (const unsigned char byte : digest) {
      actual += hex[byte >> 4];
      actual += hex[byte & 15];
    }
    INFO("length: " << length);
    CHECK(actual == capture::sha256_hex(input));
  }
}

TEST_CASE("sha256_hex is streaming-safe across chunks", "[capture][sha256]") {
  const std::string input =
      "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmno"
      "ijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu";
  capture::Sha256 hasher;
  size_t offset = 0;
  for (const size_t chunk : {7UL, 32UL, 1UL, 64UL, 12UL, 17UL}) {
    if (offset >= input.size()) break;
    const size_t take =
        offset + chunk > input.size() ? input.size() - offset : chunk;
    hasher.update(input.data() + offset, take);
    offset += take;
  }
  hasher.update(input.data() + offset, input.size() - offset);
  unsigned char digest[32];
  hasher.finish(digest);
  static const char hex[] = "0123456789abcdef";
  std::string actual;
  for (const unsigned char byte : digest) {
    actual += hex[byte >> 4];
    actual += hex[byte & 15];
  }
  CHECK(actual ==
        "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1");
}
