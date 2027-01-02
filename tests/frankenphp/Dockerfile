# Builds php-debugger from the local checkout against FrankenPHP's bundled
# ZTS PHP, then runs it in worker mode so the new SAPI hooks can be exercised.
#
# Build context = repo root:
#   docker build -f tests/frankenphp/Dockerfile -t php-debugger-frankenphp .
#
# Another PHP version: add --build-arg PHP_VERSION=8.5
# Another FrankenPHP version: add --build-arg FRANKENPHP_VERSION=1.13.0
#
# Run (host listens on 9003 for the IDE):
#   docker run --rm -p 8080:80 \
#     -e XDEBUG_CLIENT_HOST=host.docker.internal \
#     -e XDEBUG_CLIENT_PORT=9003 \
#     php-debugger-frankenphp

ARG PHP_VERSION=8.4
ARG FRANKENPHP_VERSION=1

FROM dunglas/frankenphp:${FRANKENPHP_VERSION}-php${PHP_VERSION} AS build

RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential autoconf pkg-config git \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY . /src

# `.dockerignore` at the repo root keeps stale host build artifacts
# (Makefile, *.lo, *.dep, ... with absolute host paths baked in) out of
# the context. `phpize --clean` here is a belt-and-braces reset in case
# anything slipped through.
RUN phpize --clean 2>/dev/null || true \
 && phpize \
 && ./configure --enable-php-debugger \
 && make -j"$(nproc)" \
 && cp modules/php_debugger.so "$(php-config --extension-dir)/"

# ---- runtime ----
FROM dunglas/frankenphp:${FRANKENPHP_VERSION}-php${PHP_VERSION}

# Copy the whole versioned extensions dir so the .so lands at the exact
# path PHP's `extension_dir` points to.
COPY --from=build /usr/local/lib/php/extensions/ /usr/local/lib/php/extensions/

# Load as a Zend extension (not a regular extension).
# Host, port, and OPcache policy can be overridden when starting the container
# with environment variables. PHP INI does not support `${VAR:default}`
# fallback, so the entrypoint substitutes them before FrankenPHP starts.
RUN { \
      echo 'zend_extension=php_debugger.so'; \
      echo 'xdebug.mode=debug'; \
      echo 'xdebug.start_with_request=trigger'; \
      echo 'xdebug.opcache_policy=bypass'; \
      echo 'xdebug.client_host=host.docker.internal'; \
      echo 'xdebug.client_port=9003'; \
      echo 'xdebug.discover_client_host=0'; \
      echo 'xdebug.log=/tmp/xdebug.log'; \
      echo 'xdebug.log_level=7'; \
      echo 'xdebug.idekey=PHPSTORM'; \
    } > /usr/local/etc/php/conf.d/zz-php-debugger.ini

# Rewrite host/port from env vars if provided before handing off to FrankenPHP.
COPY tests/frankenphp/entrypoint.sh /usr/local/bin/php-debugger-entrypoint.sh
RUN chmod +x /usr/local/bin/php-debugger-entrypoint.sh
ENTRYPOINT ["/usr/local/bin/php-debugger-entrypoint.sh"]
CMD ["frankenphp", "run", "--config", "/etc/frankenphp/Caddyfile"]

COPY tests/frankenphp/app/        /app/
COPY tests/frankenphp/Caddyfile   /etc/frankenphp/Caddyfile

EXPOSE 80
