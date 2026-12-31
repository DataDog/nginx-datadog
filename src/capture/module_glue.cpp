#include "module_glue.h"

#include <string>
#include <string_view>
#include <vector>

#include "capture/core/breaking_line.h"
#include "capture/core/filters.h"
#include "capture/core/mask.h"
#include "capture/core/reason.h"
#include "capture/core/record_v4.h"
#include "capture/core/rule.h"
#include "datadog_conf.h"
#include "h2_reason.h"
#include "ngx_http_datadog_module.h"
#include "request_state.h"
#include "worker_state.h"

extern "C" {
#include <nginx.h>
#include <ngx_http.h>
}

namespace datadog::nginx::capture {
namespace {

constexpr size_t kBreakingValueCap = 8192;

ngx_http_request_body_filter_pt next_request_body_filter = nullptr;
ngx_int_t request_id_variable_index = NGX_ERROR;

int64_t now_ms() {
  struct timeval tv;
  ngx_gettimeofday(&tv);
  return static_cast<int64_t>(tv.tv_sec) * 1000 + tv.tv_usec / 1000;
}

std::string to_string(const ngx_str_t &value) {
  return std::string(reinterpret_cast<const char *>(value.data), value.len);
}

std::string_view unparsed_uri(const ngx_http_request_t *request) {
  if (request->unparsed_uri.len == 0) return "/";
  return std::string_view(
      reinterpret_cast<const char *>(request->unparsed_uri.data),
      request->unparsed_uri.len);
}

// The $status logic (ngx_http_variables.c). 0: no status (HTTP/2 stream
// closed mid-headers).
unsigned request_status(const ngx_http_request_t *request) {
  if (request->err_status) return request->err_status;
  if (request->headers_out.status) return request->headers_out.status;
  if (request->http_version == NGX_HTTP_VERSION_9) return 9;
  return 0;
}

const char *http_version_string(const ngx_http_request_t *request) {
  if (h2::is_http2(request)) return "2.0";
  switch (request->http_version) {
    case NGX_HTTP_VERSION_11:
      return "1.1";
    case NGX_HTTP_VERSION_10:
      return "1.0";
    default:
      return "0.9";
  }
}

ngx_str_t request_id(const ngx_http_request_t *request) {
  ngx_str_t id = ngx_null_string;
  if (request_id_variable_index == NGX_ERROR) return id;
  const auto *value = ngx_http_get_indexed_variable(
      const_cast<ngx_http_request_t *>(request),
      static_cast<ngx_uint_t>(request_id_variable_index));
  if (value == nullptr || value->not_found || value->len == 0) return id;
  return ngx_str_t{value->len, value->data};
}

std::vector<HeaderEntry> capture_headers(const ngx_list_t &headers,
                                         const ActiveRule &rule) {
  std::vector<HeaderEntry> entries;
  if (headers.last == nullptr) return entries;

  size_t count = 0;
  for (const ngx_list_part_t *part = &headers.part; part != nullptr;
       part = part->next) {
    count += part->nelts;
  }
  entries.reserve(count);

  for (const ngx_list_part_t *part = &headers.part; part != nullptr;
       part = part->next) {
    const auto *elements = static_cast<const ngx_table_elt_t *>(part->elts);
    for (ngx_uint_t i = 0; i < part->nelts; ++i) {
      if (elements[i].hash == 0 || elements[i].key.len == 0) continue;
      entries.push_back(make_header(
          std::string_view(reinterpret_cast<const char *>(elements[i].key.data),
                           elements[i].key.len),
          std::string_view(
              reinterpret_cast<const char *>(elements[i].value.data),
              elements[i].value.len),
          rule.mask_list));
    }
  }
  return entries;
}

// Copy the request body bytes that arrived already buffered with the
// headers (HTTP/1.1 with Content-Length).
void copy_body_bytes_with_headers(ngx_http_request_t *request,
                                  RequestState *state) {
  if (h2::is_http2(request) || request->header_in == nullptr ||
      request->headers_in.content_length_n <= 0 ||
      request->header_in->last <= request->header_in->pos) {
    return;
  }
  size_t length =
      static_cast<size_t>(request->header_in->last - request->header_in->pos);
  if (static_cast<off_t>(length) > request->headers_in.content_length_n) {
    length = static_cast<size_t>(request->headers_in.content_length_n);
  }
  if (length > kMaxBodyBytes) length = kMaxBodyBytes;
  state->with_headers =
      static_cast<u_char *>(ngx_pnalloc(request->pool, length));
  if (state->with_headers == nullptr) {
    worker_state().log_error_once(
        request->connection->log, kErrorAlloc,
        "out of memory, body bytes sent with the headers not captured");
    return;
  }
  std::memcpy(state->with_headers, request->header_in->pos, length);
  state->with_headers_length = length;
}

// Copy the in-memory body bytes up to the cap; pass the chain on unchanged.
ngx_int_t on_request_body_filter(ngx_http_request_t *request,
                                 ngx_chain_t *chain) {
  auto *state = find_request_state(request);
  if (state != nullptr) {
    for (const ngx_chain_t *link = chain; link != nullptr; link = link->next) {
      if (link->buf == nullptr || !ngx_buf_in_memory(link->buf)) continue;
      const size_t size = static_cast<size_t>(ngx_buf_size(link->buf));
      if (size == 0) continue;
      if (state->body == nullptr) {
        state->body =
            static_cast<u_char *>(ngx_pnalloc(request->pool, kMaxBodyBytes));
        if (state->body == nullptr) {
          worker_state().log_error_once(request->connection->log, kErrorAlloc,
                                        "out of memory, body not captured");
          break;
        }
      }
      const size_t room = kMaxBodyBytes - state->body_length;
      if (size > room) {
        std::memcpy(state->body + state->body_length, link->buf->pos, room);
        state->body_length += room;
        state->body_cut = 1;
      } else {
        std::memcpy(state->body + state->body_length, link->buf->pos, size);
        state->body_length += size;
      }
    }
  }
  return next_request_body_filter(request, chain);
}

// The body bytes to record, with their source. Empty when there are none.
std::string_view record_body(const RequestState *state, unsigned status,
                             std::string_view *source, bool *cut_at_cap) {
  *cut_at_cap = false;
  if (state == nullptr) {
    *source = "none";
    return {};
  }
  if (state->body_length > 0) {
    *source = "body_filter";
    *cut_at_cap = state->body_cut != 0;
    return std::string_view(reinterpret_cast<const char *>(state->body),
                            state->body_length);
  }
  if (status == NGX_HTTP_REQUEST_ENTITY_TOO_LARGE &&
      state->with_headers_length > 0) {
    *source = "with_headers";
    return std::string_view(reinterpret_cast<const char *>(state->with_headers),
                            state->with_headers_length);
  }
  *source = "none";
  return {};
}

// Break down the header line the HTTP/1.1 parser was reading into the
// record's breaking header. The raw position is trustworthy only when the
// header buffer filled up (a size failure).
void fill_breaking_header_1_1(ngx_http_request_t *request,
                              const ActiveRule &rule, SnapshotV4 *snapshot) {
  const auto *header_in = request->header_in;
  if (header_in == nullptr) return;
  if (request->header_name_start == nullptr ||
      request->header_name_start < header_in->start ||
      request->header_name_start > header_in->last) {
    return;
  }
  const std::string_view raw(
      reinterpret_cast<const char *>(request->header_name_start),
      static_cast<size_t>(header_in->last - request->header_name_start));
  const BreakingHeader parsed =
      parse_breaking_line(raw, kBreakingValueCap, rule.mask_list);
  if (!parsed.valid || header_in->last != header_in->end) return;

  BreakingV4 breaking;
  breaking.name = parsed.name;
  breaking.value = parsed.value;
  breaking.bytes_seen = parsed.bytes_seen;
  breaking.masked = parsed.masked;
  snapshot->breaking = std::move(breaking);
}

// Same over HTTP/2, from the connection's parser state.
void fill_breaking_header_2(ngx_http_request_t *request, const ActiveRule &rule,
                            SnapshotV4 *snapshot) {
  ngx_str_t name;
  if (!h2::breaking_header_name(request, &name)) return;

  const std::string raw(reinterpret_cast<const char *>(name.data), name.len);
  // A name with a colon in it would parse as a shorter name, so the whole
  // name must come back.
  const BreakingHeader parsed =
      parse_breaking_line(raw + ":", 0, rule.mask_list);
  if (!parsed.valid || parsed.name != raw) return;

  BreakingV4 breaking;
  breaking.name = raw;
  breaking.masked = make_header(raw, {}, rule.mask_list).masked;
  snapshot->breaking = std::move(breaking);
}

// Build one poc.v4 line for the request. Returns an empty string when the
// record does not fit the line limit.
std::string build_record(ngx_http_request_t *request, const ActiveRule &rule,
                         const RequestState *state) {
  const ngx_connection_t *connection = request->connection;
  const unsigned status = request_status(request);
  const bool reading = request->http_state == NGX_HTTP_READING_REQUEST_STATE;

  ReasonInputs reason;
  reason.status = static_cast<int>(status);
  reason.upstream_made = request->upstream_states != nullptr;
  reason.is_h2 = h2::is_http2(request);
  reason.state_reading = reading;

  SnapshotV4 snapshot;
  snapshot.timestamp_ms = now_ms();
  snapshot.rule_id = rule.rule.rule_id;
  snapshot.server = std::string("nginx/") + std::string(NGINX_VERSION);
  snapshot.pid = static_cast<unsigned long>(ngx_pid);
  snapshot.request_id = to_string(request_id(request));
  snapshot.connection = static_cast<int64_t>(connection->number);
  snapshot.connection_request = static_cast<int64_t>(connection->requests);
  snapshot.h2_stream_id = h2::stream_id(request);
  snapshot.client_ip = to_string(connection->addr_text);
  snapshot.client_port =
      static_cast<int>(ngx_inet_get_port(connection->sockaddr));
  snapshot.method = to_string(request->method_name);
  snapshot.url = std::string(unparsed_uri(request));
  snapshot.version = http_version_string(request);
#if (NGX_HTTP_SSL)
  snapshot.tls = connection->ssl != nullptr;
#endif
  snapshot.headers = capture_headers(request->headers_in.headers, rule);
  snapshot.headers_total_bytes = headers_total_bytes(
      snapshot.method, snapshot.url, snapshot.version, snapshot.headers);

  // A body declared by the client: from the state while it is still intact,
  // or from the parsed headers.
  if (state != nullptr && state->content_length >= 0) {
    snapshot.body_declared_size = static_cast<int64_t>(state->content_length);
  } else if (state == nullptr && request->headers_in.content_length_n >= 0) {
    snapshot.body_declared_size =
        static_cast<int64_t>(request->headers_in.content_length_n);
  }
  std::string_view body_source;
  bool body_cut = false;
  const std::string_view body =
      record_body(state, status, &body_source, &body_cut);
  snapshot.body = std::string(body);
  snapshot.body_cut_at_cap = body_cut;
  snapshot.body_source = std::string(body_source);

  // Rejected while the headers were read: the reason comes from the parse
  // state. Outside this state `header_name_start` is stale and the HTTP/2
  // parser state holds the last header of an earlier request.
  if (reading) {
    if (!h2::is_http2(request)) {
      if (request->header_in != nullptr) {
        reason.header_buffer_full =
            request->header_in->last == request->header_in->end;
        reason.header_name_start_null = request->header_name_start == nullptr;
      }
      fill_breaking_header_1_1(request, rule, &snapshot);
    } else {
      fill_breaking_header_2(request, rule, &snapshot);
    }
  }

  OutcomeV4 outcome;
  outcome.status = static_cast<int>(status);
  const auto classified = classify_reason(reason);
  outcome.reason = std::string(classified.reason);
  outcome.rejected_by = std::string(classified.rejected_by);
  outcome.response_headers =
      capture_headers(request->headers_out.headers, rule);
  // Content-Type and Content-Length are not in `headers_out.headers`.
  if (request->headers_out.content_type.len) {
    outcome.response_headers.push_back(make_header(
        "Content-Type",
        std::string_view(reinterpret_cast<const char *>(
                             request->headers_out.content_type.data),
                         request->headers_out.content_type.len),
        rule.mask_list));
  }
  if (request->headers_out.content_length_n >= 0) {
    outcome.response_headers.push_back(make_header(
        "Content-Length", std::to_string(request->headers_out.content_length_n),
        rule.mask_list));
  }

  return build_record_line_v4(snapshot, outcome, kMaxLineBytes);
}

ngx_int_t on_post_read(ngx_http_request_t *request) {
  if (request != request->main) return NGX_DECLINED;

  const ActiveRule *rule = worker_state().current_rule(request);
  if (rule == nullptr) return NGX_DECLINED;
  if (!path_matches(rule->rule.path_prefix, unparsed_uri(request))) {
    return NGX_DECLINED;
  }

  auto *state = attach_request_state(request);
  if (state == nullptr) {
    worker_state().log_error_once(request->connection->log, kErrorAlloc,
                                  "out of memory, request not captured");
    return NGX_DECLINED;
  }
  state->content_length = request->headers_in.content_length_n;
  copy_body_bytes_with_headers(request, state);
  return NGX_DECLINED;
}

ngx_int_t on_log(ngx_http_request_t *request) {
  if (request != request->main) return NGX_OK;

  auto *state = find_request_state(request);
  const bool reading = request->http_state == NGX_HTTP_READING_REQUEST_STATE;

  // No state: only a request rejected while its headers were read is
  // recorded here.
  if (state == nullptr && !reading) return NGX_OK;

  const ActiveRule *rule = worker_state().current_rule(request);
  if (rule == nullptr) return NGX_OK;

  // A request line that never parsed, or a header table that was never set
  // up. This guard also keeps the HTTP/2 read below safe: NGINX never resets
  // the h2 parser state between header blocks, so a stream closed before its
  // first field would otherwise read a name that lives in the pool of an
  // earlier, already destroyed stream. Do not remove it.
  if (request->method_name.len == 0 ||
      request->headers_in.headers.last == nullptr) {
    return NGX_OK;
  }

  const unsigned status = request_status(request);
  if (state == nullptr &&
      !path_matches(rule->rule.path_prefix, unparsed_uri(request))) {
    return NGX_OK;
  }
  // A status of 0 (none) always passes.
  if (status != 0 &&
      !status_passes(rule->rule.status_min, static_cast<int>(status))) {
    return NGX_OK;
  }

  const std::string line = build_record(request, *rule, state);
  if (line.empty()) {
    worker_state().log_error_once(request->connection->log, kErrorBuild,
                                  "record does not fit the line limit");
    return NGX_OK;
  }
  worker_state().write_line(request->connection->log, *rule, line.data(),
                            line.size());
  return NGX_OK;
}

ngx_int_t install_handler(ngx_conf_t *cf,
                          ngx_http_core_main_conf_t *core_main_conf,
                          ngx_http_phases phase, ngx_http_handler_pt handler) {
  auto *slot = static_cast<ngx_http_handler_pt *>(
      ngx_array_push(&core_main_conf->phases[phase].handlers));
  if (slot == nullptr) return NGX_ERROR;
  *slot = handler;
  return NGX_OK;
}

}  // namespace

ngx_int_t init(ngx_conf_t *cf) {
  auto *core_main_conf = static_cast<ngx_http_core_main_conf_t *>(
      ngx_http_conf_get_module_main_conf(cf, ngx_http_core_module));

  ngx_str_t request_id_name = ngx_string("request_id");
  request_id_variable_index = ngx_http_get_variable_index(cf, &request_id_name);

  if (install_handler(cf, core_main_conf, NGX_HTTP_POST_READ_PHASE,
                      on_post_read) != NGX_OK) {
    return NGX_ERROR;
  }
  if (install_handler(cf, core_main_conf, NGX_HTTP_LOG_PHASE, on_log) !=
      NGX_OK) {
    return NGX_ERROR;
  }
  return NGX_OK;
}

void install_request_body_filter() {
  next_request_body_filter = ngx_http_top_request_body_filter;
  ngx_http_top_request_body_filter = on_request_body_filter;
}

void init_worker(ngx_cycle_t *cycle) {
  const auto *main_conf = static_cast<const datadog_main_conf_t *>(
      ngx_http_cycle_get_module_main_conf(cycle, ngx_http_datadog_module));
  if (main_conf == nullptr) return;
  worker_state().init(cycle, *main_conf);
}

void exit_worker() { worker_state().exit(); }

}  // namespace datadog::nginx::capture
