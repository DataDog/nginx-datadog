#include "utf8.h"

namespace datadog::nginx::capture {
namespace {

const char kReplacement[] = "\xEF\xBF\xBD";

// Returns the length of the valid sequence starting at `p` (1..4), or 0 if
// invalid. `*truncated` is set when the sequence is a valid prefix cut by the
// end of the input.
size_t sequence_length(const unsigned char *p, size_t left, bool *truncated) {
  *truncated = false;
  const unsigned char c = p[0];
  if (c < 0x80) return 1;
  size_t need = 0;
  unsigned low = 0x80;
  unsigned high = 0xBF;
  if (c >= 0xC2 && c <= 0xDF) {
    need = 2;
  } else if (c == 0xE0) {
    need = 3;
    low = 0xA0;
  } else if (c >= 0xE1 && c <= 0xEC) {
    need = 3;
  } else if (c == 0xED) {
    need = 3;
    high = 0x9F;
  } else if (c >= 0xEE && c <= 0xEF) {
    need = 3;
  } else if (c == 0xF0) {
    need = 4;
    low = 0x90;
  } else if (c >= 0xF1 && c <= 0xF3) {
    need = 4;
  } else if (c == 0xF4) {
    need = 4;
    high = 0x8F;
  } else {
    return 0;
  }

  for (size_t i = 1; i < need; ++i) {
    if (i >= left) {
      *truncated = true;
      return 0;
    }
    const unsigned char next = p[i];
    const unsigned low_bound = (i == 1) ? low : 0x80;
    const unsigned high_bound = (i == 1) ? high : 0xBF;
    if (next < low_bound || next > high_bound) return 0;
  }
  return need;
}

}  // namespace

std::string decode_utf8_lossy(std::string_view bytes, bool *lossy) {
  if (lossy) *lossy = false;
  std::string out;
  out.reserve(bytes.size());
  const unsigned char *p =
      reinterpret_cast<const unsigned char *>(bytes.data());
  const size_t n = bytes.size();
  size_t i = 0;
  while (i < n) {
    bool truncated = false;
    const size_t length = sequence_length(p + i, n - i, &truncated);
    if (length > 0) {
      out.append(bytes.data() + i, length);
      i += length;
      continue;
    }
    if (lossy) *lossy = true;
    out += kReplacement;
    if (truncated) {
      // The cut character: one replacement for the whole incomplete prefix.
      i = n;
    } else {
      i++;
      // Collapse a run of stray continuation bytes into one replacement.
      while (i < n && p[i] >= 0x80 && p[i] <= 0xBF) i++;
    }
  }
  return out;
}

}  // namespace datadog::nginx::capture
