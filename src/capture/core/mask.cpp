#include "mask.h"

#include <algorithm>

namespace datadog::nginx::capture {

std::vector<std::string> effective_mask_list(const Rule &rule) {
  std::vector<std::string> names = {"authorization", "proxy-authorization",
                                    "cookie", "set-cookie"};
  for (const auto &header : rule.mask_headers) {
    std::string lower = header;
    for (char &c : lower) {
      if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    if (std::find(names.begin(), names.end(), lower) == names.end()) {
      names.push_back(lower);
    }
  }
  return names;
}

}  // namespace datadog::nginx::capture
