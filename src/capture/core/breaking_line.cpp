#include "breaking_line.h"

namespace datadog::nginx::capture {
namespace {

bool is_masked(std::string_view name,
               const std::vector<std::string> &mask_lower) {
  for (const auto &entry : mask_lower) {
    if (entry.size() != name.size()) continue;
    bool same = true;
    for (size_t i = 0; i < entry.size() && same; ++i) {
      char c = name[i];
      if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
      same = c == entry[i];
    }
    if (same) return true;
  }
  return false;
}

bool is_token(std::string_view name) {
  if (name.empty() || name.size() > 256) return false;
  for (const char c : name) {
    const bool ok =
        (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
        (c >= 'A' && c <= 'Z') ||
        std::string_view("!#$%&'*+-.^_`|~").find(c) != std::string_view::npos;
    if (!ok) return false;
  }
  return true;
}

}  // namespace

BreakingHeader parse_breaking_line(std::string_view raw, size_t value_cap,
                                   const std::vector<std::string> &mask_lower) {
  BreakingHeader header;
  const size_t end = raw.find_first_of("\r\n");
  if (end != std::string_view::npos) raw = raw.substr(0, end);
  const size_t colon = raw.find(':');
  // Not "token:" (no colon, a space or a control character in the name, a
  // pointer into the middle of a line): nothing of it is reported, because
  // masking works on the name and the name is not trustworthy.
  if (colon == std::string_view::npos || !is_token(raw.substr(0, colon))) {
    return header;
  }
  const std::string_view name = raw.substr(0, colon);
  std::string_view value = raw.substr(colon + 1);
  while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) {
    value.remove_prefix(1);
  }
  header.valid = true;
  header.name = std::string(name);
  header.bytes_seen = value.size();
  header.masked = is_masked(name, mask_lower);
  if (header.masked) {
    header.value = "<masked>";
  } else {
    header.value = std::string(value.substr(0, value_cap));
  }
  return header;
}

}  // namespace datadog::nginx::capture
