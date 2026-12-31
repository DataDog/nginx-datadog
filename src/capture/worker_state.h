#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "capture/core/mask.h"
#include "capture/core/rule.h"

extern "C" {
#include <ngx_core.h>
#include <ngx_http.h>
}

#include "datadog_conf.h"
#include "request_state.h"

namespace datadog::nginx::capture {

// Each error kind is logged once per worker.
constexpr unsigned kErrorRuleStat = 0x01;
constexpr unsigned kErrorRuleRead = 0x02;
constexpr unsigned kErrorRuleInvalid = 0x04;
constexpr unsigned kErrorOpen = 0x08;
constexpr unsigned kErrorWrite = 0x10;
constexpr unsigned kErrorBuild = 0x20;
constexpr unsigned kErrorAlloc = 0x40;

// The active rule and the mask list derived from it. Capture is off when
// there is none.
struct ActiveRule {
  Rule rule;
  std::vector<std::string> mask_list;
};

// Per-worker capture state: the loaded rule, the rule-file stamp, the output
// file and the once-only error flags. One instance per worker process,
// stored in this module.
class WorkerState {
 public:
  // Open the output file for this worker. No output directory or no rule
  // file configured: capture stays off (records are dropped).
  void init(ngx_cycle_t *cycle, const datadog_main_conf_t &main_conf);
  // Close the output file and drop the loaded rule.
  void exit();

  // The active rule, or nothing when capture is off. Re-checks the rule file
  // at most every two seconds, on its modification time to the nanosecond,
  // inode and size.
  const ActiveRule *current_rule(ngx_http_request_t *request);

  // Write one JSONL record. Honors the rule's `max_records` and the overall
  // file size cap. Returns false when the record was dropped.
  bool write_line(ngx_log_t *log, const ActiveRule &rule, const char *line,
                  size_t length);

  RequestState *find_request(ngx_http_request_t *request) const;
  void add_request(ngx_http_request_t *request, RequestState *state);
  void remove_request(ngx_http_request_t *request);

  // Log `what` as an error, at most once per worker per `kind`.
  bool log_error_once(ngx_log_t *log, unsigned kind, const char *what);

 private:
  void reload_rule(ngx_log_t *log, const ngx_str_t &path,
                   const FileStamp &stamp);

  std::optional<ActiveRule> loaded_rule_;
  FileStamp rule_stamp_ = {};
  bool have_stamp_ = false;
  int64_t last_check_ms_ = 0;
  uint64_t records_ = 0;
  ngx_fd_t output_fd_ = NGX_INVALID_FILE;
  off_t file_bytes_ = 0;
  unsigned errors_logged_ = 0;
  // The capture state of the requests in flight, keyed by request pointer.
  // Entries are removed by the requests' pool cleanup handlers.
  std::unordered_map<ngx_http_request_t *, RequestState *> requests_;
};

// The worker state of this worker process.
WorkerState &worker_state();

}  // namespace datadog::nginx::capture
