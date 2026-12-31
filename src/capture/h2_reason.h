#pragma once

#include <cstdint>

extern "C" {
#include <ngx_core.h>
#include <ngx_http.h>
}

namespace datadog::nginx::capture::h2 {

// Whether the request came in over HTTP/2.
bool is_http2(const ngx_http_request_t *request);

// The HTTP/2 stream id, or -1 when the request is not HTTP/2.
int64_t stream_id(ngx_http_request_t *request);

/*
 * The name of the header field NGINX was reading when it gave up, if it can
 * be known. Returns false when the request is not HTTP/2, the connection is
 * gone, or the parser is not between fields.
 *
 * A request line that never parsed, or a header table that was never set up,
 * must be rejected by the caller before this read (see the lifetime guard in
 * the log handler): NGINX never resets `h2c->state.header` between header
 * blocks, so a stream closed before its first field would otherwise read a
 * name that lives in the pool of an earlier, already destroyed stream. Do
 * not remove that guard.
 */
bool breaking_header_name(ngx_http_request_t *request, ngx_str_t *name);

}  // namespace datadog::nginx::capture::h2
