/*
   +----------------------------------------------------------------------+
   | Xdebug                                                               |
   +----------------------------------------------------------------------+
   | Copyright (c) 2002-2026 Derick Rethans                               |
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

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "lib/php-header.h"
#include "main/php_version.h"
#include "lib/compat.h"

#if HAVE_XDEBUG

#ifndef PHP_WIN32
#include <sys/time.h>
#include <unistd.h>
#else
#include "win32/time.h"
#include <process.h>
#endif

#include "TSRM.h"
#include "SAPI.h"
#include "zend_extensions.h"
#include "main/php_ini.h"
#include "ext/standard/head.h"
#include "ext/standard/html.h"
#include "ext/standard/info.h"
#include "ext/standard/php_string.h"
#include "php_globals.h"
#include "main/php_output.h"
#include "ext/standard/php_var.h"

#include "php_xdebug.h"
#include "php_xdebug_arginfo.h"

#include "base/base.h"
#if HAVE_XDEBUG_CONTROL_SOCKET_SUPPORT
# include "base/ctrl_socket.h"
#endif
#include "debugger/com.h"
#include "debugger/frankenphp.h"
#include "lib/usefulstuff.h"
#include "lib/arg.h"
#include "lib/lib.h"
#include "lib/llist.h"
#include "lib/log.h"
#include "lib/mm.h"
#include "lib/compat_stubs.h"

static zend_result (*xdebug_orig_post_startup_cb)(void);
static zend_result xdebug_post_startup(void);

int xdebug_include_or_eval_handler(zend_execute_data *execute_data);

/* True globals */
int zend_xdebug_initialised = 0;
int xdebug_global_mode = 0;
/* Forward declaration for static build self-registration */
extern ZEND_DLEXPORT zend_extension zend_extension_entry;


zend_module_entry xdebug_module_entry = {
	STANDARD_MODULE_HEADER,
	"php_debugger",
	ext_functions,
	PHP_MINIT(xdebug),
	PHP_MSHUTDOWN(xdebug),
	PHP_RINIT(xdebug),
	PHP_RSHUTDOWN(xdebug),
	PHP_MINFO(xdebug),
	XDEBUG_VERSION,
	NO_MODULE_GLOBALS,
	ZEND_MODULE_POST_ZEND_DEACTIVATE_N(xdebug),
	STANDARD_MODULE_PROPERTIES_EX
};

ZEND_DECLARE_MODULE_GLOBALS(xdebug)

#if COMPILE_DL_PHP_DEBUGGER
ZEND_GET_MODULE(xdebug)
# ifdef ZTS
ZEND_TSRMLS_CACHE_DEFINE();
# endif
#endif

static PHP_INI_MH(OnUpdateStartWithRequest)
{
	if (!new_value) {
		return FAILURE;
	}

	if (!xdebug_lib_set_start_with_request(ZSTR_VAL(new_value))) {
		return FAILURE;
	}

	return SUCCESS;
}

static PHP_INI_MH(OnUpdateStartUponError)
{
	if (!new_value) {
		return FAILURE;
	}

	if (!xdebug_lib_set_start_upon_error(ZSTR_VAL(new_value))) {
		return FAILURE;
	}

	return SUCCESS;
}

/* Store the value as written. OnUpdateString() keeps a pointer into the
 * zend_string it is handed, so passing a temporary lower-case copy and
 * releasing that copy would leave the setting pointing at freed memory for
 * mixed-case values. The check is case-insensitive instead:
 * xdebug_opcache_policy_is_bypass() uses strcasecmp(). */
static PHP_INI_MH(OnUpdateOpcachePolicy)
{
	if (!new_value) {
		return FAILURE;
	}

	if (strcasecmp(ZSTR_VAL(new_value), "shared") != 0 &&
	    strcasecmp(ZSTR_VAL(new_value), "bypass") != 0) {
		zend_error(E_WARNING,
			"Invalid value '%s' for %s. Valid values are 'shared' and 'bypass'",
			ZSTR_VAL(new_value), ZSTR_VAL(entry->name));
		return FAILURE;
	}

	return OnUpdateString(entry, new_value, mh_arg1, mh_arg2, mh_arg3, stage);
}

#if HAVE_XDEBUG_CONTROL_SOCKET_SUPPORT
static PHP_INI_MH(OnUpdateCtrlSocket)
{
	if (!new_value) {
		return FAILURE;
	}

	if (!xdebug_lib_set_control_socket_granularity(ZSTR_VAL(new_value))) {
		return FAILURE;
	}

	return SUCCESS;
}
#endif

ZEND_INI_DISP(display_removed_setting)
{
	ZEND_PUTS("(setting removed in Xdebug 3)");
}

ZEND_INI_DISP(display_changed_setting)
{
	ZEND_PUTS("(setting renamed in Xdebug 3)");
}

#if HAVE_XDEBUG_CONTROL_SOCKET_SUPPORT
ZEND_INI_DISP(display_control_socket)
{
	switch (XINI_BASE(control_socket_granularity))
	{
		case XDEBUG_CONTROL_SOCKET_OFF:
			ZEND_PUTS("off");
			break;
		case XDEBUG_CONTROL_SOCKET_DEFAULT:
			php_printf("time: %ldms", XINI_BASE(control_socket_threshold_ms));
			break;
		case XDEBUG_CONTROL_SOCKET_TIME:
			php_printf("time: %ldms", XINI_BASE(control_socket_threshold_ms));
			break;
	}
}
#endif

static const char *xdebug_start_with_request_types[4] = { "", "yes", "no", "trigger" };

ZEND_INI_DISP(display_start_with_request)
{
	char *value;

	if (type == ZEND_INI_DISPLAY_ORIG && ini_entry->modified) {
		value = ZSTR_VAL(ini_entry->orig_value);
	} else if (ini_entry->value) {
		value = ZSTR_VAL(ini_entry->value);
	} else {
		value = NULL;
	}
	if (value) {
		ZEND_PUTS(xdebug_start_with_request_types[xdebug_lib_get_start_with_request()]);
	} else {
		ZEND_PUTS("?");
	}
}

static const char *xdebug_start_upon_error_types[4] = { "", "default", "yes", "no" };

ZEND_INI_DISP(display_start_upon_error)
{
	char *value;

	if (type == ZEND_INI_DISPLAY_ORIG && ini_entry->modified) {
		value = ZSTR_VAL(ini_entry->orig_value);
	} else if (ini_entry->value) {
		value = ZSTR_VAL(ini_entry->value);
	} else {
		value = NULL;
	}
	if (value) {
		ZEND_PUTS(xdebug_start_upon_error_types[xdebug_lib_get_start_upon_error()]);
	} else {
		ZEND_PUTS("?");
	}
}

/*
 * php_debugger.* INI alias wrappers.
 * Only apply when the user explicitly set the directive; skip defaults
 * to avoid overwriting xdebug.* values. On success, sync the canonical
 * xdebug.* entry so ini_get() reflects the effective value.
 */

static inline bool php_debugger_ini_is_explicitly_set(zend_ini_entry *entry)
{
	if (entry->modified) return true;
	/* During MINIT entry->modified is always 0; fall back to config scanner */
	return zend_get_configuration_directive(entry->name) != NULL;
}

static void php_debugger_sync_canonical(zend_ini_entry *alias_entry, zend_string *new_value)
{
	const char *alias_name = ZSTR_VAL(alias_entry->name);
	char canonical[128];
	zend_string *key;
	zend_ini_entry *canon;

	if (strncmp(alias_name, "php_debugger.", sizeof("php_debugger.") - 1) != 0) return;

	snprintf(canonical, sizeof(canonical), "xdebug.%s", alias_name + sizeof("php_debugger.") - 1);

	key = zend_string_init(canonical, strlen(canonical), 0);
	canon = zend_hash_find_ptr(EG(ini_directives), key);
	zend_string_release(key);
	if (!canon) return;

	if (canon->value) zend_string_release(canon->value);
	canon->value = zend_string_copy(new_value);
}
#define PHP_DEBUGGER_INI_WRAPPER(name, delegate) \
	static PHP_INI_MH(name) { \
		int rc; \
		if (!php_debugger_ini_is_explicitly_set(entry)) return SUCCESS; \
		rc = delegate(entry, new_value, mh_arg1, mh_arg2, mh_arg3, stage); \
		if (rc == SUCCESS) php_debugger_sync_canonical(entry, new_value); \
		return rc; \
	}

PHP_DEBUGGER_INI_WRAPPER(OnUpdatePhpDebuggerString,           OnUpdateString)
PHP_DEBUGGER_INI_WRAPPER(OnUpdatePhpDebuggerLong,             OnUpdateLong)
PHP_DEBUGGER_INI_WRAPPER(OnUpdatePhpDebuggerBool,             OnUpdateBool)
PHP_DEBUGGER_INI_WRAPPER(OnUpdatePhpDebuggerStartWithRequest, OnUpdateStartWithRequest)
PHP_DEBUGGER_INI_WRAPPER(OnUpdatePhpDebuggerStartUponError,   OnUpdateStartUponError)
PHP_DEBUGGER_INI_WRAPPER(OnUpdatePhpDebuggerOpcachePolicy,   OnUpdateOpcachePolicy)

#if HAVE_XDEBUG_CONTROL_SOCKET_SUPPORT
PHP_DEBUGGER_INI_WRAPPER(OnUpdatePhpDebuggerCtrlSocket,       OnUpdateCtrlSocket)
#endif

PHP_INI_BEGIN()
	/* Library settings */
	STD_PHP_INI_ENTRY("xdebug.mode",               "debug",                 PHP_INI_SYSTEM,                OnUpdateString, settings.library.requested_mode,   zend_xdebug_globals, xdebug_globals)
	PHP_INI_ENTRY_EX( "xdebug.start_with_request", "yes",                   PHP_INI_SYSTEM|PHP_INI_PERDIR, OnUpdateStartWithRequest, display_start_with_request)
	PHP_INI_ENTRY_EX( "xdebug.start_upon_error",   "default",               PHP_INI_SYSTEM|PHP_INI_PERDIR, OnUpdateStartUponError,   display_start_upon_error)
	STD_PHP_INI_ENTRY("xdebug.trigger_value",      "",                      PHP_INI_SYSTEM|PHP_INI_PERDIR, OnUpdateString, settings.library.trigger_value,    zend_xdebug_globals, xdebug_globals)
#if HAVE_XDEBUG_CONTROL_SOCKET_SUPPORT
	PHP_INI_ENTRY_EX("xdebug.control_socket",      "no",                    PHP_INI_ALL,                   OnUpdateCtrlSocket, display_control_socket)
#endif
	STD_PHP_INI_ENTRY("xdebug.path_mapping",       "0",                     PHP_INI_ALL,                   OnUpdateBool,   settings.library.path_mapping,     zend_xdebug_globals, xdebug_globals)

	STD_PHP_INI_BOOLEAN("xdebug.report_xdebug_module", "0",           PHP_INI_SYSTEM,                OnUpdateBool,   settings.library.report_xdebug_module, zend_xdebug_globals, xdebug_globals)

	STD_PHP_INI_ENTRY("xdebug.log",       "",           PHP_INI_ALL, OnUpdateString, settings.library.log,       zend_xdebug_globals, xdebug_globals)
	STD_PHP_INI_ENTRY("xdebug.log_level", XLOG_DEFAULT, PHP_INI_ALL, OnUpdateLong,   settings.library.log_level, zend_xdebug_globals, xdebug_globals)

	/* Variable display settings */
	STD_PHP_INI_ENTRY("xdebug.var_display_max_children", "128",     PHP_INI_ALL,    OnUpdateLong,   settings.library.display_max_children, zend_xdebug_globals, xdebug_globals)
	STD_PHP_INI_ENTRY("xdebug.var_display_max_data",     "512",     PHP_INI_ALL,    OnUpdateLong,   settings.library.display_max_data,     zend_xdebug_globals, xdebug_globals)
	STD_PHP_INI_ENTRY("xdebug.var_display_max_depth",    "3",       PHP_INI_ALL,    OnUpdateLong,   settings.library.display_max_depth,    zend_xdebug_globals, xdebug_globals)

	/* Base settings */
	STD_PHP_INI_ENTRY("xdebug.max_nesting_level", "512",                PHP_INI_ALL,    OnUpdateLong,   settings.base.max_nesting_level, zend_xdebug_globals, xdebug_globals)

	/* Xdebug Cloud */
	STD_PHP_INI_ENTRY("xdebug.cloud_id", "", PHP_INI_SYSTEM, OnUpdateString, settings.debugger.cloud_id, zend_xdebug_globals, xdebug_globals)

	/* Step debugger settings */
	STD_PHP_INI_ENTRY("xdebug.client_host",             "localhost",                        PHP_INI_ALL, OnUpdateString, settings.debugger.client_host,             zend_xdebug_globals, xdebug_globals)
	STD_PHP_INI_ENTRY("xdebug.client_port",             XDEBUG_CLIENT_PORT_S,               PHP_INI_ALL, OnUpdateLong,   settings.debugger.client_port,             zend_xdebug_globals, xdebug_globals)
	STD_PHP_INI_BOOLEAN("xdebug.discover_client_host",  "0",                                PHP_INI_ALL, OnUpdateBool,   settings.debugger.discover_client_host,    zend_xdebug_globals, xdebug_globals)
	STD_PHP_INI_ENTRY("xdebug.client_discovery_header", "HTTP_X_FORWARDED_FOR,REMOTE_ADDR", PHP_INI_ALL, OnUpdateString, settings.debugger.client_discovery_header, zend_xdebug_globals, xdebug_globals)
	STD_PHP_INI_ENTRY("xdebug.idekey",                  "",                                 PHP_INI_ALL, OnUpdateString, settings.debugger.ide_key_setting,         zend_xdebug_globals, xdebug_globals)
	STD_PHP_INI_ENTRY("xdebug.connect_timeout_ms",      "200",                              PHP_INI_ALL, OnUpdateLong,   settings.debugger.connect_timeout_ms,      zend_xdebug_globals, xdebug_globals)
	STD_PHP_INI_BOOLEAN("xdebug.on_demand_debugging_enabled", "0",                                PHP_INI_SYSTEM, OnUpdateBool,settings.debugger.on_demand_debugging_enabled,   zend_xdebug_globals, xdebug_globals)
	STD_PHP_INI_ENTRY("xdebug.opcache_policy",          "bypass",                           PHP_INI_SYSTEM, OnUpdateOpcachePolicy, settings.debugger.opcache_policy,          zend_xdebug_globals, xdebug_globals)

PHP_INI_END()

/* php_debugger.* INI aliases — same storage as xdebug.* */
static const zend_ini_entry_def php_debugger_ini_entries[] = {
	/* Library settings */
	STD_PHP_INI_ENTRY("php_debugger.mode",               "debug",                 PHP_INI_SYSTEM,                OnUpdatePhpDebuggerString, settings.library.requested_mode,   zend_xdebug_globals, xdebug_globals)
	PHP_INI_ENTRY_EX( "php_debugger.start_with_request", "yes",                   PHP_INI_SYSTEM|PHP_INI_PERDIR, OnUpdatePhpDebuggerStartWithRequest, display_start_with_request)
	PHP_INI_ENTRY_EX( "php_debugger.start_upon_error",   "default",               PHP_INI_SYSTEM|PHP_INI_PERDIR, OnUpdatePhpDebuggerStartUponError,   display_start_upon_error)
	STD_PHP_INI_ENTRY("php_debugger.trigger_value",      "",                      PHP_INI_SYSTEM|PHP_INI_PERDIR, OnUpdatePhpDebuggerString, settings.library.trigger_value,    zend_xdebug_globals, xdebug_globals)
#if HAVE_XDEBUG_CONTROL_SOCKET_SUPPORT
	PHP_INI_ENTRY_EX("php_debugger.control_socket",      "no",                    PHP_INI_ALL,                   OnUpdatePhpDebuggerCtrlSocket, display_control_socket)
#endif
	STD_PHP_INI_ENTRY("php_debugger.path_mapping",       "0",                     PHP_INI_ALL,                   OnUpdatePhpDebuggerBool,   settings.library.path_mapping,     zend_xdebug_globals, xdebug_globals)

	STD_PHP_INI_BOOLEAN("php_debugger.report_xdebug_module", "0",           PHP_INI_SYSTEM,                OnUpdatePhpDebuggerBool,   settings.library.report_xdebug_module, zend_xdebug_globals, xdebug_globals)

	STD_PHP_INI_ENTRY("php_debugger.log",       "",           PHP_INI_ALL, OnUpdatePhpDebuggerString, settings.library.log,       zend_xdebug_globals, xdebug_globals)
	STD_PHP_INI_ENTRY("php_debugger.log_level", XLOG_DEFAULT, PHP_INI_ALL, OnUpdatePhpDebuggerLong,   settings.library.log_level, zend_xdebug_globals, xdebug_globals)
	/* Variable display settings */
	STD_PHP_INI_ENTRY("php_debugger.var_display_max_children", "128",     PHP_INI_ALL,    OnUpdatePhpDebuggerLong,   settings.library.display_max_children, zend_xdebug_globals, xdebug_globals)
	STD_PHP_INI_ENTRY("php_debugger.var_display_max_data",     "512",     PHP_INI_ALL,    OnUpdatePhpDebuggerLong,   settings.library.display_max_data,     zend_xdebug_globals, xdebug_globals)
	STD_PHP_INI_ENTRY("php_debugger.var_display_max_depth",    "3",       PHP_INI_ALL,    OnUpdatePhpDebuggerLong,   settings.library.display_max_depth,    zend_xdebug_globals, xdebug_globals)
	/* Base settings */
	STD_PHP_INI_ENTRY("php_debugger.max_nesting_level", "512",                PHP_INI_ALL,    OnUpdatePhpDebuggerLong,   settings.base.max_nesting_level, zend_xdebug_globals, xdebug_globals)
	/* Cloud */
	STD_PHP_INI_ENTRY("php_debugger.cloud_id", "", PHP_INI_SYSTEM, OnUpdatePhpDebuggerString, settings.debugger.cloud_id, zend_xdebug_globals, xdebug_globals)
	/* Step debugger settings */
	STD_PHP_INI_ENTRY("php_debugger.client_host",             "localhost",                        PHP_INI_ALL, OnUpdatePhpDebuggerString, settings.debugger.client_host,             zend_xdebug_globals, xdebug_globals)
	STD_PHP_INI_ENTRY("php_debugger.client_port",             XDEBUG_CLIENT_PORT_S,               PHP_INI_ALL, OnUpdatePhpDebuggerLong,   settings.debugger.client_port,             zend_xdebug_globals, xdebug_globals)
	STD_PHP_INI_BOOLEAN("php_debugger.discover_client_host",  "0",                                PHP_INI_ALL, OnUpdatePhpDebuggerBool,   settings.debugger.discover_client_host,    zend_xdebug_globals, xdebug_globals)
	STD_PHP_INI_ENTRY("php_debugger.client_discovery_header", "HTTP_X_FORWARDED_FOR,REMOTE_ADDR", PHP_INI_ALL, OnUpdatePhpDebuggerString, settings.debugger.client_discovery_header, zend_xdebug_globals, xdebug_globals)
	STD_PHP_INI_ENTRY("php_debugger.idekey",                  "",                                 PHP_INI_ALL, OnUpdatePhpDebuggerString, settings.debugger.ide_key_setting,         zend_xdebug_globals, xdebug_globals)
	STD_PHP_INI_ENTRY("php_debugger.connect_timeout_ms",      "200",                              PHP_INI_ALL, OnUpdatePhpDebuggerLong,   settings.debugger.connect_timeout_ms,      zend_xdebug_globals, xdebug_globals)
	STD_PHP_INI_BOOLEAN("php_debugger.on_demand_debugging_enabled", "0",                                PHP_INI_SYSTEM, OnUpdatePhpDebuggerBool,settings.debugger.on_demand_debugging_enabled,   zend_xdebug_globals, xdebug_globals)
	STD_PHP_INI_ENTRY("php_debugger.opcache_policy",          "bypass",                           PHP_INI_SYSTEM, OnUpdatePhpDebuggerOpcachePolicy, settings.debugger.opcache_policy,          zend_xdebug_globals, xdebug_globals)
	{0}
};


static void xdebug_init_base_globals(xdebug_base_globals_t *xg)
{
	xg->stack                = NULL;
	xg->in_debug_info        = 0;
	xg->in_execution         = 0;
	xg->in_var_serialisation = 0;
	xg->error_reporting_override   = 0;
	xg->error_reporting_overridden = 0;
	xg->statement_handler_enabled  = false;
	xg->early_connection = false;
	xg->opcache_disabled_for_request = false;

	xg->php_version_compile_time = PHP_VERSION;
	xg->php_version_run_time     = zend_get_module_version("standard");

	xdebug_nanotime_init(xg);
}

static void php_xdebug_init_globals(zend_xdebug_globals *xg)
{
	memset(&xg->globals, 0, sizeof(xg->globals));

	xdebug_init_library_globals(&xg->globals.library);
	xdebug_init_base_globals(&xg->globals.base);

	xdebug_init_debugger_globals(&xg->globals.debugger);
}

static void php_xdebug_shutdown_globals(zend_xdebug_globals *xg)
{
}

static void xdebug_env_config(void)
{
	char       *config = getenv("XDEBUG_CONFIG");
	xdebug_arg *parts;
	int			i;
	/*
		XDEBUG_CONFIG / PHP_DEBUGGER_CONFIG format:
		XDEBUG_CONFIG=var=val var=val
	*/
	if (!config) {
		config = getenv("PHP_DEBUGGER_CONFIG");
	}
	if (!config) {
		return;
	}

	parts = xdebug_arg_ctor();
	xdebug_explode(" ", config, parts, -1);

	for (i = 0; i < parts->c; ++i) {
		const char *name = NULL;
		char *envvar = parts->args[i];
		char *envval = NULL;
		char *eq = strchr(envvar, '=');
		if (!eq || !*eq) {
			continue;
		}
		*eq = 0;
		envval = eq + 1;
		if (!*envval) {
			continue;
		}

		if (strcasecmp(envvar, "discover_client_host") == 0) {
			name = "xdebug.discover_client_host";
		} else
		if (strcasecmp(envvar, "on_demand_debugging_enabled") == 0) {
			name = "xdebug.on_demand_debugging_enabled";
		} else
		if (strcasecmp(envvar, "client_port") == 0) {
			name = "xdebug.client_port";
		} else
		if (strcasecmp(envvar, "client_host") == 0) {
			name = "xdebug.client_host";
		} else
		if (strcasecmp(envvar, "cloud_id") == 0) {
			name = "xdebug.cloud_id";
		} else
		if (strcasecmp(envvar, "idekey") == 0) {
			name = "xdebug.idekey";
		} else
		if (strcasecmp(envvar, "log") == 0) {
			name = "xdebug.log";
		} else
		if (strcasecmp(envvar, "log_level") == 0) {
			name = "xdebug.log_level";
		}

		if (name) {
			zend_string *ini_name = zend_string_init(name, strlen(name), 0);
			zend_string *ini_val = zend_string_init(envval, strlen(envval), 0);
			zend_alter_ini_entry(ini_name, ini_val, PHP_INI_SYSTEM, PHP_INI_STAGE_ACTIVATE);
			zend_string_release(ini_val);
			zend_string_release(ini_name);
		}
	}

	xdebug_arg_dtor(parts);
}

PHP_MINIT_FUNCTION(xdebug)
{
	zend_string *alias_name;

#ifndef COMPILE_DL_PHP_DEBUGGER
	/* Static build: register ourselves as a Zend extension from MINIT.
	 * In shared builds, this is handled by the zend_extension= INI directive
	 * and xdebug_zend_startup runs during zend_startup_extensions.
	 * In static builds, the PHP module is auto-registered but the Zend extension
	 * is not, and zend_startup_extensions has already run by the time MINIT fires.
	 * So we register the Zend extension and manually perform its startup steps. */
	{
		zend_extension *existing = zend_get_extension(XDEBUG_NAME);
		if (!existing) {
			zend_register_extension(&zend_extension_entry, NULL);
			/* Replicate xdebug_zend_startup() logic, minus zend_startup_module()
			 * which would double-register the already-active PHP module. */
			xdebug_library_zend_startup();
			xdebug_debugger_zend_startup();
			zend_xdebug_initialised = 1;
			xdebug_orig_post_startup_cb = zend_post_startup_cb;
			zend_post_startup_cb = xdebug_post_startup;
		}
	}
#endif
	ZEND_INIT_MODULE_GLOBALS(xdebug, php_xdebug_init_globals, php_xdebug_shutdown_globals);
	REGISTER_INI_ENTRIES();

	xdebug_compat_register_constants(INIT_FUNC_ARGS_PASSTHRU);

	/* Register php_debugger.* INI aliases pointing to the same storage as xdebug.* */
	zend_register_ini_entries(php_debugger_ini_entries, module_number);

	/* Optionally register "xdebug" as a module alias, so that
	 * extension_loaded('xdebug') reports true. This is off by default: tools such
	 * as Composer and PHPUnit detect the module and then try to restart PHP
	 * without it, which fails because there is no "xdebug" zend_extension to
	 * remove. The alias has the version of a compatible Xdebug release, because
	 * version checks would take our own version for Xdebug 2. Uses a separate
	 * dummy module entry to avoid double-free in module_registry cleanup. */
	if (XG(settings.library.report_xdebug_module)) {
		static zend_module_entry xdebug_compat_module_entry = {0};
		xdebug_compat_module_entry.name = "xdebug";
		xdebug_compat_module_entry.version = XDEBUG_COMPAT_VERSION;
		xdebug_compat_module_entry.type = MODULE_PERSISTENT;
		xdebug_compat_module_entry.module_number = module_number;
		xdebug_compat_module_entry.zend_api = ZEND_MODULE_API_NO;
		alias_name = zend_string_init_interned("xdebug", sizeof("xdebug") - 1, 1);
		zend_hash_add_ptr(&module_registry, alias_name, &xdebug_compat_module_entry);
		zend_string_release(alias_name);
	}

	/* Locking in mode as it currently is */
	if (!xdebug_lib_set_mode(XG(settings.library.requested_mode))) {
		xdebug_lib_set_mode("debug");
	}

	if (XDEBUG_MODE_IS_OFF()) {
		return SUCCESS;
	}

	xdebug_library_minit();
	xdebug_base_minit(INIT_FUNC_ARGS_PASSTHRU);

	xdebug_debugger_minit();

	/* Overload the "include_or_eval" opcode if the mode is 'debug' or 'trace' */
	xdebug_register_with_opcode_multi_handler(ZEND_INCLUDE_OR_EVAL, xdebug_include_or_eval_handler);

	/* Coverage must be last, as it has a catch all override for opcodes */

	if (zend_xdebug_initialised == 0) {
		zend_error(E_WARNING, "PHP Debugger MUST be loaded as a Zend extension");
	}

	return SUCCESS;
}

PHP_MSHUTDOWN_FUNCTION(xdebug)
{
	if (XDEBUG_MODE_IS_OFF()) {
#ifdef ZTS
		ts_free_id(xdebug_globals_id);
#endif
		return SUCCESS;
	}

	if (XDEBUG_MODE_IS(XDEBUG_MODE_STEP_DEBUG)) {
		xdebug_frankenphp_mshutdown();
	}

	xdebug_library_mshutdown();

#ifdef ZTS
	ts_free_id(xdebug_globals_id);
#else
	php_xdebug_shutdown_globals(&xdebug_globals);
#endif

	return SUCCESS;
}

static void xdebug_init_auto_globals(void)
{
	zend_is_auto_global_str((char*) ZEND_STRL("_ENV"));
	zend_is_auto_global_str((char*) ZEND_STRL("_GET"));
	zend_is_auto_global_str((char*) ZEND_STRL("_POST"));
	zend_is_auto_global_str((char*) ZEND_STRL("_COOKIE"));
	zend_is_auto_global_str((char*) ZEND_STRL("_REQUEST"));
	zend_is_auto_global_str((char*) ZEND_STRL("_FILES"));
	zend_is_auto_global_str((char*) ZEND_STRL("_SERVER"));
	zend_is_auto_global_str((char*) ZEND_STRL("_SESSION"));
}

PHP_RINIT_FUNCTION(xdebug)
{
	char *found_trigger_value = NULL;
	int debug_requested;
	int connected;
	bool opcache_bypass;

#if defined(ZTS) && defined(COMPILE_DL_PHP_DEBUGGER)
	ZEND_TSRMLS_CACHE_UPDATE();
#endif

	if (XDEBUG_MODE_IS_OFF()) {
		return SUCCESS;
	}

	/* Get xdebug ini entries from the environment also,
	   this can override the idekey if one is set */
	xdebug_env_config();

	xdebug_library_rinit();

	xdebug_debugger_rinit();

	if (xdebug_debugger_bailout_if_no_exec_requested()) {
		zend_bailout();
	}

	xdebug_init_auto_globals();

	xdebug_base_rinit();

	opcache_bypass = !xdebug_opcache_shared_is_effective();

	if (!opcache_bypass && XDEBUG_MODE_IS(XDEBUG_MODE_STEP_DEBUG)) {
		/* Keep one compiled copy with debugging support in OPcache. Every
		 * request in step-debug mode compiles with the same flag, so all
		 * requests in this mode share the same debug-enabled copy. */
		CG(compiler_options) = CG(compiler_options) | ZEND_COMPILE_EXTENDED_STMT;
		xdebug_disable_opcache_optimizer();
	}

	/* Check early if debugging could be requested this request.
	 * Determines whether to enable the observer and attempt early connection.
	 *
	 * Three checks (all must pass start_with_request=no and XDEBUG_IGNORE guards):
	 * 1. xdebug_handle_start_session() - legacy XDEBUG_SESSION_START or XDEBUG_CONFIG
	 * 2. xdebug_lib_start_with_request() - start_with_request=yes
	 * 3. xdebug_lib_start_with_trigger() - start_with_request=trigger and trigger present
	 *
	 * If none match, observer stays disabled for near-zero overhead.
	 * Note: xdebug_break() can initiate connections later without any of these triggers,
	 * but it handles re-enabling the observer itself. */
	debug_requested = !xdebug_lib_never_start_with_request() && !xdebug_should_ignore() && (
		xdebug_handle_start_session() ||
		xdebug_lib_start_with_request() ||
		xdebug_lib_start_with_trigger(&found_trigger_value)
	);

	connected = false;
	/* Only an attempt made for this request counts: a flag left over from an
	 * earlier request in the same worker must not stand in for one. */
	XG_BASE(early_connection) = 0;
	if (debug_requested) {
		if (found_trigger_value) {
			xdebug_update_ide_key(found_trigger_value);
			xdfree(found_trigger_value);
		}

		/* Debug session requested: check if a client is actually listening
		 * before enabling expensive EXT_STMT opcodes. This avoids ~2x
		 * overhead when triggers are present but no IDE is connected. */
		if (xdebug_early_connect_to_client()) {
			connected = true;
		}
	}
	if (!connected) {
		bool control_socket_active = false;

#if HAVE_XDEBUG_CONTROL_SOCKET_SUPPORT
		/* The control socket is only ever read from instrumented code: the
		 * statement handler, and the observer's
		 * xdebug_execute_user_code_begin(). It therefore needs the same
		 * instrumentation that debugging does. Without this the socket would
		 * be created and bound but never answered, which leaves 'pause' — the
		 * one command whose job is to attach an IDE to a process that is not
		 * being debugged — permanently unreachable. */
		control_socket_active = xdebug_control_socket_is_active();
#endif

		if (!XINI_DBG(on_demand_debugging_enabled) && !control_socket_active) {
			/* No session starts at the first statement, so nothing in this
			 * request will use the failed early result, which has been
			 * logged already. Clear it, so that a FrankenPHP worker, which
			 * does not run RINIT again for each request, makes a fresh
			 * attempt for its requests instead of reusing this one. */
			XG_BASE(early_connection) = 0;
			XG_BASE(observer_active) = false;
			if (!opcache_bypass) {
				/* The compiled code stays in the shared cache, but this
				 * request has no session, so it does not need the statement
				 * handler. EG(no_extensions) is set for the whole engine, so
				 * it also turns off the statement and function-call hooks of
				 * any other Zend extension loaded alongside this one for the
				 * rest of the request. That is rare and accepted here. The
				 * flag is cleared again when a session starts. */
				EG(no_extensions) = 1;
			}
			return SUCCESS;
		}

		if (opcache_bypass) {
			/* With no client connected, bypassing OPcache affects every
			 * request in this process, not just debugged ones. Log it so a
			 * busy server's slowdown is easy to trace. */
			if (XINI_DBG(on_demand_debugging_enabled)) {
				xdebug_log_ex(
					XLOG_CHAN_CONFIG, XLOG_INFO, "OPCACHE-OD",
					"OPcache is bypassed for every request because xdebug.on_demand_debugging_enabled=1 needs each request compiled with debugging instrumentation. Set it to 0 to keep OPcache active when no debugging client is connected. Set xdebug.opcache_policy=shared to let OPcache keep a copy compiled with debugging support and reuse it for later requests."
				);
			} else {
				xdebug_log_ex(
					XLOG_CHAN_CONFIG, XLOG_INFO, "OPCACHE-CS",
					"OPcache is bypassed for every request because the control socket is polled from the statement handler, which needs each request compiled with debugging instrumentation. Set xdebug.control_socket=no to keep OPcache active when no debugging client is connected. Set xdebug.opcache_policy=shared to let OPcache keep a copy compiled with debugging support and reuse it for later requests."
				);
			}
		} else {
			/* Shared mode keeps OPcache enabled but leaves the statement
			 * handler installed for every request. That is what makes
			 * on-demand debugging and the control socket expensive. */
			if (XINI_DBG(on_demand_debugging_enabled)) {
				xdebug_log_ex(
					XLOG_CHAN_CONFIG, XLOG_INFO, "OPCACHE-OD",
					"Every request is compiled with debugging instrumentation because xdebug.on_demand_debugging_enabled=1 needs the statement handler. OPcache stays enabled and reuses one copy compiled with debugging support; set it to 0 so requests without a debugger keep the normal OPcache speed."
				);
			} else {
				xdebug_log_ex(
					XLOG_CHAN_CONFIG, XLOG_INFO, "OPCACHE-CS",
					"Every request is compiled with debugging instrumentation because the control socket is polled from the statement handler. OPcache stays enabled and reuses one copy compiled with debugging support; set xdebug.control_socket=no so requests without a debugger keep the normal OPcache speed."
				);
			}
		}
		XG_BASE(statement_handler_enabled) = false;
	}
	xdebug_base_rinit_if_enabled();

	return SUCCESS;
}

ZEND_MODULE_POST_ZEND_DEACTIVATE_D(xdebug)
{
	if (XDEBUG_MODE_IS_OFF()) {
		return SUCCESS;
	}

	xdebug_debugger_post_deactivate();

	xdebug_base_post_deactivate();
	xdebug_library_post_deactivate();

	return SUCCESS;
}

PHP_RSHUTDOWN_FUNCTION(xdebug)
{
	if (XDEBUG_MODE_IS_OFF()) {
		return SUCCESS;
	}

	xdebug_base_rshutdown();

	return SUCCESS;
}

PHP_MINFO_FUNCTION(xdebug)
{
	xdebug_print_info();

	if (zend_xdebug_initialised == 0) {
		php_info_print_table_start();
		php_info_print_table_header(1, "XDEBUG NOT LOADED AS ZEND EXTENSION");
		php_info_print_table_end();
	}

	xdebug_debugger_minfo();

	DISPLAY_INI_ENTRIES();
}

ZEND_DLEXPORT void xdebug_statement_call(zend_execute_data *frame)
{
	zend_op_array *op_array;
	int            lineno;

#if HAVE_XDEBUG_CONTROL_SOCKET_SUPPORT
	if (!XG_BASE(statement_handler_enabled) && XINI_BASE(control_socket_granularity) == XDEBUG_CONTROL_SOCKET_OFF) {
		return;
	}
#else
	if (!XG_BASE(statement_handler_enabled)) {
		return;
	}
#endif

	if (XDEBUG_MODE_IS_OFF()) {
		return;
	}

	if (!EG(current_execute_data)) {
		return;
	}

#if HAVE_XDEBUG_CONTROL_SOCKET_SUPPORT
	xdebug_control_socket_dispatch();

	if (!XG_BASE(statement_handler_enabled)) {
		return;
	}
#endif

	op_array = &frame->func->op_array;
	lineno = EG(current_execute_data)->opline->lineno;

	xdebug_debugger_statement_call(op_array->filename, lineno);
}

ZEND_DLEXPORT int xdebug_zend_startup(zend_extension *extension)
{

#ifndef COMPILE_DL_PHP_DEBUGGER
	/* Static build: module already registered and initialized via static ext table + MINIT.
	 * xdebug_zend_startup is called again by zend_startup_extensions(), but all
	 * work was already done in MINIT. Skip to avoid double module registration. */
	return SUCCESS;
#endif
	xdebug_library_zend_startup();
	xdebug_debugger_zend_startup();

	zend_xdebug_initialised = 1;

	xdebug_orig_post_startup_cb = zend_post_startup_cb;
	zend_post_startup_cb = xdebug_post_startup;

	return zend_startup_module(&xdebug_module_entry);
}

static zend_result xdebug_post_startup(void)
{
	if (xdebug_orig_post_startup_cb) {
		int (*cb)(void) = xdebug_orig_post_startup_cb;

		xdebug_orig_post_startup_cb = NULL;
		if (cb() != SUCCESS) {
			return FAILURE;
		}
	}

	xdebug_base_post_startup();

	return SUCCESS;
}

ZEND_DLEXPORT void xdebug_zend_shutdown(zend_extension *extension)
{
	xdebug_debugger_zend_shutdown();

	xdebug_library_zend_shutdown();
}

#ifndef ZEND_EXT_API
#define ZEND_EXT_API    ZEND_DLEXPORT
#endif

ZEND_EXT_API zend_extension_version_info extension_version_info = { ZEND_EXTENSION_API_NO, (char*) ZEND_EXTENSION_BUILD_ID };

ZEND_DLEXPORT zend_extension zend_extension_entry = {
	(char*) XDEBUG_NAME,
	(char*) XDEBUG_VERSION,
	(char*) XDEBUG_AUTHOR,
	(char*) XDEBUG_URL_FAQ,
	(char*) XDEBUG_COPYRIGHT_SHORT,
	xdebug_zend_startup,
	xdebug_zend_shutdown,
	NULL,           /* activate_func_t */
	NULL,           /* deactivate_func_t */
	NULL,           /* message_handler_func_t */
	NULL,           /* op_array_handler_func_t */
	xdebug_statement_call, /* statement_handler_func_t */
	NULL,           /* fcall_begin_handler_func_t */
	NULL,           /* fcall_end_handler_func_t */
	NULL,           /* op_array_ctor_func_t */
	NULL,           /* op_array_dtor_func_t */
	STANDARD_ZEND_EXTENSION_PROPERTIES
};

#endif
