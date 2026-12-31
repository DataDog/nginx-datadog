#pragma once

#include <cstddef>

extern "C" {
#include <ngx_core.h>
#include <ngx_http.h>
}

namespace datadog::nginx::capture {

// Install the POST-READ and LOG phase handlers and register the variables
// capture reads. Called from the module's postconfiguration. Returns
// NGX_ERROR when a handler could not be installed.
ngx_int_t init(ngx_conf_t *cf);

// Install the request body filter at the top of the request body filter
// chain. Called from the master process post-configuration, after AppSec's
// install, so capture observes before (not after) the WAF.
void install_request_body_filter();

// Open the per-worker output file. Called from the module's init-process
// hook.
void init_worker(ngx_cycle_t *cycle);

// Close the per-worker output file. Called from the module's exit-process
// hook.
void exit_worker();

}  // namespace datadog::nginx::capture
