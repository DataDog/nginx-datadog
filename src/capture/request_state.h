#pragma once

#include <sys/types.h>

#include <cstddef>

extern "C" {
#include <ngx_core.h>
#include <ngx_http.h>
}

namespace datadog::nginx::capture {

// Per-request capture state. The shared nginx module ctx is owned by request
// tracing, so capture keeps its state in its own object, allocated from the
// request's pool and registered in the per-worker request registry (see
// `worker_state.h`). The registry entry is removed by a pool cleanup, so a
// request that never reaches the log phase cannot leak.
struct RequestState {
  // The request this state belongs to; the pool cleanup needs it to leave
  // the per-worker registry.
  ngx_http_request_t *request;
  // Body bytes seen by the body filter, up to the capture cap.
  u_char *body;
  size_t body_length;
  // Body bytes that arrived already buffered with the request headers.
  u_char *with_headers;
  size_t with_headers_length;
  // As declared by the client. NGINX lowers
  // `r->headers_in.content_length_n` while it drains a body.
  off_t content_length;
  unsigned body_cut : 1;
};

// Allocate, register and install the pool cleanup. Returns nullptr when the
// allocation fails.
RequestState *attach_request_state(ngx_http_request_t *request);

// The state attached to `request`, or nullptr.
RequestState *find_request_state(ngx_http_request_t *request);

}  // namespace datadog::nginx::capture
