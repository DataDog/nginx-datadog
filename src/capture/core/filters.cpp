#include "filters.h"

namespace datadog::nginx::capture {
namespace {

char to_lower_ascii(char c) {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

}  // namespace

bool path_matches(std::string_view prefix, std::string_view raw_url) {
  const std::string_view path = raw_url.substr(0, raw_url.find('?'));
  if (prefix.size() > path.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    if (to_lower_ascii(prefix[i]) != to_lower_ascii(path[i])) return false;
  }
  return true;
}

bool status_passes(int status_min, int status) { return status >= status_min; }

}  // namespace datadog::nginx::capture
