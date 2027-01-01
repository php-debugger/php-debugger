#!/usr/bin/env bash
#
# Automated regression test: in FrankenPHP worker mode, requests that run
# without a debug client must not stop later requests from hitting
# breakpoints. The engine caches the observer decision per function and the
# worker reuses op_arrays across requests, so a single un-debugged request used
# to blacklist every function it touched for the rest of the worker's life.
#
# It also checks that worker requests follow the same activation rules as
# normal requests: triggers, xdebug.trigger_value, xdebug.start_with_request,
# XDEBUG_IGNORE, and starting and stopping a session.
#
# Scenarios, each against a fresh worker:
#
#   poisoned  N requests with no trigger, then requests with one — must break
#   control   a trigger request against an untouched worker — must break
#   no breakpoints   the IDE sets none — later triggers must still connect
#   activation       one worker per start_with_request / trigger_value setting
#   no IDE           a request must try to connect only once
#   on demand        a connection that was never used must not be reopened
#   upon error       a session started by an error must have the full stack,
#                    also when the error is raised between two requests
#   carry over       such a session must end before the next request
#   startup error    an error raised while FrankenPHP imports the request data
#                    must not affect the activation checks, and a session that
#                    it starts must have the full stack
#
# Run from the repo root:
#
#   tests/frankenphp/run-worker-tests.sh
#
# Environment overrides: IMAGE, HTTP_PORT, DBGP_PORT, POISON_REQUESTS,
# TRIGGER_REQUESTS, OPCACHE_POLICY (bypass or shared), PHP_VERSION (default
# 8.4), FRANKENPHP_VERSION (default 1, the latest), SKIP_BUILD=1 (reuse an
# already built image). FrankenPHP before 1.14 calls the worker's error handler
# while it imports the request data, later releases do not: test both.

set -euo pipefail

IMAGE="${IMAGE:-php-debugger-frankenphp}"
HTTP_PORT="${HTTP_PORT:-8081}"
DBGP_PORT="${DBGP_PORT:-9004}"
POISON_REQUESTS="${POISON_REQUESTS:-200}"
TRIGGER_REQUESTS="${TRIGGER_REQUESTS:-5}"
OPCACHE_POLICY="${OPCACHE_POLICY:-bypass}"
PHP_VERSION="${PHP_VERSION:-8.4}"
FRANKENPHP_VERSION="${FRANKENPHP_VERSION:-1}"
CONTAINER="${CONTAINER:-php-debugger-frankenphp-test}"

repo_root="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$repo_root"

# "/" would run index.php outside of the worker
URL="http://localhost:$HTTP_PORT/worker.php"

workdir="$(mktemp -d)"
listener_pid=""

cleanup() {
	[ -n "$listener_pid" ] && kill "$listener_pid" 2>/dev/null || true
	docker rm -f "$CONTAINER" >/dev/null 2>&1 || true
	rm -rf "$workdir"
}
trap cleanup EXIT

fail() {
	echo "FAIL: $*" >&2
	exit 1
}

python3 - "$DBGP_PORT" <<'EOF' || fail "port $DBGP_PORT is already in use — set DBGP_PORT to a free port (an IDE listening on 9003 is the usual culprit)"
import socket, sys
s = socket.socket()
try:
    s.bind(("0.0.0.0", int(sys.argv[1])))
except OSError:
    sys.exit(1)
finally:
    s.close()
EOF

case "$OPCACHE_POLICY" in
	bypass|shared) ;;
	*) fail "OPCACHE_POLICY must be bypass or shared (got '$OPCACHE_POLICY')" ;;
esac

if [ "${SKIP_BUILD:-0}" != "1" ]; then
	echo "==> building $IMAGE (PHP $PHP_VERSION, FrankenPHP $FRANKENPHP_VERSION)"
	docker build -q --build-arg PHP_VERSION="$PHP_VERSION" --build-arg FRANKENPHP_VERSION="$FRANKENPHP_VERSION" -f tests/frankenphp/Dockerfile -t "$IMAGE" . >/dev/null
fi

echo "==> xdebug.opcache_policy=$OPCACHE_POLICY"

# Starts a fresh worker plus a fresh DBGp listener, so no state leaks between
# scenarios. $1 is the listener log ("" to have no IDE listening), $2 holds
# extra INI lines separated by ';'.
start_worker() {
	local log="$1" extra_ini="${2:-}"

	docker rm -f "$CONTAINER" >/dev/null 2>&1 || true
	[ -n "$listener_pid" ] && kill "$listener_pid" 2>/dev/null || true

	listener_pid=""
	if [ -n "$log" ]; then
		DBGP_PORT="$DBGP_PORT" python3 tests/frankenphp/dbgp_listener.py >"$log" 2>&1 &
		listener_pid=$!
		disown "$listener_pid" 2>/dev/null || true
	fi

	docker run -d --name "$CONTAINER" \
		-p "$HTTP_PORT:80" \
		--add-host=host.docker.internal:host-gateway \
		-e XDEBUG_CLIENT_HOST=host.docker.internal \
		-e XDEBUG_CLIENT_PORT="$DBGP_PORT" \
		-e XDEBUG_OPCACHE_POLICY="$OPCACHE_POLICY" \
		-e XDEBUG_EXTRA_INI="$extra_ini" \
		"$IMAGE" >/dev/null

	local i
	for i in $(seq 1 60); do
		if curl -fsS -o "$workdir/body" "$URL" 2>/dev/null; then
			# index.php shows the worker loop's counter: without it, the
			# request was served outside of the worker
			grep -q 'iter=[0-9]' "$workdir/body" || fail "$URL is not served by the worker"
			docker exec "$CONTAINER" grep -qx "xdebug.opcache_policy=$OPCACHE_POLICY" /usr/local/etc/php/conf.d/zz-php-debugger.ini \
				|| fail "worker did not apply xdebug.opcache_policy=$OPCACHE_POLICY"
			return 0
		fi
		sleep 1
	done

	docker logs "$CONTAINER" >&2 || true
	fail "worker did not answer on port $HTTP_PORT within 60s"
}

hits() {
	grep -c 'BREAKPOINT HIT' "$1" || true
}

stacks_ok() {
	grep -c 'STACK OK' "$1" || true
}

echo "==> scenario 1: $POISON_REQUESTS requests without a trigger, then $TRIGGER_REQUESTS with one"
start_worker "$workdir/poisoned.log"
for _ in $(seq 1 "$POISON_REQUESTS"); do
	curl -fsS -o /dev/null "$URL"
done
for _ in $(seq 1 "$TRIGGER_REQUESTS"); do
	curl -fsS -o /dev/null "$URL?XDEBUG_TRIGGER=1"
	sleep 0.3
done
sleep 2
poisoned_hits="$(hits "$workdir/poisoned.log")"
echo "    breakpoints hit: $poisoned_hits/$TRIGGER_REQUESTS"
[ "$poisoned_hits" -eq "$TRIGGER_REQUESTS" ] || {
	cat "$workdir/poisoned.log" >&2
	fail "breakpoints stopped firing after un-debugged requests"
}
poisoned_stacks="$(stacks_ok "$workdir/poisoned.log")"
echo "    stacks containing the caller: $poisoned_stacks/$TRIGGER_REQUESTS"
[ "$poisoned_stacks" -eq "$TRIGGER_REQUESTS" ] || {
	cat "$workdir/poisoned.log" >&2
	fail "the debugger stopped but could not see the enclosing function — the observer was blacklisted by the un-debugged requests"
}

echo "==> scenario 2: a trigger request against a fresh worker"
start_worker "$workdir/control.log"
curl -fsS -o /dev/null "$URL?XDEBUG_TRIGGER=1"
sleep 2
control_hits="$(hits "$workdir/control.log")"
echo "    breakpoints hit: $control_hits/1"
[ "$control_hits" -eq 1 ] || {
	cat "$workdir/control.log" >&2
	fail "a plain trigger request did not hit the breakpoint"
}
[ "$(stacks_ok "$workdir/control.log")" -eq 1 ] || {
	cat "$workdir/control.log" >&2
	fail "a plain trigger request produced an incomplete stack"
}

sessions() {
	grep -c 'connected from' "$1" || true
}

# expect <sessions> <label> [curl arguments...]: sends one request to the
# worker and checks how many debug sessions it opened. Leaves the response
# headers in $workdir/headers, and the DBGp init packet, if any, in $last_init.
last_init=""
expect() {
	local want="$1" label="$2" before got
	shift 2

	before="$(sessions "$log")"
	curl -fsS -m 10 -o /dev/null -D "$workdir/headers" "$@" || fail "$label: request failed"
	sleep 0.2
	got=$(( $(sessions "$log") - before ))
	echo "    $label: $got session(s)"
	[ "$got" -eq "$want" ] || { cat "$log" >&2; fail "$label: expected $want session(s), got $got"; }
	last_init="$(grep '^<init ' "$log" | tail -1 || true)"
}

expect_idekey() {
	[[ "$last_init" == *"idekey=\"$1\""* ]] || fail "expected IDE key '$1' in: $last_init"
}

expect_cookie() {
	grep -qi "^set-cookie: $1" "$workdir/headers" || { cat "$workdir/headers" >&2; fail "expected a '$1' cookie"; }
}

log="$workdir/activation.log"

echo "==> scenario 3: the IDE sets no breakpoints"
DBGP_BREAKPOINT="" start_worker "$log"
for i in 1 2 3; do
	expect 1 "trigger $i" "$URL?XDEBUG_TRIGGER=1"
done

echo "==> scenario 4: start_with_request=trigger"
start_worker "$log"
# Twice: the second round meets a worker that has already been debugged
for round in 1 2; do
	echo "  round $round"
	expect 0 "no trigger" "$URL"
	expect 1 "GET trigger" "$URL?XDEBUG_TRIGGER=one"
	expect_idekey one
	expect 1 "GET trigger without a value" "$URL?XDEBUG_TRIGGER"
	expect 1 "GET trigger, PHP_DEBUGGER_ spelling" "$URL?PHP_DEBUGGER_TRIGGER=1"
	expect 1 "POST trigger" -d XDEBUG_TRIGGER=1 "$URL"
	expect 0 "POST without a trigger" -d a=1 "$URL"
	expect 0 "XDEBUG_IGNORE" "$URL?XDEBUG_TRIGGER=1&XDEBUG_IGNORE=1"
	expect 1 "XDEBUG_SESSION_START" "$URL?XDEBUG_SESSION_START=abc"
	expect_idekey abc
	expect_cookie XDEBUG_SESSION=abc
	expect 1 "session cookie" -b XDEBUG_SESSION=abc "$URL"
	expect 1 "XDEBUG_SESSION_STOP" -b XDEBUG_SESSION=abc "$URL?XDEBUG_SESSION_STOP=1"
	expect_cookie XDEBUG_SESSION=deleted
	expect_cookie PHP_DEBUGGER_SESSION=deleted
	expect 0 "XDEBUG_SESSION_STOP without a session" "$URL?XDEBUG_SESSION_STOP=1"
	expect_cookie XDEBUG_SESSION=deleted
	# Arrays: these must not reach the worker's error handler, which throws
	expect 0 "XDEBUG_SESSION_START[]" "$URL?XDEBUG_SESSION_START%5B%5D=x"
	expect 0 "XDEBUG_TRIGGER[]" "$URL?XDEBUG_TRIGGER%5B%5D=x"
done

echo "==> scenario 5: trigger_value"
start_worker "$log" "xdebug.trigger_value=s3cret"
for round in 1 2; do
	echo "  round $round"
	expect 0 "wrong value" "$URL?XDEBUG_TRIGGER=1"
	expect 0 "wrong value in cookie" -b XDEBUG_SESSION=1 "$URL"
	expect 0 "XDEBUG_SESSION_START" "$URL?XDEBUG_SESSION_START=s3cret"
	expect 1 "right value" "$URL?XDEBUG_TRIGGER=s3cret"
done

echo "==> scenario 6: start_with_request=no"
start_worker "$log" "xdebug.start_with_request=no"
expect 0 "GET trigger" "$URL?XDEBUG_TRIGGER=1"
expect 0 "session cookie" -b XDEBUG_SESSION=1 "$URL"
expect 0 "XDEBUG_SESSION_START" "$URL?XDEBUG_SESSION_START=1"

echo "==> scenario 7: start_with_request=yes"
start_worker "$log" "xdebug.start_with_request=yes"
for round in 1 2; do
	echo "  round $round"
	expect 1 "XDEBUG_SESSION_START" "$URL?XDEBUG_SESSION_START=abc"
	expect_idekey abc
	expect_cookie XDEBUG_SESSION=abc
	expect 1 "no trigger" "$URL"
	expect_idekey PHPSTORM
	expect 0 "XDEBUG_IGNORE" "$URL?XDEBUG_IGNORE=1"
done

echo "==> scenario 8: no IDE listening"
start_worker ""
failures() {
	docker exec "$CONTAINER" grep -c 'Could not connect\|Time-out connecting' /tmp/xdebug.log || true
}
before="$(failures)"
curl -fsS -o /dev/null "$URL?XDEBUG_TRIGGER=1"
attempts=$(( $(failures) - before ))
echo "    connection attempts: $attempts"
[ "$attempts" -eq 1 ] || fail "expected 1 connection attempt, got $attempts"

echo "==> scenario 9: xdebug_connect_to_client() is the last call of a request"
start_worker "$log" "xdebug.on_demand_debugging_enabled=1"
for round in 1 2; do
	echo "  round $round"
	# A second connection would come from the worker loop, and stay open for
	# the next request
	expect 1 "xdebug_connect_to_client()" "$URL?connect=1"
	expect 0 "next request" "$URL"
done

echo "==> scenario 10: start_upon_error=yes with on-demand debugging"
DBGP_BREAKPOINT="-t exception -x Warning" start_worker "$log" "xdebug.on_demand_debugging_enabled=1;xdebug.start_upon_error=yes;display_errors=0"
for round in 1 2; do
	echo "  round $round"
	expect 0 "no error" "$URL"
	expect 1 "warning" "$URL?warn=1"
	[ "$(stacks_ok "$log")" -eq "$round" ] || { cat "$log" >&2; fail "a session started by an error has an incomplete stack"; }
done

echo "==> scenario 11: start_upon_error=yes, with the error raised between two requests"
DBGP_BREAKPOINT="-t exception -x Warning" start_worker "$log" "xdebug.on_demand_debugging_enabled=1;xdebug.start_upon_error=yes;display_errors=0"
for round in 1 2; do
	echo "  round $round"
	expect 0 "no error" "$URL"
	expect 1 "warning after the request" "$URL?warn_after=1"
	# The response does not wait for this code, so the stack can come later
	for _ in $(seq 1 20); do
		[ "$(grep -c '<stack ' "$log" || true)" -ge "$round" ] && break
		sleep 0.1
	done
	stack="$(grep '<stack ' "$log" | tail -1 || true)"
	[[ "$stack" == *'where="after_request"'* && "$stack" != *'where="frankenphp_handle_request"'* ]] \
		|| { cat "$log" >&2; fail "a session started by an error between two requests has the wrong stack"; }
done

echo "==> scenario 12: a session started between two requests does not carry over"
start_worker "$log" "xdebug.on_demand_debugging_enabled=1;xdebug.start_upon_error=yes;display_errors=0"
# expect_hits <total> <label>: every request runs the line with the breakpoint
expect_hits() {
	sleep 0.3
	[ "$(hits "$log")" -eq "$1" ] || { cat "$log" >&2; fail "$2: expected $1 breakpoint(s) hit so far, got $(hits "$log")"; }
}
for round in 1 2; do
	echo "  round $round"
	expect 1 "warning after the request" "$URL?warn_after=1"
	expect 0 "no trigger" "$URL"
	expect_hits $(( round - 1 )) "a request without a trigger"
	expect 1 "warning after the request" "$URL?warn_after=1"
	expect 0 "XDEBUG_IGNORE" "$URL?XDEBUG_IGNORE=1"
	expect_hits $(( round - 1 )) "a request with XDEBUG_IGNORE"
	expect 1 "warning after the request" "$URL?warn_after=1"
	expect 1 "trigger" "$URL?XDEBUG_TRIGGER=1"
	expect_hits "$round" "a request with a trigger"
done

# More variables than max_input_vars allows: PHP warns about them while
# FrankenPHP imports the superglobals
too_many_fields="a=1&b=1&c=1&d=1&e=1&f=1&g=1"

echo "==> scenario 13: a warning while the request data is imported"
start_worker "$log" "max_input_vars=5;display_errors=0"
for round in 1 2; do
	echo "  round $round"
	# $_COOKIE is still that of the previous request when the warning is raised
	expect 0 "no trigger" "$URL"
	expect 1 "too many fields, session cookie" -b XDEBUG_SESSION=1 -d "$too_many_fields" "$URL"
	expect_hits "$round" "too many fields, session cookie"
	expect 0 "too many fields, no trigger" -d "$too_many_fields" "$URL"
done

echo "==> scenario 14: start_upon_error=yes, with a warning while the request data is imported"
DBGP_BREAKPOINT="-t exception -x Warning" start_worker "$log" "xdebug.start_with_request=yes;xdebug.start_upon_error=yes;max_input_vars=5;display_errors=0"
for round in 1 2; do
	echo "  round $round"
	# This one turns the observer off and leaves no stack behind
	expect 0 "XDEBUG_IGNORE" "$URL?XDEBUG_IGNORE=1"
	expect 1 "too many fields" -d "$too_many_fields" "$URL"
	[ "$(grep -c '<stack where="frankenphp_handle_request" level="0".*<stack where="{main}" level="1"' "$log" || true)" -eq "$round" ] \
		|| { cat "$log" >&2; fail "a session started while the request data is imported has the wrong stack"; }
done

echo "PASS: FrankenPHP worker mode"
