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

#ifndef __XDEBUG_DEBUGGER_FRANKENPHP_H__
#define __XDEBUG_DEBUGGER_FRANKENPHP_H__

/*
 * FrankenPHP worker mode support.
 *
 * In FrankenPHP worker mode, MINIT/RINIT/RSHUTDOWN/MSHUTDOWN run once per
 * worker (not per request). Per-request setup happens through
 * sapi_module.activate / deactivate. We hook those to drive a per-request
 * debugger lifecycle so the debug session is reset between requests. The
 * activation checks need the superglobals, which are not there yet during
 * sapi_activate(), so they run at the first function call of the request.
 *
 * If the SAPI is not "frankenphp", these functions are no-ops.
 */
void xdebug_frankenphp_minit(void);
void xdebug_frankenphp_mshutdown(void);

/* True once MINIT has confirmed we are running on the FrankenPHP SAPI, which
 * needs the observer installed for every function regardless of whether a
 * debug session is active right now. */
int xdebug_frankenphp_in_use(void);

/* True from the start of a worker request until its first function call after
 * the superglobals were imported. The observer is off in the meantime, unless a
 * session starts. RINIT clears it, so it is never set for requests that run the
 * normal lifecycle. */
#define xdebug_frankenphp_reinit_pending() (XG_DBG(context).do_request_reinit)

bool xdebug_frankenphp_request_reinit(zend_execute_data *execute_data);

#endif /* __XDEBUG_DEBUGGER_FRANKENPHP_H__ */
