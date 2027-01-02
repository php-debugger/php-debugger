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

#ifndef __XDEBUG_BASE_GLOBALS_H__
#define __XDEBUG_BASE_GLOBALS_H__

#include "lib/hash.h"
#include "lib/llist.h"
#include "lib/vector.h"

#if PHP_WIN32
typedef void (WINAPI *WIN_PRECISE_TIME_FUNC)(LPFILETIME);
#endif

typedef struct _xdebug_nanotime_context {
	uint64_t start_abs;
	uint64_t last_abs;
#if PHP_WIN32 | HAVE_XDEBUG_CLOCK_GETTIME | HAVE_XDEBUG_CLOCK_GETTIME_NSEC_NP
	uint64_t start_rel;
	uint64_t last_rel;
	int      use_rel_time;
#endif
#if PHP_WIN32
	WIN_PRECISE_TIME_FUNC win_precise_time_func;
	uint64_t win_freq;
#endif
} xdebug_nanotime_context;

typedef struct _xdebug_base_globals_t {
	xdebug_vector *stack;
	xdebug_hash   *fiber_stacks;
	xdebug_nanotime_context nanotime_context;
	uint64_t      start_nanotime;
	unsigned int  working_tsc_clock; /* -1 = unknown, 0 = not available, 1 = available */
	unsigned int  prev_memory;
	zend_bool     in_debug_info;
	zend_long     error_reporting_override;
	zend_bool     error_reporting_overridden;
	unsigned int  function_count;
	zend_string  *last_eval_statement;
	char         *last_exception_trace;
	zend_bool     statement_handler_enabled;
	zend_bool	  early_connection;
	zend_bool     opcache_disabled_for_request;

	/* in-execution checking */
	zend_bool  in_execution;
	zend_bool  observer_active;     /* true when debug session is active or needs init */
	zend_bool  stack_needs_sync;    /* true when the engine might not report every call to the observer */
	zend_bool  stack_sync_paused;   /* true while code runs for the IDE, on top of the stack that it is looking at */
	zend_bool  in_var_serialisation;

	/* Systemd Private Temp */
	char         *private_tmp;

#if HAVE_XDEBUG_CONTROL_SOCKET_SUPPORT
	/* Control Socket */
	char      *control_socket_path;
	zend_long  control_socket_last_trigger;
# ifdef __linux__
	int        control_socket_fd;
# elif WIN32
	HANDLE      control_socket_h;
	OVERLAPPED  control_socket_ov;
# endif
#endif

	/* PHP versions */
	const char   *php_version_compile_time;
	const char   *php_version_run_time;
} xdebug_base_globals_t;

typedef struct _xdebug_base_settings_t {
#if HAVE_XDEBUG_CONTROL_SOCKET_SUPPORT
	int           control_socket_granularity;
	zend_long     control_socket_threshold_ms;
#endif
	zend_long     max_nesting_level;
} xdebug_base_settings_t;

#endif // __XDEBUG_BASE_GLOBALS_H__
