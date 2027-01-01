/*
   +----------------------------------------------------------------------+
   | Xdebug                                                               |
   +----------------------------------------------------------------------+
   | Copyright (c) 2002-2025 Derick Rethans                               |
   +----------------------------------------------------------------------+
   | This source file is subject to version 1.01 of the Xdebug license,   |
   | that is bundled with this package in the file LICENSE, and is        |
   | available at through the world-wide-web at                           |
   | https://xdebug.org/license.php                                       |
   | If you did not receive a copy of the Xdebug license and are unable   |
   | to obtain it through the world-wide-web, please send a note to       |
   | derick@xdebug.org so we can mail you a copy immediately.             |
   +----------------------------------------------------------------------+
 */

#include <string.h>

#include "lib/php-header.h"
#include "SAPI.h"

#include "php_xdebug.h"
#include "base/base.h"
#include "com.h"
#include "debugger.h"
#include "frankenphp.h"
#include "lib/lib.h"

ZEND_EXTERN_MODULE_GLOBALS(xdebug)

static int (*original_sapi_activate)(void)   = NULL;
static int (*original_sapi_deactivate)(void) = NULL;
static int is_frankenphp = 0;

int xdebug_frankenphp_in_use(void)
{
	return is_frankenphp;
}

/* Closes the debug session, or a connection that was never used for one */
static void close_connection(void)
{
	if (xdebug_is_debug_connection_active()) {
		XG_DBG(context).handler->remote_deinit(&(XG_DBG(context)));
		xdebug_mark_debug_connection_not_active();
	} else if (XG_BASE(early_connection) && XG_DBG(context).socket >= 0) {
		/* xdebug_connect_to_client() was the last statement that ran, so the
		 * handshake never did. Close the connection, or the next request
		 * would take it over. The callers clear do_connect_to_client, which
		 * stops the next statement from connecting again. */
		xdebug_close_socket(XG_DBG(context).socket);
		XG_DBG(context).socket = -1;
	}
	XG_BASE(early_connection) = 0;
}

/* Per-request reset, called at the start of each FrankenPHP worker request. */
static int xdebug_frankenphp_sapi_activate(void)
{
	int result = original_sapi_activate ? original_sapi_activate() : SUCCESS;

	if (!XDEBUG_MODE_IS(XDEBUG_MODE_STEP_DEBUG)) {
		return result;
	}

	/* Keep opcache's optimizer off. MINIT forces EXT_STMT for the whole
	 * process, but opcache stays enabled here, and the optimizer would move
	 * or drop the statements breakpoints resolve against. This has to happen
	 * per request rather than once at MINIT: a worker generation is a single
	 * PHP request, so the engine restores every INI value it altered when
	 * that generation ends, and MINIT does not run again when FrankenPHP
	 * starts the next one (max_requests, a watcher restart, a crash). */
	xdebug_disable_opcache_optimizer();

	/* Code that the worker script runs between two requests can start a
	 * session too, for example on an error. It must not carry over into this
	 * request, which has its own activation checks. This comes before the
	 * reset, as the IDE can still send commands while the session closes. */
	close_connection();

	/* Reset per-request debugger flags. The full RINIT path already ran once
	 * for the worker; here we only undo state that should not leak across
	 * requests inside the worker loop. */
	XG_DBG(detached)            = 0;
	XG_DBG(no_exec)             = 0;
	XG_DBG(breakpoints_allowed) = 1;

	XG_DBG(context).do_break             = 0;
	XG_DBG(context).do_step              = 0;
	XG_DBG(context).do_next              = 0;
	XG_DBG(context).do_finish            = 0;
	XG_DBG(context).do_connect_to_client = 0;

	XG_DBG(start_session_result) = -1;
	xdebug_debugger_reset_ide_key();

	/* Whether this request is to be debugged cannot be decided yet: FrankenPHP
	 * imports the superglobals of the new request only after sapi_activate().
	 * The flag makes the first call of the request reach
	 * xdebug_frankenphp_request_reinit(), which runs the normal activation
	 * checks. The observer stays off until then, as calls are not recorded
	 * yet: a session that an error starts during the import has to rebuild
	 * the stack. */
	XG_DBG(context).do_request_reinit = 1;
	XG_BASE(observer_active)          = 0;

	return result;
}

/* Per-request teardown, called at the end of each FrankenPHP worker request.
 * Tears down the DBGp session so the next request starts fresh. */
static int xdebug_frankenphp_sapi_deactivate(void)
{
	if (XDEBUG_MODE_IS(XDEBUG_MODE_STEP_DEBUG)) {
		close_connection();

		/* Code that the worker script runs between two requests belongs to
		 * neither of them */
		XG_DBG(context).do_request_reinit    = 0;
		XG_DBG(context).do_connect_to_client = 0;
		XG_BASE(observer_active)             = 0;
	}

	return original_sapi_deactivate ? original_sapi_deactivate() : SUCCESS;
}

/* Called for the function calls of a worker request until the activation
 * checks have run, before the stack frame is added. Runs the same checks as a
 * normal request does. Returns whether the observer needs to handle this call. */
bool xdebug_frankenphp_request_reinit(zend_execute_data *execute_data)
{
	/* FrankenPHP is still importing the superglobals, and a warning about the
	 * request data called the application's error handler (FrankenPHP 1.14
	 * turns that handler off here, older releases do not). Some superglobals
	 * are still those of the previous request, so leave the checks to a later
	 * call. Only a session that has started already needs this one. */
	if (!SG(sapi_started)) {
		return XG_BASE(observer_active);
	}

	XG_DBG(context).do_request_reinit = 0;

	/* FrankenPHP has re-armed the superglobals, but might not have built them */
	zend_is_auto_global_str((char*) ZEND_STRL("_GET"));
	zend_is_auto_global_str((char*) ZEND_STRL("_POST"));
	zend_is_auto_global_str((char*) ZEND_STRL("_COOKIE"));
	zend_is_auto_global_str((char*) ZEND_STRL("_SERVER"));
	zend_is_auto_global_str((char*) ZEND_STRL("_ENV"));

	/* Drop frames left behind by an earlier request: calls are not popped once
	 * the observer is turned off part-way through them */
	xdebug_vector_empty(XG_BASE(stack));

	/* The checks only start a session while the observer is on. If an error
	 * started one already, its IDE decided whether the observer is needed. */
	if (!xdebug_is_debug_connection_active()) {
		XG_BASE(observer_active) = 1;
	}

	xdebug_debug_init_if_requested_at_startup();

	/* With on-demand debugging a session can still start later in the request,
	 * and one that starts on an error needs the stack to be there already */
	if (!xdebug_is_debug_connection_active() && !XINI_DBG(on_demand_debugging_enabled)) {
		XG_BASE(observer_active) = 0;
		return false;
	}

	/* The IDE may have asked for nothing that needs the observer */
	if (!XG_BASE(observer_active)) {
		return false;
	}

	/* Add the frames of the worker loop that this call was made from. The
	 * frame for the call itself is added by the caller. */
	xdebug_rebuild_stack();
	if (EG(current_execute_data) == execute_data) {
		xdebug_vector_pop(XG_BASE(stack));
	}

	return true;
}

void xdebug_frankenphp_minit(void)
{
	/* FrankenPHP's worker loop dispatches through sapi_module.activate and
	 * .deactivate around every request, while RINIT and RSHUTDOWN run once
	 * per worker — so these two pointers are the only per-request hook we
	 * get. FrankenPHP itself installs no activate hook (the pointer is NULL
	 * here, unlike deactivate), which is why the wrapper below calls the
	 * saved original only when there is one. */
	if (!sapi_module.name || strcmp(sapi_module.name, "frankenphp") != 0) {
		return;
	}

	is_frankenphp = 1;

	original_sapi_activate    = sapi_module.activate;
	sapi_module.activate      = xdebug_frankenphp_sapi_activate;

	original_sapi_deactivate  = sapi_module.deactivate;
	sapi_module.deactivate    = xdebug_frankenphp_sapi_deactivate;

	/* In worker mode the per-request decision to debug is made by
	 * sapi_activate, but PHP_RINIT runs only once at worker startup —
	 * before any request has set a trigger. The normal RINIT path skips
	 * setting ZEND_COMPILE_EXTENDED_STMT when no IDE is connected. With
	 * the worker flow, that means user files compiled by later trigger
	 * requests still have no EXT_STMT opcodes, so line breakpoints can
	 * never resolve. Force it on for the whole process — the small
	 * per-statement overhead is acceptable for a SAPI that exists to
	 * serve interactive workloads. Unlike an INI setting this survives
	 * worker restarts, as the engine never resets compiler_options.
	 * The matching optimizer disable lives in sapi_activate. */
	CG(compiler_options) |= ZEND_COMPILE_EXTENDED_STMT;
}

void xdebug_frankenphp_mshutdown(void)
{
	if (!is_frankenphp) {
		return;
	}

	sapi_module.activate     = original_sapi_activate;
	sapi_module.deactivate   = original_sapi_deactivate;
	original_sapi_activate   = NULL;
	original_sapi_deactivate = NULL;
	is_frankenphp            = 0;
}
