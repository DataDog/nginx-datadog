#include "worker_state.h"

#include <unordered_map>

#include "ngx_http_datadog_module.h"

extern "C" {
#include <ngx_http.h>
}

namespace datadog::nginx::capture {
namespace {

// Each error kind is logged once per worker (the kinds live in
// `worker_state.h`).

constexpr off_t kMaxFileBytes = 100 * 1024 * 1024;
constexpr size_t kMaxRuleFileBytes = 1024 * 1024;

int64_t now_ms() {
  struct timeval tv;
  ngx_gettimeofday(&tv);
  return static_cast<int64_t>(tv.tv_sec) * 1000 + tv.tv_usec / 1000;
}

}  // namespace

static WorkerState worker_state_instance;

WorkerState &worker_state() { return worker_state_instance; }

bool WorkerState::log_error_once(ngx_log_t *log, unsigned kind,
                                 const char *what) {
  if (errors_logged_ & kind) return false;
  errors_logged_ |= kind;
  ngx_log_error(NGX_LOG_ERR, log, ngx_errno,
                "datadog capture: %s (reported once per worker)", what);
  return true;
}

void WorkerState::reload_rule(ngx_log_t *log, const ngx_str_t &path,
                              const FileStamp &stamp) {
  loaded_rule_.reset();
  rule_stamp_ = stamp;
  have_stamp_ = true;
  records_ = 0;

  char path_buffer[NGX_MAX_PATH];
  if (path.len >= sizeof(path_buffer)) {
    log_error_once(log, kErrorRuleRead, "the rule file path is too long");
    return;
  }
  std::memcpy(path_buffer, path.data, path.len);
  path_buffer[path.len] = '\0';

  const ngx_fd_t fd =
      ngx_open_file(path_buffer, NGX_FILE_RDONLY, NGX_FILE_OPEN, 0);
  if (fd == NGX_INVALID_FILE) {
    log_error_once(log, kErrorRuleRead,
                   "cannot open the rule file, capture is off");
    return;
  }
  auto *buffer = static_cast<u_char *>(ngx_alloc(kMaxRuleFileBytes, log));
  if (buffer == nullptr) {
    ngx_close_file(fd);
    return;
  }
  const ssize_t n = ngx_read_fd(fd, buffer, kMaxRuleFileBytes);
  ngx_close_file(fd);
  if (n < 0) {
    ngx_free(buffer);
    log_error_once(log, kErrorRuleRead,
                   "cannot read the rule file, capture is off");
    return;
  }

  std::string error;
  auto rule =
      parse_rule(std::string_view(reinterpret_cast<const char *>(buffer),
                                  static_cast<size_t>(n)),
                 &error);
  ngx_free(buffer);
  if (!rule) {
    if (log_error_once(log, kErrorRuleInvalid,
                       "the rule file is invalid, capture is off")) {
      ngx_log_error(NGX_LOG_ERR, log, 0, "datadog capture: rule error: %s",
                    error.c_str());
    }
    return;
  }
  ActiveRule active;
  active.rule = std::move(*rule);
  active.mask_list = effective_mask_list(active.rule);
  loaded_rule_ = std::move(active);
}

const ActiveRule *WorkerState::current_rule(ngx_http_request_t *request) {
  const auto *main_conf = static_cast<const datadog_main_conf_t *>(
      ngx_http_get_module_main_conf(request, ngx_http_datadog_module));
  if (main_conf == nullptr || main_conf->capture_rule_file.len == 0) {
    return nullptr;
  }

  const int64_t now = now_ms();
  if (should_check_rule_file(now, last_check_ms_)) {
    last_check_ms_ = now;
    ngx_file_info_t file_info;
    if (ngx_file_info(main_conf->capture_rule_file.data, &file_info) ==
        NGX_FILE_ERROR) {
      loaded_rule_.reset();
      have_stamp_ = false;
      log_error_once(request->connection->log, kErrorRuleStat,
                     "rule file not found, capture is off");
      return nullptr;
    }
    /*
     * Seconds are not enough: a rule switched on and off within one second
     * has the same modification time in seconds. Compare the time to the
     * nanosecond, the inode (deployments rename a temporary file onto the
     * path) and the size.
     */
    FileStamp stamp;
    stamp.mtime_sec = static_cast<int64_t>(ngx_file_mtime(&file_info));
    stamp.mtime_nsec = static_cast<int64_t>(file_info.st_mtim.tv_nsec);
    stamp.inode = static_cast<uint64_t>(ngx_file_uniq(&file_info));
    stamp.size = static_cast<int64_t>(ngx_file_size(&file_info));
    if (!have_stamp_ || stamp_changed(rule_stamp_, stamp)) {
      reload_rule(request->connection->log, main_conf->capture_rule_file,
                  stamp);
    }
  }
  if (loaded_rule_ && rule_active(loaded_rule_->rule, now)) {
    return &*loaded_rule_;
  }
  return nullptr;
}

bool WorkerState::write_line(ngx_log_t *log, const ActiveRule &rule,
                             const char *line, size_t length) {
  if (output_fd_ == NGX_INVALID_FILE) return false;
  if (records_ >= rule.rule.max_records ||
      file_bytes_ + static_cast<off_t>(length) > kMaxFileBytes) {
    return false;
  }
  const ssize_t n = ngx_write_fd(output_fd_, const_cast<char *>(line), length);
  if (n < 0 || static_cast<size_t>(n) != length) {
    log_error_once(log, kErrorWrite, "cannot write a record, dropped");
    return false;
  }
  records_++;
  file_bytes_ += static_cast<off_t>(length);
  return true;
}

void WorkerState::init(ngx_cycle_t *cycle,
                       const datadog_main_conf_t &main_conf) {
  if (main_conf.capture_output_dir.len == 0 ||
      main_conf.capture_rule_file.len == 0) {
    return;
  }
  auto *name = static_cast<u_char *>(
      ngx_pnalloc(cycle->pool, main_conf.capture_output_dir.len + 40));
  if (name == nullptr) return;
  ngx_sprintf(name, "%V/captures-%P.jsonl%Z", &main_conf.capture_output_dir,
              ngx_pid);
  output_fd_ = ngx_open_file(name, NGX_FILE_APPEND, NGX_FILE_CREATE_OR_OPEN,
                             NGX_FILE_DEFAULT_ACCESS);
  if (output_fd_ == NGX_INVALID_FILE) {
    // Fail open: no records from this worker.
    log_error_once(cycle->log, kErrorOpen,
                   "cannot open the output file, records from this worker "
                   "are dropped");
  }
}

void WorkerState::exit() {
  if (output_fd_ != NGX_INVALID_FILE) {
    ngx_close_file(output_fd_);
    output_fd_ = NGX_INVALID_FILE;
  }
  loaded_rule_.reset();
  have_stamp_ = false;
}

RequestState *WorkerState::find_request(ngx_http_request_t *request) const {
  const auto entry = requests_.find(request);
  return entry == requests_.end() ? nullptr : entry->second;
}

void WorkerState::add_request(ngx_http_request_t *request,
                              RequestState *state) {
  requests_[request] = state;
}

void WorkerState::remove_request(ngx_http_request_t *request) {
  requests_.erase(request);
}

}  // namespace datadog::nginx::capture
