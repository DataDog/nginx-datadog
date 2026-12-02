# Ingres Nginx Support for Datadog

[Ingress Nginx](https://github.com/kubernetes/ingress-nginx) is one of the [Kubernetes Ingress
controller](https://kubernetes.io/docs/concepts/services-networking/ingress/) that uses Nginx as a
reverse proxy and load balancer. In a Kubernetes cluster, external access is restricted by default
for security reasons. An Ingress controller enables traffic from the outside world to reach your
services, based on Ingress rules.

The Ingress Nginx controller is managed through [Kubernetes
resources](https://kubernetes.io/docs/concepts/extend-kubernetes/api-extension/custom-resources/),
but customization of the underlying Nginx configuration is typically limited beyond its intended use
case. However, Ingress Nginx allows the addition of extra Nginx modules for extended functionality.
To take advantage of this feature with `nginx-datadog`, we provide **init containers**.

## How to Enable `nginx-datadog` In Ingress Nginx?

To integrate `nginx-datadog` with Ingress Nginx, you need to add one of our [init
container](https://hub.docker.com/r/datadog/ingress-nginx-injection) to your pod specification and
configure Nginx to load the `nginx-datadog` module.

The following Helm values demonstrates how to inject `nginx-datadog` module into an Ingress Nginx
controller:

```yaml
controller:
  config:
    main-snippet: "load_module /modules_mount/ngx_http_datadog_module.so;"
  opentelemetry:
    enabled: false
  extraModules:
    - name: nginx-datadog
      image:
        registry: docker.io
        image: datadog/ingress-nginx-injection
        # The tag should match the version of the Ingress Nginx controller.
        # For example, this will inject the Datadog module for Ingress v1.10.0.
        # Check <https://hub.docker.com/repository/docker/datadog/ingress-nginx-injection/tags>
        # for the list of all versions supported.
        tag: "v1.10.0"
        distroless: false
```

Check [our details examples](../example/ingress-nginx) to help you set up Ingress Nginx with
`nginx-datadog`.

## How Does It Work?

Init containers are special containers that run before the main container in a Kubernetes pod. In
this case, the Datadog init container is responsible for copying the `nginx-datadog` module into a
shared volume that will be accessible by the main Ingress Nginx container.

When the main Ingress Nginx controller starts, the Nginx configuration must be updated with the
`load_module` directive, allowing it to load the Datadog module seamlessly.

> [!WARNING]
> We provide a specific init container **for each Ingress Nginx controller version**. This is
> crucial because **each** init container must match the underlying Nginx version. Be sure to choose
> the version of the Datadog init container matching your Ingress Nginx version to ensure
> compatibility.

## Interaction With OpenTelemetry

By default, Ingress Nginx includes an OpenTelemetry (OTel) module, which can be enabled via the
`enable-opentelemetry: true` setting in the [ingress-nginx
ConfigMap](https://kubernetes.github.io/ingress-nginx/user-guide/nginx-configuration/configmap/#enable-opentelemetry).
However, if you are using `nginx-datadog` for tracing, we recommend **disabling** OpenTelemetry to
prevent duplicate tracing data from both the OTel and Datadog modules.

To disable OpenTelemetry, set `enable-opentelemetry: false`.
