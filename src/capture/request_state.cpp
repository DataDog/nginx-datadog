#include "request_state.h"

#include "worker_state.h"

namespace datadog::nginx::capture {
namespace {

void remove_from_registry(void *data) {
  auto *state = static_cast<RequestState *>(data);
  // The request pointer is not available here, so the state carries it.
  worker_state().remove_request(state->request);
}

}  // namespace

RequestState *attach_request_state(ngx_http_request_t *request) {
  auto *state = static_cast<RequestState *>(
      ngx_pcalloc(request->pool, sizeof(RequestState)));
  if (state == nullptr) return nullptr;
  state->request = request;

  ngx_pool_cleanup_t *cleanup = ngx_pool_cleanup_add(request->pool, 0);
  if (cleanup == nullptr) return nullptr;
  cleanup->handler = remove_from_registry;
  cleanup->data = state;

  worker_state().add_request(request, state);
  return state;
}

RequestState *find_request_state(ngx_http_request_t *request) {
  return worker_state().find_request(request);
}

}  // namespace datadog::nginx::capture
