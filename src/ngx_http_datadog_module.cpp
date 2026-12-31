#include "ngx_http_datadog_module.h"

#include <datadog/runtime_id.h>
#include <datadog/telemetry/telemetry.h>

#include <cassert>
#include <cstdlib>
#include <exception>
#include <memory>
#include <string_view>
#include <utility>

#include "common/directives.h"
#include "datadog_conf.h"
#include "datadog_conf_handler.h"
#include "datadog_directive.h"
#include "datadog_handler.h"
#include "datadog_variable.h"
#include "dd.h"
#include "defer.h"
#include "global_tracer.h"
#if defined(__linux__)
#include "nginx_package_abi.h"
#endif
#include "ngx_logger.h"
#include "tracing/directives.h"
#if defined(WITH_WAF)
#include "security/directives.h"
#include "security/library.h"
#include "security/waf_remote_cfg.h"
#endif
#if defined(WITH_RUM)
#include "rum/config.h"
#endif
#if defined(WITH_CAPTURE)
#include "capture/directives.h"
#include "capture/module_glue.h"
#endif
#include "common/variable.h"
#include "string_util.h"
#include "tracing_library.h"
#include "version.h"

extern "C" {
#include <nginx.h>
#include <ngx_conf_file.h>
#include <ngx_config.h>
#include <ngx_core.h>
#include <ngx_http.h>
#include <ngx_log.h>
}

// clang-format off
static ngx_int_t datadog_module_init(ngx_conf_t *cf) noexcept;
static ngx_int_t datadog_init_worker(ngx_cycle_t *cycle) noexcept;
static ngx_int_t datadog_master_process_post_config(ngx_cycle_t *cycle) noexcept;
static void datadog_exit_worker(ngx_cycle_t *cycle) noexcept;
static void *create_datadog_main_conf(ngx_conf_t *conf) noexcept;
static void *create_datadog_loc_conf(ngx_conf_t *conf) noexcept;
static char *merge_datadog_loc_conf(ngx_conf_t *, void *parent, void *child) noexcept;
// clang-format on

using namespace datadog::nginx;

PRAGMA_PUSH_IGNORE_INVALID_OFFSETOF
constexpr datadog::nginx::directive module_directives[] = {
    WARN_DEPRECATED_COMMAND("datadog_enable", anywhere | NGX_CONF_NOARGS,
                            "Use datadog_tracing instead"),

    WARN_DEPRECATED_COMMAND("datadog_disable", anywhere | NGX_CONF_NOARGS,
                            "Use datadog_tracing instead"),

    {"datadog_service_name",
     NGX_HTTP_MAIN_CONF | NGX_HTTP_SRV_CONF | NGX_HTTP_LOC_CONF |
         NGX_CONF_TAKE1,
     ngx_http_set_complex_value_slot, NGX_HTTP_LOC_CONF_OFFSET,
     offsetof(datadog_loc_conf_t, service_name), nullptr},

    {"datadog_environment",
     NGX_HTTP_MAIN_CONF | NGX_HTTP_SRV_CONF | NGX_HTTP_LOC_CONF |
         NGX_CONF_TAKE1,
     ngx_http_set_complex_value_slot, NGX_HTTP_LOC_CONF_OFFSET,
     offsetof(datadog_loc_conf_t, service_env), nullptr},

    {"datadog_version",
     NGX_HTTP_MAIN_CONF | NGX_HTTP_SRV_CONF | NGX_HTTP_LOC_CONF |
         NGX_CONF_TAKE1,
     ngx_http_set_complex_value_slot, NGX_HTTP_LOC_CONF_OFFSET,
     offsetof(datadog_loc_conf_t, service_version), nullptr},

    {"datadog_agent_url", NGX_HTTP_MAIN_CONF | NGX_CONF_TAKE1,
     set_datadog_agent_url, NGX_HTTP_MAIN_CONF_OFFSET, 0, nullptr},

    // aliases
    ALIAS_COMMAND("datadog_service_name", "opentelemetry_service_name",
                  NGX_HTTP_MAIN_CONF | NGX_CONF_TAKE1),
    ALIAS_COMMAND("datadog_agent_url", "opentelemetry_otlp_traces_endpoint",
                  NGX_HTTP_MAIN_CONF | NGX_CONF_TAKE1),
};
PRAGMA_POP_IGNORE_INVALID_OFFSETOF

static auto datadog_commands =
    generate_directives(tracing_directives, module_directives
#ifdef WITH_WAF
                        ,
                        datadog::nginx::security::kAppsecDirectives
#endif

#ifdef WITH_RUM
                        ,
                        datadog::nginx::rum::rum_directives
#endif

#ifdef WITH_CAPTURE
                        ,
                        datadog::nginx::capture::capture_directives
#endif
    );

static ngx_http_module_t datadog_module_ctx = {
    add_variables,            /* preconfiguration */
    datadog_module_init,      /* postconfiguration */
    create_datadog_main_conf, /* create main configuration */
    nullptr,                  /* init main configuration */
    nullptr,                  /* create server configuration */
    nullptr,                  /* merge server configuration */
    create_datadog_loc_conf,  /* create location configuration */
    merge_datadog_loc_conf    /* merge location configuration */
};

//------------------------------------------------------------------------------
// ngx_http_datadog_module
//------------------------------------------------------------------------------
ngx_module_t ngx_http_datadog_module = {
    NGX_MODULE_V1,
    &datadog_module_ctx,                /* module context */
    datadog_commands.data(),            /* module directives */
    NGX_HTTP_MODULE,                    /* module type */
    nullptr,                            /* init master */
    datadog_master_process_post_config, /* init module */
    datadog_init_worker,                /* init process */
    nullptr,                            /* init thread */
    nullptr,                            /* exit thread */
    datadog_exit_worker,                /* exit process */
    nullptr,                            /* exit master */
    NGX_MODULE_V1_PADDING};
// clang-format on

static const char *phases_to_cstr(ngx_http_phases phase) {
  switch (phase) {
    case NGX_HTTP_POST_READ_PHASE:
      return "NGX_HTTP_POST_READ_PHASE";
    case NGX_HTTP_SERVER_REWRITE_PHASE:
      return "NGX_HTTP_SERVER_REWRITE_PHASE";
    case NGX_HTTP_FIND_CONFIG_PHASE:
      return "NGX_HTTP_FIND_CONFIG_PHASE";
    case NGX_HTTP_REWRITE_PHASE:
      return "NGX_HTTP_REWRITE_PHASE";
    case NGX_HTTP_POST_REWRITE_PHASE:
      return "NGX_HTTP_POST_REWRITE_PHASE";
    case NGX_HTTP_PREACCESS_PHASE:
      return "NGX_HTTP_PREACCESS_PHASE";
    case NGX_HTTP_ACCESS_PHASE:
      return "NGX_HTTP_ACCESS_PHASE";
    case NGX_HTTP_POST_ACCESS_PHASE:
      return "NGX_HTTP_POST_ACCESS_PHASE";
    case NGX_HTTP_PRECONTENT_PHASE:
      return "NGX_HTTP_PRECONTENT_PHASE";
    case NGX_HTTP_CONTENT_PHASE:
      return "NGX_HTTP_CONTENT_PHASE";
    case NGX_HTTP_LOG_PHASE:
      return "NGX_HTTP_LOG_PHASE";
  }
  return "UNKNOWN_PHASE";
}

template <typename F>
static int set_handler(ngx_log_t *log,
                       ngx_http_core_main_conf_t *core_main_conf,
                       ngx_http_phases phase, F callback) {
  auto handler = static_cast<ngx_http_handler_pt *>(
      ngx_array_push(&core_main_conf->phases[phase].handlers));
  if (handler == nullptr) return NGX_ERROR;
  *handler = callback;

  ngx_log_error(NGX_LOG_DEBUG, log, 0,
                "nginx-datadog: installed handler on %s phase",
                phases_to_cstr(phase));
  return NGX_OK;
}

// Configure nginx to set the environment variable as indicated by the
// specified `entry` in the context of the specified `cycle`.  `entry` is a
// string in one of the following forms:
//
// 1. "FOO"
// 2. "FOO=value"
//
// The environment variable name in this example is "FOO".  In the case of the
// first form, the value of the environment variable will be inherited from the
// parent process.  In the case of the second form, the value of the
// environment variable will be as specified after the equal sign.
//
// Note that `ngx_set_env` is adapted from the function of the same name in
// `nginx.c` within the nginx source code.

static ngx_int_t datadog_master_process_post_config(
    ngx_cycle_t *cycle) noexcept {
#if defined(__linux__)
  if (datadog::nginx::package_abi::is_running_nginx_is_debian_or_ubuntu() &&
      !datadog::nginx::package_abi::is_module_built_for_debian_or_ubuntu()) {
    ngx_log_error(
        NGX_LOG_EMERG, cycle->log, 0,
        "nginx-datadog: refusing to load an upstream-built module into "
        "Debian/Ubuntu nginx; rebuild the module against the distribution's "
        "nginx-dev package or nginx source package");
    return NGX_ERROR;
  }
#endif

  ngx_log_error(NGX_LOG_NOTICE, cycle->log, 0, "nginx-datadog status: enabled");
  ngx_log_error(NGX_LOG_NOTICE, cycle->log, 0, "nginx-datadog version: %s (%s)",
                datadog_semver_nginx_mod, datadog_build_id_nginx_mod);
  ngx_log_error(NGX_LOG_NOTICE, cycle->log, 0, "nginx-datadog features:");
  ngx_log_error(NGX_LOG_NOTICE, cycle->log, 0, "- tracing: dd-trace-cpp@%s",
                datadog_version_tracer);

#ifdef WITH_RUM
  ngx_log_error(NGX_LOG_NOTICE, cycle->log, 0,
                "- rum-injection: inject-browser-sdk@%s",
                datadog_semver_rum_injector);
#endif

#ifdef WITH_CAPTURE
  ngx_log_error(NGX_LOG_NOTICE, cycle->log, 0, "- http-payload-capture");
#endif

  // If tracing has not so far been configured, then give it a default
  // configuration.  This means that the nginx configuration did not use the
  // `datadog` directive, and did not use any overridden directives, such as
  // `proxy_pass`.
  auto *const main_conf = static_cast<datadog_main_conf_t *>(
      ngx_http_cycle_get_module_main_conf(cycle, ngx_http_datadog_module));

  if (main_conf == nullptr) {
    // no config, no behavior
    return NGX_OK;
  }

#ifdef WITH_WAF
  ngx_log_error(NGX_LOG_NOTICE, cycle->log, 0,
                "- appsec: libddwaf@%s, waf_rules@%s", datadog_semver_libddwaf,
                datadog_semver_waf_rules);

  ngx_http_next_request_body_filter = ngx_http_top_request_body_filter;
  ngx_http_top_request_body_filter = request_body_filter;
#endif

#ifdef WITH_CAPTURE
  // Top-most: capture observes the body before the WAF does.
  datadog::nginx::capture::install_request_body_filter();
#endif

  // Forward tracer-specific environment variables to worker processes.
  auto push_to_main_conf = [main_conf](std::string env_var_name) {
    if (const char *value = std::getenv(env_var_name.c_str())) {
      main_conf->environment_variables.push_back(
          environment_variable_t{.name = env_var_name, .value = value});
    }
  };
  for (const std::string_view &env_var_name :
       TracingLibrary::environment_variable_names()) {
    push_to_main_conf(std::string{env_var_name});
  }

#ifdef WITH_WAF
  for (const std::string_view &env_var_name :
       security::Library::environment_variable_names()) {
    push_to_main_conf(std::string{env_var_name});
  }
#endif

#ifdef WITH_RUM
  for (const auto &name : rum::get_environment_variable_names()) {
    push_to_main_conf(std::string{name});
  }
#endif

  return NGX_OK;
}

static ngx_int_t datadog_module_init(ngx_conf_t *cf) noexcept {
  ngx_http_next_header_filter = ngx_http_top_header_filter;
  ngx_http_top_header_filter = on_header_filter;

  ngx_http_next_output_body_filter = ngx_http_top_body_filter;
  ngx_http_top_body_filter = on_output_body_filter;

  auto core_main_config = static_cast<ngx_http_core_main_conf_t *>(
      ngx_http_conf_get_module_main_conf(cf, ngx_http_core_module));
  auto main_conf = static_cast<datadog_main_conf_t *>(
      ngx_http_conf_get_module_main_conf(cf, ngx_http_datadog_module));

  if (main_conf == nullptr) {
    // no config, no behavior
    return NGX_OK;
  }

  // Add handlers to create tracing data.
  if (set_handler(cf->log, core_main_config, NGX_HTTP_REWRITE_PHASE,
                  on_enter_block) != NGX_OK) {
    return NGX_ERROR;
  }

  if (set_handler(cf->log, core_main_config, NGX_HTTP_LOG_PHASE,
                  on_log_request) != NGX_OK) {
    return NGX_ERROR;
  }

#ifdef WITH_WAF
  if (set_handler(cf->log, core_main_config, NGX_HTTP_ACCESS_PHASE,
                  on_access) != NGX_OK) {
    return NGX_ERROR;
  }
#endif

#ifdef WITH_CAPTURE
  if (datadog::nginx::capture::init(cf) != NGX_OK) {
    return NGX_ERROR;
  }
#endif

  if (set_handler(cf->log, core_main_config, NGX_HTTP_PRECONTENT_PHASE,
                  on_precontent_phase) != NGX_OK) {
    return NGX_ERROR;
  }

  // Add default span tags.
  const auto tags = TracingLibrary::default_tags();
  if (!tags.empty()) {
    for (const auto &[key, value] : tags) {
      auto ngx_value = to_ngx_str(cf->pool, value);
      auto *complex_value = datadog::common::make_complex_value(cf, ngx_value);
      if (complex_value == nullptr) {
        return NGX_ERROR;
      }

      main_conf->tags.insert_or_assign(std::string(key), complex_value);
    }
  }

#ifdef WITH_WAF
  // Initialize shared memory for API security rate limiter
  if (security::Library::initialize_api_security_shared_memory(cf) != NGX_OK) {
    ngx_log_error(NGX_LOG_WARN, cf->log, 0,
                  "Failed to initialize API security shared memory, schema "
                  "collection will be disabled");
    return NGX_ERROR;
  }
#endif

  return NGX_OK;
}

static ngx_int_t datadog_init_worker(ngx_cycle_t *cycle) noexcept try {
  // Cache processes exit without calling datadog_exit_worker.
  // They serve no requests, so they need no tracer.
  if (ngx_process != NGX_PROCESS_WORKER && ngx_process != NGX_PROCESS_SINGLE) {
    return NGX_OK;
  }

  auto main_conf = static_cast<datadog_main_conf_t *>(
      ngx_http_cycle_get_module_main_conf(cycle, ngx_http_datadog_module));
  if (!main_conf) {
    return NGX_OK;
  }

  std::shared_ptr<datadog::nginx::NgxLogger> logger =
      std::make_shared<NgxLogger>();

  for (const auto &entry : main_conf->environment_variables) {
    const bool overwrite = false;
    ::setenv(entry.name.c_str(), entry.value.c_str(), overwrite);
  }

#ifdef WITH_WAF
  try {
    if (security::Library::initialize_security_library(*main_conf)) {
      security::init_remote_cfg_service(logger);
    }
  } catch (const std::exception &e) {
    ngx_log_error(NGX_LOG_ERR, cycle->log, 0,
                  "Initialising security library failed: %s", e.what());
    return NGX_ERROR;
  }
#endif

#ifdef WITH_CAPTURE
  datadog::nginx::capture::init_worker(cycle);
#endif

  auto maybe_tracer = TracingLibrary::make_tracer(*main_conf, logger);
  if (auto *error = maybe_tracer.if_error()) {
    ngx_log_error(NGX_LOG_ERR, cycle->log, 0,
                  "Failed to construct tracer: [error code %d] %s",
                  int(error->code), error->message.c_str());
    return NGX_ERROR;
  }

  reset_global_tracer(std::move(*maybe_tracer));
  return NGX_OK;
} catch (const std::exception &e) {
  ngx_log_error(NGX_LOG_ERR, cycle->log, 0, "failed to initialize tracer: %s",
                e.what());
  return NGX_ERROR;
}

static void datadog_exit_worker(ngx_cycle_t *cycle) noexcept {
#ifdef WITH_CAPTURE
  datadog::nginx::capture::exit_worker();
#endif
  // Shut down telemetry first: sends the app-closing payload, drains in-flight
  // HTTP requests, and joins the Curl background thread. This must happen
  // before reset_global_tracer() so the thread cannot call back into telemetry
  // data that is about to be destroyed.
  datadog::telemetry::shutdown();
  // If the `dd::Tracer` singleton has been set (in `datadog_init_worker`),
  // destroy it.
  reset_global_tracer();
}

// `register_destructor` allows us to have C++-allocated objects in the
// configuration. To avoid a leak, the C++ destructor must eventually be
// invoked. We do this in a memory pool cleanup handler.
// Return zero on success, or return a nonzero value if an error occurs.
template <typename Config>
static int register_destructor(ngx_pool_t *pool, Config *config) {
  ngx_pool_cleanup_t *cleanup = ngx_pool_cleanup_add(pool, 0);
  if (cleanup == nullptr) {
    return 1;
  }

  cleanup->data = config;
  cleanup->handler = static_cast<void (*)(void *)>([](void *data) {
    auto config = static_cast<Config *>(data);
    // `pool` is responsible for freeing the memory at `config`, but we want
    // to clean up any `std::string`, etc., not managed by `pool`. So, we call
    // the destructor here without `delete`, because the memory will later be
    // freed by `pool`.
    config->~Config();
  });

  return 0;
}

//------------------------------------------------------------------------------
// create_datadog_main_conf
//------------------------------------------------------------------------------
static void *create_datadog_main_conf(ngx_conf_t *conf) noexcept {
  void *memory = ngx_pcalloc(conf->pool, sizeof(datadog_main_conf_t));
  if (memory == nullptr) {
    return nullptr;  // error
  }

  auto main_conf = new (memory) datadog_main_conf_t{};
  if (register_destructor(conf->pool, main_conf)) {
    return nullptr;  // error
  }
  main_conf->root_session_id = dd::RuntimeID::generate().string();
  return main_conf;
}

//------------------------------------------------------------------------------
// create_datadog_loc_conf
//------------------------------------------------------------------------------
static void *create_datadog_loc_conf(ngx_conf_t *conf) noexcept {
  void *memory = ngx_pcalloc(conf->pool, sizeof(datadog_loc_conf_t));
  if (memory == nullptr) {
    return nullptr;  // error
  }

  auto loc_conf = new (memory) datadog_loc_conf_t{};
  if (register_destructor(conf->pool, loc_conf)) {
    return nullptr;  // error
  }

  return loc_conf;
}

//------------------------------------------------------------------------------
// merge_datadog_loc_conf
//------------------------------------------------------------------------------
static char *merge_datadog_loc_conf(ngx_conf_t *cf, void *parent,
                                    void *child) noexcept {
  using namespace datadog::common;

  auto prev = static_cast<datadog_loc_conf_t *>(parent);
  auto conf = static_cast<datadog_loc_conf_t *>(child);

  conf->parent = prev;
  conf->depth = prev->depth + 1;

  ngx_conf_merge_value(conf->enable_tracing, prev->enable_tracing,
                       TracingLibrary::tracing_on_by_default());
  ngx_conf_merge_value(conf->enable_locations, prev->enable_locations,
                       TracingLibrary::trace_locations_by_default());
  ngx_conf_merge_value(conf->baggage_span_tags_enabled,
                       prev->baggage_span_tags_enabled,
                       TracingLibrary::bagage_span_tags_by_default());
  ngx_conf_merge_ptr_value(conf->service_name, prev->service_name, nullptr);
  ngx_conf_merge_ptr_value(conf->service_env, prev->service_env, nullptr);
  ngx_conf_merge_ptr_value(conf->service_version, prev->service_version,
                           nullptr);
  ngx_conf_merge_ptr_value(
      conf->operation_name_script, prev->operation_name_script,
      make_complex_value(
          cf, TracingLibrary::default_request_operation_name_pattern()));
  ngx_conf_merge_ptr_value(
      conf->loc_operation_name_script, prev->loc_operation_name_script,
      make_complex_value(
          cf, TracingLibrary::default_location_operation_name_pattern()));
  ngx_conf_merge_ptr_value(
      conf->resource_name_script, prev->resource_name_script,
      make_complex_value(cf, TracingLibrary::default_resource_name_pattern()));
  ngx_conf_merge_ptr_value(
      conf->loc_resource_name_script, prev->loc_resource_name_script,
      make_complex_value(cf, TracingLibrary::default_resource_name_pattern()));
  ngx_conf_merge_value(conf->trust_incoming_span, prev->trust_incoming_span, 1);

  // Create a new array that joins `prev->tags` and `conf->tags`. Since tags
  // are set consecutively and setting a tag with the same key as a previous
  // one overwrites it, we need to ensure that the tags in `conf->tags` come
  // after `prev->tags` so as to keep the value from the most specific
  // configuration.
  if (!prev->tags.empty()) {
    auto parent_tags =
        prev->tags;  ///< Make a copy because merge steal the nodes.
    conf->tags.merge(parent_tags);
  }

  // Merge baggage span tags, but only if this conf has no specified baggage
  // span tags.

  // Update only if the child configuration has no specified baggage span tags.
  if (std::holds_alternative<std::vector<std::string>>(
          conf->baggage_span_tags) &&
      std::get<std::vector<std::string>>(conf->baggage_span_tags).empty()) {
    // If the parent configuration has no specified baggage span tags, use
    // default values. Otherwise, use the parent configuration's baggage span
    // tags.
    if (std::holds_alternative<std::vector<std::string>>(
            prev->baggage_span_tags) &&
        std::get<std::vector<std::string>>(prev->baggage_span_tags).empty()) {
      conf->baggage_span_tags = TracingLibrary::default_baggage_span_tags();
    } else {
      conf->baggage_span_tags = prev->baggage_span_tags;
    }
  }

#ifdef WITH_WAF
  if (conf->waf_pool == nullptr) {
    conf->waf_pool = prev->waf_pool;
  }
#endif

#ifdef WITH_RUM
  char *rum_status =
      datadog::nginx::rum::datadog_rum_merge_loc_config(cf, prev, conf);
  if (rum_status != NGX_CONF_OK) {
    return rum_status;
  }
#endif

  return NGX_CONF_OK;
}
