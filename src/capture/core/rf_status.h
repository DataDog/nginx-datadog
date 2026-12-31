#pragma once

#include <optional>
#include <string_view>

namespace datadog::nginx::capture {

// Maps a request-filtering status and substatus to a short reason, or nothing
// when the pair is not a request-filtering rejection.
std::optional<std::string_view> request_filtering_reason(
    unsigned short status, unsigned short substatus);

}  // namespace datadog::nginx::capture
