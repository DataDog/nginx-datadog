# Datadog Nginx Module

<img alt="Datadog Nginx" src="mascot.svg" height="200"/>

This repository contains the source code for the `ngx_http_datadog_module`, an Nginx module that
integrates Datadog [APM](https://docs.datadoghq.com/tracing) and [Application Security
Management](https://docs.datadoghq.com/security/application_security) into Nginx.

## Usage

1. Download a gzipped tarball from a [recent
   release](https://github.com/DataDog/nginx-datadog/releases), extract it to wherever Nginx looks
   for modules (e.g. `/usr/lib/nginx/modules/`).
2. Add the following line to the top of the main Nginx configuration (e.g.
   `/etc/nginx/nginx.conf`):

```nginx
load_module modules/ngx_http_datadog_module.so;
```

Tracing is automatically added to all endpoints by default. For more information, see the
[Configuration documentation](doc/configurtion.md).

## Compatibility

> [!IMPORTANT]
> We provide support for Nginx versions up to their End Of Life, extended by one year. [Aligned with
> the Nginx release cycle](https://docs.nginx.com/nginx/releases), this entails support for the four
> most recent Nginx versions.
>
> If you plan to add tracing features to an older Nginx version using our module, please check out
> [the build section](#building-the-module) for guidance.

There are two tarballs (the actual executable module and, separately, the debug symbols) per each
combination of: 1) Nginx version, 2) architecture, 3) whether AppSec is built in or not. The main
tarball contains a single file, `ngx_http_datadog_module.so`, which is the Datadog Nginx module.

The naming convention is:

- `ngx_http_datadog_module-<arch>-<version>.so.tgz` for builds without appsec support;
- `ngx_http_datadog_module-appsec-<arch>-<version>.so.tgz` for builds with appsec support.

> [!IMPORTANT]
> The AppSec variants require Nginx to have been built with `--threads` (thread support).

Supported architectures (`<arch>`) are `amd64` and `arm64`.

While it _may_ be possible to build the extension against an older version, this is not guaranteed;
in particular, AppSec builds require a feature introduced in version 1.21.4.

## Default Behavior

Unless otherwise configured, `ngx_http_datadog_module` adds the following default behavior to Nginx:

### Tracing

- Connect to the Datadog agent at `http://localhost:8126`.
- Create one span per request:
  - Service name is "nginx".
  - Operation name is "nginx.request".
  - Resource name is `"$request_method $uri"`, e.g. "GET /api/book/0-345-24223-8/title".
  - Includes multiple `http.*`
    [tags](https://github.com/DataDog/nginx-datadog/blob/535a291ce96d8ca80cb12b22febac1e138e45847/src/tracing_library.cpp#L187-L203).

Custom configuration can be specified via the [datadog\_*](doc/configuration.md) family of
directives in Nginx's configuration file, or via [environment
variables](https://github.com/DataDog/dd-trace-cpp/blob/main/include/datadog/environment.h).

## Enabling AppSec

To enable AppSec, besides using the correct binary (the relase artifact with "-appsec") in the name,
it's necessary to edit the Nginx configuration:

- Set `datadog_appsec_enabled on;`.
- Define one (or more thread pools).
- Choose which thread pool AppSec will use, either on a global or a per-location
  basis.

For more information, see the [Configuration documentation](doc/configuration.md).

## HTTP Payload Capture (capture builds)

Builds configured with `NGINX_DATADOG_CAPTURE_ENABLED=ON` can record HTTP
requests (headers, the first 64 KiB of the request body and the reason Nginx
rejected a request) as JSON Lines, one file per worker process. The feature is
off in release binaries and, within a capture build, inactive until the
`datadog_capture_rule_file` and `datadog_capture_output_dir` directives are
configured and a rule is active.

For more information, see the [Configuration documentation](doc/configuration.md).

## Building the Module

If the version of Nginx you’re using is no longer supported by this repository, you can build the
module by following the steps below.

This repository uses [git submodules](https://git-scm.com/book/en/v2/Git-Tools-Submodules) for some
of its dependencies. To ensure all dependencies are available or updated before building, run the
following command:

```shell
git submodule update --init --recursive
```

### Prerequisites

Before building the module, ensure your environment meets the following requirements:

- Recent C and C++ toolchain (`clang` or `gcc/g++`) (must support at least some C++20 features).
- Make.
- CMake `v3.24` or newer.
- Architecture is either `x86_64` or `arm64`.

### Building Using Docker

We recommend using Docker which greatly simplify the build process for various environments. Below
are specific commands and options for different build targets.

> [!IMPORTANT]
> Be sure to match the version of Nginx, OpenResty, or Ingress Nginx with the version you are using
> in your environment to avoid compatibility issues.

#### Building for Nginx

> [!NOTE]
> The `build-musl` target builds against [musl](https://www.musl-libc.org/) to guarantee
> portability. Tracing and AppSec builds use the pinned shared toolchain image directly. RUM
> injection builds create the extended build image because they also require Rust and `cbindgen`.

```shell
WAF=ON ARCH=x86_64 NGINX_VERSION=1.29.7 make build-musl
```

Options:

- `WAF=<ON|OFF>`: Enable (`ON`) or disable (`OFF`) AppSec.
- `ARCH=<x86_64|aarch64>`: Specify the CPU architecture.
- `NGINX_VERSION=<version>`: Specify the Nginx version to build.
- `RUM=<ON|OFF>`: Enable (`ON`) or disable (`OFF`) RUM injection. It cannot be enabled with AppSec.
- `ASAN=<ON|OFF>`: Enable (`ON`) or disable (`OFF`) ASAN/UBSan.

The Nginx module will be generated at `.musl-build/ngx_http_datadog_module.so`.

### Building for OpenResty Using Docker

> [!NOTE]
> The `build-openresty` target builds against [musl](https://www.musl-libc.org/) to guarantee
> portability.

To build the module for OpenResty:

```shell
WAF=ON ARCH=x86_64 RESTY_VERSION=1.29.2.1 make build-openresty
```

Options:

- `WAF=<ON|OFF>`: Enable (`ON`) or disable (`OFF`) AppSec.
- `ARCH=<x86_64|aarch64>`: Specify the CPU architecture.
- `RESTY_VERSION=<version>`: Specify the OpenResty version to build.

The Nginx module will be generated at `.openresty-build/ngx_http_datadog_module.so`.

### Building for Ingress Nginx Using Docker

> [!NOTE]
> The `build-ingress-nginx` target builds against [musl](https://www.musl-libc.org/) to guarantee
> portability.

To build the module for [Ingress Nginx](https://github.com/kubernetes/ingress-nginx):

```shell
WAF=ON ARCH=x86_64 INGRESS_NGINX_VERSION=1.15.1 make build-ingress-nginx
```

Options:

- `WAF=<ON|OFF>`: Enable (`ON`) or disable (`OFF`) AppSec.
- `ARCH=<x86_64|aarch64>`: Specify the CPU architecture.
- `INGRESS_NGINX_VERSION=<version>`: Specify the version Ingress Nginx to build.

The Nginx module will be generated at `.musl-build/ngx_http_datadog_module.so`.

## Running Tests

Prerequisites:

- Docker and Docker Compose v2
- uv installed

To build the module and run all integration tests:

```shell
NGINX_VERSION=1.31.1 make build-and-test
```

Set `WAF=ON` to build with AppSec and run the AppSec tests. To test against another Nginx image,
set `BASE_IMAGE`, for example `BASE_IMAGE=nginx:1.28.4-alpine`.

To run the tests again using the existing module:

```shell
NGINX_VERSION=1.31.1 make test
```

For RUM development, build and test once, then use the existing module for later test runs. This
avoids rebuilding the extended build image:

```shell
RUM=ON NGINX_VERSION=1.31.1 make build-and-test
RUM=ON NGINX_VERSION=1.31.1 make test
```

Use `TEST_ARGS` to run a specific test:

```shell
NGINX_VERSION=1.31.1 \
  TEST_ARGS="cases.auto_propagation.test_http.TestHTTP.test_auto_propagation" \
  make test
```

To build and test with ASAN/UBSan:

```shell
ASAN=ON ARCH=x86_64 NGINX_VERSION=1.31.1 make build-and-test
```

`BASE_IMAGE` is ignored in ASAN mode because the test runner builds an instrumented Nginx image.

See [test](test/README.md) and [test/cases](test/cases/README.md) for details and advanced usage.

## Security

If you discover a security vulnerablity in this softwa Datadog Nginx module, please refer to the
[Security Policy](SECURITY.md).

## Acknowledgements

This project is based largely on previous work. See [CREDITS.md](CREDITS.md).
