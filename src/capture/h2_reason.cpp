#include "h2_reason.h"

/*
 * `ngx_http_v2.h` uses the stream priority types, which `ngx_http.h` includes
 * only when NGINX was configured with HTTP/2. This module build is not, so
 * include the priority header here first. The header appeared in NGINX
 * 1.31.7; older versions do not use those types in `ngx_http_v2.h`.
 */
extern "C" {
#if NGX_VERSION_NUMBER >= 1031007
#include <ngx_http_priority.h>
#endif
#include <ngx_http_v2.h>
}

namespace datadog::nginx::capture::h2 {
namespace {

constexpr size_t kMaxBreakingNameLength = 1024;

}  // namespace

bool is_http2(ngx_http_request_t *request) {
  return request->stream != nullptr;
}

int64_t stream_id(ngx_http_request_t *request) {
  if (request->stream == nullptr || request->stream->node == nullptr) {
    return -1;
  }
  return static_cast<int64_t>(request->stream->node->id);
}

bool breaking_header_name(ngx_http_request_t *request, ngx_str_t *name) {
  if (request->stream == nullptr || request->stream->connection == nullptr) {
    return false;
  }
  const auto *connection = request->stream->connection;
  // `parse_name` is set while a field name is being read: `state.header.name`
  // is then the previous field's.
  if (connection->state.parse_name) return false;
  if (connection->state.header.name.data == nullptr ||
      connection->state.header.name.len == 0 ||
      connection->state.header.name.len > kMaxBreakingNameLength) {
    return false;
  }
  *name = connection->state.header.name;
  return true;
}

}  // namespace datadog::nginx::capture::h2
