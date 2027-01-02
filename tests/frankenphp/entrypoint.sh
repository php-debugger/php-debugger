#!/bin/sh
# Set xdebug.client_host, xdebug.client_port, and xdebug.opcache_policy from
# environment variables before FrankenPHP starts. PHP INI has no native
# ${VAR:default} fallback, so we do it here.
set -e

INI=/usr/local/etc/php/conf.d/zz-php-debugger.ini

if [ -n "$XDEBUG_CLIENT_HOST" ]; then
    sed -i "s|^xdebug.client_host=.*|xdebug.client_host=${XDEBUG_CLIENT_HOST}|" "$INI"
fi
if [ -n "$XDEBUG_CLIENT_PORT" ]; then
    sed -i "s|^xdebug.client_port=.*|xdebug.client_port=${XDEBUG_CLIENT_PORT}|" "$INI"
fi
if [ -n "$XDEBUG_OPCACHE_POLICY" ]; then
    sed -i "s|^xdebug.opcache_policy=.*|xdebug.opcache_policy=${XDEBUG_OPCACHE_POLICY}|" "$INI"
fi
# Extra INI lines, separated by ';'. They come last, so they win.
if [ -n "$XDEBUG_EXTRA_INI" ]; then
    echo "$XDEBUG_EXTRA_INI" | tr ';' '\n' >> "$INI"
fi

exec docker-php-entrypoint "$@"
