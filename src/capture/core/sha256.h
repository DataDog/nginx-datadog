#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace datadog::nginx::capture {

// SHA-256 hasher (FIPS 180-4), self-contained: no external dependency.
class Sha256 {
 public:
  Sha256();

  void update(const void *data, size_t size);
  // Writes the 32-byte digest into `out` and resets the hasher.
  void finish(unsigned char out[32]);

 private:
  void process_block(const unsigned char *block);

  uint32_t state_[8];
  uint64_t total_bits_ = 0;
  unsigned char buffer_[64];
  size_t buffered_ = 0;
};

// Lower-case hex SHA-256 of the bytes. Returns an empty string on failure
// (which cannot happen; kept for interface parity).
std::string sha256_hex(std::string_view bytes);

}  // namespace datadog::nginx::capture
