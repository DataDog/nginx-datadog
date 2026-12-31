#pragma once

#include <string>
#include <vector>

#include "rule.h"

namespace datadog::nginx::capture {

// Lower-case names to mask: the built-ins (authorization,
// proxy-authorization, cookie, set-cookie) plus the rule's `mask_headers`. A
// rule's list adds to the built-ins.
std::vector<std::string> effective_mask_list(const Rule &rule);

}  // namespace datadog::nginx::capture
