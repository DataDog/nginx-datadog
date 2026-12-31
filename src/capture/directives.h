#pragma once

#include "datadog_conf.h"
#include "datadog_directive.h"

extern "C" {
#include <nginx.h>
#include <ngx_config.h>
#include <ngx_core.h>
#include <ngx_http.h>
}

namespace datadog::nginx::capture {

PRAGMA_PUSH_IGNORE_INVALID_OFFSETOF
constexpr datadog::nginx::directive capture_directives[] = {
    {
        "datadog_capture_rule_file",
        NGX_HTTP_MAIN_CONF | NGX_CONF_TAKE1,
        ngx_conf_set_str_slot,
        NGX_HTTP_MAIN_CONF_OFFSET,
        offsetof(datadog_main_conf_t, capture_rule_file),
        nullptr,
    },
    {
        "datadog_capture_output_dir",
        NGX_HTTP_MAIN_CONF | NGX_CONF_TAKE1,
        ngx_conf_set_str_slot,
        NGX_HTTP_MAIN_CONF_OFFSET,
        offsetof(datadog_main_conf_t, capture_output_dir),
        nullptr,
    },
};
PRAGMA_POP_IGNORE_INVALID_OFFSETOF

}  // namespace datadog::nginx::capture
