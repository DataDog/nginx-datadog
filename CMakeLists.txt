cmake_minimum_required(VERSION 3.24)

set(CMAKE_C_STANDARD 17)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

cmake_policy(SET CMP0068 NEW)
cmake_policy(SET CMP0135 NEW)

set(NGINX_DATADOG_VERSION 1.31.0)
project(ngx_http_datadog_module VERSION ${NGINX_DATADOG_VERSION})

option(NGINX_DATADOG_ASM_ENABLED "Build with libddwaf" ON)
option(NGINX_DATADOG_RUM_ENABLED "Build with RUM injection" OFF)
option(NGINX_DATADOG_CAPTURE_ENABLED "Build with HTTP payload capture" OFF)
set(NGINX_SRC_DIR "" CACHE PATH "The path to a directory with nginx sources")
set(NGINX_VERSION "" CACHE STRING "The nginx version")
if (NGINX_SRC_DIR STREQUAL "" AND NGINX_VERSION STREQUAL "")
  message(FATAL_ERROR "Set NGINX_SRC_DIR or, alternatively NGINX_VERSION")
endif()
option(NGINX_VERIFY_NEEDED "Verify dynamic library dependencies" OFF)
option(NGINX_COVERAGE "Add coverage instrumentation" OFF)
option(ENABLE_FUZZERS "For building fuzzers" OFF)
option(ENABLE_ASAN "Build with AddressSanitizer" OFF)
option(ENABLE_MSAN "Build with MemorySanitizer" OFF)
set(NGINX_DATADOG_FLAVOR "nginx" CACHE STRING "NGINX flavor")

if(ENABLE_ASAN AND ENABLE_MSAN)
  message(FATAL_ERROR "ENABLE_ASAN and ENABLE_MSAN are mutually exclusive")
endif()

if(ENABLE_ASAN)
  set(NGINX_DATADOG_ASAN_COMPILE_OPTIONS -fsanitize=address,undefined)
  set(NGINX_DATADOG_ASAN_LINK_OPTIONS -fsanitize=address,undefined)
  set(NGINX_DATADOG_ASAN_CXX_DEFINITIONS
    $<$<COMPILE_LANGUAGE:CXX>:_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_EXTENSIVE>)

  function(enable_nginx_datadog_asan target_name)
    if(TARGET ${target_name})
      target_compile_options(${target_name} PRIVATE ${NGINX_DATADOG_ASAN_COMPILE_OPTIONS})
      target_compile_definitions(${target_name} PRIVATE ${NGINX_DATADOG_ASAN_CXX_DEFINITIONS})
    endif()
  endfunction()
endif()

if(ENABLE_MSAN)
  set(NGINX_DATADOG_MSAN_COMPILE_OPTIONS -fsanitize=memory -fsanitize-memory-track-origins=2)
  set(NGINX_DATADOG_MSAN_LINK_OPTIONS -fsanitize=memory -fsanitize-memory-track-origins=2)
  set(NGINX_DATADOG_MSAN_CXX_DEFINITIONS
    $<$<COMPILE_LANGUAGE:CXX>:_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_EXTENSIVE>)

  function(enable_nginx_datadog_msan target_name)
    if(TARGET ${target_name})
      target_compile_options(${target_name} PRIVATE ${NGINX_DATADOG_MSAN_COMPILE_OPTIONS})
      target_compile_definitions(${target_name} PRIVATE ${NGINX_DATADOG_MSAN_CXX_DEFINITIONS})
    endif()
  endfunction()
endif()

if (NGINX_DATADOG_RUM_ENABLED AND NGINX_DATADOG_ASM_ENABLED)
  message(FATAL_ERROR "ASM and RUM features are mutually exclusive")
endif ()

include(CTest)

if(BUILD_TESTING)
  add_subdirectory(test/unit)
endif()
if(ENABLE_FUZZERS)
  add_subdirectory(test/fuzz)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -ggdb -O0")
  set(CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG} -ggdb -O0")
endif()

message(STATUS "nginx-datadog version=[${NGINX_DATADOG_VERSION}]")

set(NGINX_DATADOG_PRODUCTS_LIST "tracing")
if (NGINX_DATADOG_ASM_ENABLED)
  list(APPEND NGINX_DATADOG_PRODUCTS_LIST "appsec")
endif ()

if (NGINX_DATADOG_RUM_ENABLED)
  list(APPEND NGINX_DATADOG_PRODUCTS_LIST "rum-injection")
endif ()

list(JOIN NGINX_DATADOG_PRODUCTS_LIST " " NGINX_DATADOG_PRODUCTS)
unset(NGINX_DATADOG_PRODUCTS_LIST)

message(STATUS "nginx-datadog products: ${NGINX_DATADOG_PRODUCTS}")

# Make curl link against a static zlib (requires cmake 3.24)
set(ZLIB_USE_STATIC_LIBS ON)

# Prefer the build mode "release with debug info" if another mode wasn't
# specified.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE "RelWithDebInfo")
endif()

# Global compiler options
if(CMAKE_COMPILER_IS_GNUCXX)
  # This warning has a false positive. See
  # <https://gcc.gnu.org/bugzilla/show_bug.cgi?id=108088>.
  add_compile_options(-Wno-error=free-nonheap-object)

  # Looks like a false positive. Doesn't like a constructor taking
  # std::optional = nullopt and moving it to a null optional
  add_compile_options(-Wno-error=maybe-uninitialized)
endif()

# save frame pointers to make it more profiler friendly
add_compile_options(-fno-omit-frame-pointer)

# Nginx module boilerplate (code within the nginx repository)
include(./cmake/deps/nginx-module.cmake)
include(./cmake/deps/rapidjson.cmake)
include(./cmake/deps/cppcodec.cmake)

add_subdirectory(./dd-trace-cpp EXCLUDE_FROM_ALL)
set_property(TARGET dd-trace-cpp-static PROPERTY POSITION_INDEPENDENT_CODE ON)

if(ENABLE_ASAN OR ENABLE_MSAN)
  foreach(target_name IN ITEMS
      dd-trace-cpp-objects
      dd-trace-cpp-static
      libcurl_object
      libcurl_static
      nginx_module)
    if(ENABLE_ASAN)
      enable_nginx_datadog_asan(${target_name})
    else()
      enable_nginx_datadog_msan(${target_name})
    endif()
  endforeach()
endif()

if(NGINX_DATADOG_ASM_ENABLED)
  # we need neither but libddwaf requires one enabled
  set(LIBDDWAF_BUILD_STATIC ON)
  set(LIBDDWAF_BUILD_SHARED OFF)
  set(LIBDDWAF_TESTING OFF)
  set(LIBDDWAF_ENABLE_LTO OFF)
  add_subdirectory(./libddwaf EXCLUDE_FROM_ALL)
  if(ENABLE_ASAN)
    enable_nginx_datadog_asan(libddwaf_objects)
  elseif(ENABLE_MSAN)
    enable_nginx_datadog_msan(libddwaf_objects)
  endif()

  # get libddwaf version (set by libddwaf/cmake/version.cmake)
  get_directory_property(LIBDDWAF_VERSION DIRECTORY libddwaf DEFINITION version)
  if(NOT LIBDDWAF_VERSION)
    message(FATAL_ERROR "could not determine libddwaf version")
  endif()

  # get rules version
  file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/src/security/recommended.json ASM_RULES REGEX "rules_version")
  string(REGEX REPLACE "\"rules_version\": \"(.*)\"" "\\1" RULES_VERSION ${ASM_RULES})
  string(STRIP "${RULES_VERSION}" RULES_VERSION)
  unset(ASM_RULES)
endif()

if(NGINX_DATADOG_RUM_ENABLED)
  add_subdirectory(deps)

  # Determine the inject-browser-sdk version for the build identifier
  find_file(_inject_sdk_cargo_toml "Cargo.toml"
    PATHS
      "${CMAKE_CURRENT_SOURCE_DIR}/deps/inject-browser-sdk"
      "${injectbrowsersdk_SOURCE_DIR}"
    NO_DEFAULT_PATH)
  if(_inject_sdk_cargo_toml)
    execute_process(
      COMMAND cargo pkgid --package inject-browser-sdk --manifest-path "${_inject_sdk_cargo_toml}"
      OUTPUT_VARIABLE RUM_SDK_INJECTOR_PKGID
    )
    string(REGEX REPLACE ".*@(.*)" "\\1" RUM_SDK_INJECTOR_VERSION ${RUM_SDK_INJECTOR_PKGID})
    string(STRIP "${RUM_SDK_INJECTOR_VERSION}" RUM_SDK_INJECTOR_VERSION)
    unset(RUM_SDK_INJECTOR_PKGID)
    unset(_inject_sdk_cargo_toml CACHE)
  else()
    set(RUM_SDK_INJECTOR_VERSION "unknown")
  endif()
endif()

include(./cmake/generate_build_id.cmake)

# Generate the build identifier.
# Known issue: this command is only run during the CMake configuration stage.
# Possible solution: <https://jonathanhamberg.com/post/cmake-embedding-git-hash/>
make_build_id(NGINX_DATADOG_BUILD_ID)
configure_file(src/version.cpp.in ${CMAKE_BINARY_DIR}/version.cpp)

# The shared library (nginx module) that we are building.
add_library(ngx_http_datadog_module SHARED)

# Define `DD_NGINX_FLAVOR`

target_sources(ngx_http_datadog_module PRIVATE ${CMAKE_BINARY_DIR}/version.cpp)

add_library(ngx_http_datadog_objs OBJECT)
set_target_properties(ngx_http_datadog_objs PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_definitions(ngx_http_datadog_objs PUBLIC DD_NGINX_FLAVOR="${NGINX_DATADOG_FLAVOR}")
target_sources(ngx_http_datadog_objs
  PRIVATE
    src/common/variable.cpp
    src/common/directives.cpp
    src/common/headers.cpp
    src/array_util.cpp
    src/datadog_conf.cpp
    src/datadog_conf_handler.cpp
    src/datadog_context.cpp
    src/datadog_directive.cpp
    src/datadog_handler.cpp
    src/datadog_variable.cpp
    src/tracing/directives.cpp
    src/dd.cpp
    src/defer.cpp
    src/global_tracer.cpp
    src/ngx_event_scheduler.cpp
    src/ngx_header_reader.cpp
    src/ngx_http_datadog_module.cpp
    src/ngx_logger.cpp
    src/ngx_script.cpp
    src/request_tracing.cpp
    src/string_util.cpp
    src/tracing_library.cpp
)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_compile_definitions(ngx_http_datadog_objs PRIVATE
    DD_NGINX_DEBIAN_UBUNTU_BUILD=${NGINX_DEBIAN_UBUNTU_BUILD})
  target_sources(ngx_http_datadog_objs PRIVATE src/nginx_package_abi.cpp)
endif()

if(NGINX_DATADOG_ASM_ENABLED)
  target_sources(ngx_http_datadog_objs
    PRIVATE
    src/security/blocking.cpp
    src/security/body_parse/body_json.cpp
    src/security/body_parse/body_multipart.cpp
    src/security/body_parse/body_parsing.cpp
    src/security/body_parse/header.cpp
    src/security/client_ip.cpp
    src/security/collection.cpp
    src/security/directives.cpp
    src/security/context.cpp
    src/security/ddwaf_obj.cpp
    src/security/ddwaf_req.cpp
    src/security/decode.cpp
    src/security/header_tags.cpp
    src/security/library.cpp
    src/security/stats.cpp
    src/security/waf_remote_cfg.cpp)
  target_compile_definitions(ngx_http_datadog_objs PUBLIC WITH_WAF)
endif()

if(NGINX_DATADOG_RUM_ENABLED)
  target_sources(ngx_http_datadog_objs
    PRIVATE
    src/rum/config.cpp
    src/rum/injection.cpp
    src/rum/telemetry.cpp
  )
  target_compile_definitions(ngx_http_datadog_objs PUBLIC WITH_RUM)
endif()

if(NGINX_DATADOG_CAPTURE_ENABLED)
  target_sources(ngx_http_datadog_objs
    PRIVATE
    src/capture/core/breaking_line.cpp
    src/capture/core/filters.cpp
    src/capture/core/json.cpp
    src/capture/core/mask.cpp
    src/capture/core/reason.cpp
    src/capture/core/record.cpp
    src/capture/core/record_v4.cpp
    src/capture/core/rf_status.cpp
    src/capture/core/rule.cpp
    src/capture/core/sha256.cpp
    src/capture/core/utf8.cpp
    src/capture/directives.h
    src/capture/h2_reason.cpp
    src/capture/module_glue.cpp
    src/capture/request_state.cpp
    src/capture/worker_state.cpp
  )
  target_compile_definitions(ngx_http_datadog_objs PUBLIC WITH_CAPTURE)
endif()

if(ENABLE_FUZZERS)
  target_compile_options(ngx_http_datadog_objs PUBLIC -fsanitize=fuzzer,address,undefined,leak)
endif()

if(ENABLE_ASAN)
  target_compile_options(ngx_http_datadog_objs PUBLIC ${NGINX_DATADOG_ASAN_COMPILE_OPTIONS})
  target_compile_definitions(ngx_http_datadog_objs PUBLIC ${NGINX_DATADOG_ASAN_CXX_DEFINITIONS})
  # INTERFACE so all consumers (the module .so, unit_tests) carry the ASan flags
  # at link time. The nginx executable provides the static ASan runtime.
  target_link_options(ngx_http_datadog_objs INTERFACE ${NGINX_DATADOG_ASAN_LINK_OPTIONS})
endif()

if(ENABLE_MSAN)
  target_compile_options(ngx_http_datadog_objs PUBLIC ${NGINX_DATADOG_MSAN_COMPILE_OPTIONS})
  target_compile_definitions(ngx_http_datadog_objs PUBLIC ${NGINX_DATADOG_MSAN_CXX_DEFINITIONS})
  # INTERFACE so all consumers (the module .so, unit_tests) carry the MSan flags
  # at link time; clang links the static MSan runtime into the final executable.
  target_link_options(ngx_http_datadog_objs INTERFACE ${NGINX_DATADOG_MSAN_LINK_OPTIONS})
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(ngx_http_datadog_objs PRIVATE -Wall -Werror)
endif()

if(NGINX_COVERAGE)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(ngx_http_datadog_objs PUBLIC
      -fprofile-instr-generate -fcoverage-mapping -mllvm -runtime-counter-relocation=true)
    target_link_options(ngx_http_datadog_objs INTERFACE
      -fprofile-instr-generate -mllvm -runtime-counter-relocation=true)
    target_sources(ngx_http_datadog_module PRIVATE src/coverage_fixup.c)
    if(APPLE)
      # pass --coverage so the linker is instructed to link against libclang_rt.profile_osx.
      target_link_options(ngx_http_datadog_objs INTERFACE -v --coverage)
    endif()
  else()
    message(FATAL_ERROR "NGINX_COVERAGE is only supported with clang")
  endif()
endif()

target_include_directories(ngx_http_datadog_objs
  PUBLIC
    src/
)

target_link_libraries(ngx_http_datadog_objs PUBLIC
  dd-trace-cpp::static
  nginx_module
  rapidjson
  cppcodec
)
target_link_libraries(ngx_http_datadog_module PRIVATE
  ngx_http_datadog_objs
  nginx_module # objects don't come transitively from ngx_http_datadog_objs
)

if(NGINX_DATADOG_ASM_ENABLED)
  target_link_libraries(ngx_http_datadog_objs PUBLIC libddwaf_objects)
  target_link_libraries(ngx_http_datadog_module PUBLIC libddwaf_objects)
endif()

if(NGINX_DATADOG_RUM_ENABLED)
  target_link_libraries(ngx_http_datadog_objs PUBLIC inject_browser_sdk)
  target_link_libraries(ngx_http_datadog_module PUBLIC inject_browser_sdk)
endif()

# Remove the "lib" prefix to match NGINX convention
set_property(TARGET ngx_http_datadog_module PROPERTY PREFIX "")

if(CMAKE_COMPILER_IS_GNUCXX OR (CMAKE_CXX_COMPILER_ID MATCHES "Clang"))
  if(APPLE)
    set_property(TARGET ngx_http_datadog_module PROPERTY SUFFIX ".so")
    target_link_options(ngx_http_datadog_module PRIVATE -undefined dynamic_lookup)
  elseif(NOT ENABLE_ASAN AND NOT ENABLE_MSAN)
    target_link_options(ngx_http_datadog_module PRIVATE -static-libstdc++ -static-libgcc)
  endif()
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set(LINKER_SCRIPT ${CMAKE_SOURCE_DIR}/nginx_module.ld)
  set_target_properties(ngx_http_datadog_module PROPERTIES LINK_DEPENDS ${LINKER_SCRIPT})
  target_link_options(ngx_http_datadog_module PRIVATE "-Wl,--version-script=${LINKER_SCRIPT}")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
  set(EXPORTED_SYMBOLS ${CMAKE_SOURCE_DIR}/nginx_module.ld-prime)
  set_target_properties(ngx_http_datadog_module PROPERTIES LINK_DEPENDS ${EXPORTED_SYMBOLS})
  target_link_options(ngx_http_datadog_module PRIVATE "-Wl,-exported_symbols_list" "-Wl,${EXPORTED_SYMBOLS}")
endif()

if(NGINX_VERIFY_NEEDED AND NOT ENABLE_ASAN AND NOT ENABLE_MSAN)
  find_program(READELF readelf REQUIRED)
  add_custom_command(TARGET ngx_http_datadog_module POST_BUILD
    COMMAND ${CMAKE_COMMAND}
      -DREADELF=${READELF}
      -DLIBRARY=$<TARGET_FILE:ngx_http_datadog_module>
      -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/verify-needed.cmake)
endif()

if(CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
  include(./cmake/split_debug_info.cmake)
  split_debug_info(ngx_http_datadog_module)
endif()

add_library(ngx_http_datadog_static_lib STATIC EXCLUDE_FROM_ALL)
target_link_libraries(ngx_http_datadog_static_lib PUBLIC ngx_http_datadog_objs)

# vim: et ts=2 sw=2:
