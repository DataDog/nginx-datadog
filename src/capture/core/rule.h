#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace datadog::nginx::capture {

// A capture rule, as parsed from the rule file. Capture is on only while an
// active rule is loaded.
struct Rule {
  std::string rule_id;
  bool enabled = true;
  // UTC, milliseconds since the Unix epoch.
  std::optional<int64_t> expires_at_ms;
  std::string path_prefix = "/";
  int status_min = 0;
  // Never above 65536.
  size_t max_body_bytes = 65536;
  size_t max_records = 1000;
  // Lower-case header names.
  std::vector<std::string> mask_headers = {"authorization", "cookie",
                                           "set-cookie", "proxy-authorization"};
};

// Identity of a rule file as last read: modification time to the nanosecond,
// inode and size. A rule written and replaced within one second (or by a
// rename that reuses the inode) must still be seen as changed.
struct FileStamp {
  int64_t mtime_sec;
  int64_t mtime_nsec;
  uint64_t inode;
  int64_t size;
};

// Parses the rule file. Returns nothing (and sets `*error`) for invalid JSON
// or an invalid field: a missing or invalid file means capture is off.
std::optional<Rule> parse_rule(std::string_view json, std::string *error);

// Enabled and not expired at `now_ms`.
bool rule_active(const Rule &rule, int64_t now_ms);

// Reload decision: reload when the file's modification time changed and at
// least two seconds passed since the last check. Times are in milliseconds.
bool should_check_rule_file(int64_t now_ms, int64_t last_check_ms);
bool should_reload_rule(int64_t file_mtime_ms, int64_t loaded_mtime_ms);

// True when the identity of the file differs from the one loaded.
bool stamp_changed(const FileStamp &loaded, const FileStamp &now);

// "YYYY-MM-DDTHH:MM:SS[.fff]Z" <-> milliseconds since the Unix epoch.
std::optional<int64_t> parse_iso_utc(std::string_view text);
std::string format_iso_utc(int64_t ms);

}  // namespace datadog::nginx::capture
