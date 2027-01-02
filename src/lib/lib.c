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

#include "php_xdebug.h"

#include "headers.h"

#include "lib_private.h"
#include "arg.h"
#include "log.h"
#include "maps/maps.h"
#include "trim.h"

extern ZEND_DECLARE_MODULE_GLOBALS(xdebug);

void xdebug_init_library_globals(xdebug_library_globals_t *xg)
{
	xg->headers               = NULL;
	xg->mode_from_environment = 0;
	xg->mode_environment_name = NULL;

	xg->log_file             = 0;

	xg->active_execute_data  = NULL;
	xg->opcode_handlers_set = xdebug_set_create(256);
	memset(xg->original_opcode_handlers, 0, sizeof(xg->original_opcode_handlers));
	memset(xg->opcode_multi_handlers, 0, sizeof(xg->opcode_multi_handlers));

	XINI_LIB(log_level)  = 0;
	xg->diagnosis_buffer = NULL;
}

void xdebug_library_zend_startup(void)
{
	xdebug_lib_zend_startup_overload_sapi_headers();
}

void xdebug_library_zend_shutdown(void)
{
	xdebug_lib_zend_shutdown_restore_sapi_headers();
}

void xdebug_library_minit(void)
{
	/* ZEND_ASSIGN* handlers removed: were only needed for tracing/coverage (stripped in Phase 1) */
	xdebug_set_opcode_multi_handler(ZEND_INCLUDE_OR_EVAL);
}

static void xdebug_multi_opcode_handler_dtor(xdebug_multi_opcode_handler_t *ptr)
{
	if (ptr->next) {
		xdebug_multi_opcode_handler_dtor(ptr->next);
	}
	xdfree(ptr);
}

void xdebug_library_mshutdown(void)
{
	int i;

	/* Restore all opcode handlers that we have set */
	for (i = 0; i < 256; i++) {
		if (XG_LIB(opcode_multi_handlers)[i] != NULL) {
			xdebug_multi_opcode_handler_dtor(XG_LIB(opcode_multi_handlers)[i]);
		}
		xdebug_unset_opcode_handler(i);
	}

	xdebug_set_free(XG_LIB(opcode_handlers_set));
}

void xdebug_library_rinit(void)
{
	XG_LIB(diagnosis_buffer) = xdebug_str_new();
	xdebug_open_log();

	XG_LIB(headers) = xdebug_llist_alloc(xdebug_llist_string_dtor);

	XG_LIB(dumped) = 0;
	XG_LIB(do_collect_errors) = 0;

	XG_LIB(trait_location_map) = xdebug_hash_alloc(256, (xdebug_hash_dtor_t) zend_string_release);

	XG_LIB(path_mapping_information) = NULL;
	if (XINI_LIB(path_mapping)) {
		XG_LIB(path_mapping_information) = xdebug_path_maps_ctor();
		if (SG(request_info).path_translated) {
			xdebug_path_maps_scan(SG(request_info).path_translated);
		} else {
			char path[MAXPATHLEN];
			char *ret = NULL;

#ifdef HAVE_GETCWD
			ret = VCWD_GETCWD(path, MAXPATHLEN);
#elif defined(HAVE_GETWD)
			ret = VCWD_GETWD(path);
#endif

			if (ret) {
				xdebug_log_ex(XLOG_CHAN_PATHMAP, XLOG_DEBUG, "NO-PATH-TRANSLATED", "The SAPI request info 'path_translated' is empty, falling back to current working directory (%s)", path);
				xdebug_path_maps_scan(path);
			}
		}
	}
}

void xdebug_library_post_deactivate(void)
{
	/* Clean up collected headers */
	xdebug_llist_destroy(XG_LIB(headers), NULL);
	XG_LIB(headers) = NULL;

	xdebug_hash_destroy(XG_LIB(trait_location_map));

	xdebug_close_log();
	xdebug_str_free(XG_LIB(diagnosis_buffer));
	XG_LIB(diagnosis_buffer) = NULL;

	if (XG_LIB(path_mapping_information)) {
		xdebug_path_maps_dtor(XG_LIB(path_mapping_information));
	}
}

/* Keeps opcache from optimising away or moving the statements that
 * breakpoints are set on. Only needed where instrumented code is compiled
 * while opcache stays enabled — that is the FrankenPHP worker SAPI, which
 * forces EXT_STMT for the whole process instead of per request. Everywhere
 * else xdebug_disable_opcache_for_request() below switches the accelerator
 * off entirely, which stops the optimizer too. */
void xdebug_disable_opcache_optimizer(void)
{
	zend_string *key = zend_string_init(ZEND_STRL("opcache.optimization_level"), 1);
	zend_string *value = zend_string_init(ZEND_STRL("0"), 1);

	/* ZEND_INI_SYSTEM is the part that matters: the directive is
	 * PHP_INI_SYSTEM, and zend_alter_ini_entry() refuses a change whose
	 * modify type the directive does not allow. The stage is only handed to
	 * the directive's handler, OnUpdateLong, which ignores it — so RUNTIME,
	 * which is what we actually are, works as well as STARTUP would. */
	zend_alter_ini_entry(key, value, ZEND_INI_SYSTEM, ZEND_INI_STAGE_RUNTIME);

	zend_string_release(key);
	zend_string_release(value);
}

bool xdebug_opcache_policy_is_bypass(void)
{
	return XINI_DBG(opcache_policy) && strcasecmp(XINI_DBG(opcache_policy), "bypass") == 0;
}

/* Instrumentation is decided per request, but opcache is shared across
 * requests: reusing an op_array cached by a non-instrumented request means
 * breakpoints silently don't bind and stepping skips those functions, while
 * storing an instrumented op_array makes every later request pay the
 * EXT_STMT overhead. So instrumented requests must not read from or write
 * to opcache at all. opcache.enable's handler turns the accelerator off
 * immediately (including the file cache) when set to 0 at runtime, and the
 * INI system restores the value at request shutdown.
 *
 * This also covers the optimizer, which only ever runs while opcache caches a
 * script: with the accelerator off, no optimization pass can shift or remove
 * the statements breakpoints are set on. */
bool xdebug_disable_opcache_for_request(void)
{
	zend_string *key = zend_string_init(ZEND_STRL("opcache.enable"), 1);
	zend_string *value = zend_string_init(ZEND_STRL("0"), 1);
	bool         disabled;

	/* ZEND_INI_SYSTEM, not ZEND_INI_USER: php_admin_value[opcache.enable] in an
	 * FPM pool narrows the directive to system-modifiable, which would make a
	 * user-level change fail for the whole worker. Failure here means opcache
	 * isn't loaded, which needs no handling — there is nothing to bypass. */
	disabled = (zend_alter_ini_entry(key, value, ZEND_INI_SYSTEM, ZEND_INI_STAGE_RUNTIME) == SUCCESS);

	zend_string_release(key);
	zend_string_release(value);

	return disabled;
}

static bool xdebug_ini_entry_is_true(const char *name, size_t name_len)
{
	zend_string *key = zend_string_init(name, name_len, 1);
	zend_ini_entry *entry = zend_hash_find_ptr(EG(ini_directives), key);
	bool enabled;

	zend_string_release(key);

	if (!entry || !entry->value) {
		return false;
	}

	enabled = zend_ini_parse_bool(entry->value);

	return enabled;
}

/* Whether OPcache will actually cache scripts for this request. This
 * matches OPcache's own startup check: opcache.enable must be on, and the
 * cli and phpdbg SAPIs (OPcache's accel_sapi_is_cli() set, which does not
 * include cli-server) also require opcache.enable_cli. If OPcache is not
 * loaded at all, neither directive exists and this returns false. */
bool xdebug_opcache_is_enabled_for_request(void)
{
	if (!xdebug_ini_entry_is_true(ZEND_STRL("opcache.enable"))) {
		return false;
	}

	if (strcmp(sapi_module.name, "cli") == 0 ||
	    strcmp(sapi_module.name, "phpdbg") == 0) {
		if (!xdebug_ini_entry_is_true(ZEND_STRL("opcache.enable_cli"))) {
			return false;
		}
	}

	return true;
}

/* The shared policy only applies when OPcache is enabled for the request.
 * Without a shared cache there is nothing to reuse, so the request falls
 * back to bypass: it recompiles the files for this request instead of
 * adding EXT_STMT opcodes and losing the optimizer for nothing. */
bool xdebug_opcache_shared_is_effective(void)
{
	return !xdebug_opcache_policy_is_bypass() && xdebug_opcache_is_enabled_for_request();
}

#define XDEBUG_MODE_ITEM_INVALID     0
#define XDEBUG_MODE_ITEM_SUPPORTED   1
#define XDEBUG_MODE_ITEM_REMOVED     2

/* Whether the 'len' bytes at 'mode' are exactly 'name'. strncmp() alone would
 * also match any prefix of 'name', so that 'd' or 't' would be accepted. */
static bool xdebug_lib_mode_item_is(const char *mode, size_t len, const char *name)
{
	return len == strlen(name) && strncmp(mode, name, len) == 0;
}

static int xdebug_lib_set_mode_item(const char *mode, size_t len, bool *seen_off)
{
	/* An empty item, from an empty setting or a stray comma, is accepted and
	 * enables nothing */
	if (len == 0) {
		return XDEBUG_MODE_ITEM_SUPPORTED;
	}

	if (xdebug_lib_mode_item_is(mode, len, "off")) {
		xdebug_global_mode |= XDEBUG_MODE_OFF;
		*seen_off = true;
		return XDEBUG_MODE_ITEM_SUPPORTED;
	}
	if (xdebug_lib_mode_item_is(mode, len, "debug")) {
		xdebug_global_mode |= XDEBUG_MODE_STEP_DEBUG;
		return XDEBUG_MODE_ITEM_SUPPORTED;
	}

	/* Modes that Xdebug has but this fork removed. They are accepted and
	 * ignored, so that a value such as 'debug,develop' (which VS Code's PHP
	 * Debug sets in XDEBUG_MODE) still enables step debugging instead of being
	 * rejected as a whole. */
	if (
		xdebug_lib_mode_item_is(mode, len, "develop") ||
		xdebug_lib_mode_item_is(mode, len, "coverage") ||
		xdebug_lib_mode_item_is(mode, len, "gcstats") ||
		xdebug_lib_mode_item_is(mode, len, "profile") ||
		xdebug_lib_mode_item_is(mode, len, "trace")
	) {
		return XDEBUG_MODE_ITEM_REMOVED;
	}

	return XDEBUG_MODE_ITEM_INVALID;
}

/* Parses 'mode' into xdebug_global_mode. Returns whether every item is valid.
 * Sets 'only_removed' when the value names a removed mode but neither 'debug'
 * nor 'off', so that the caller can fall back instead of turning the debugger
 * off. */
static int xdebug_lib_set_mode_from_setting(const char *mode, bool *only_removed)
{
	const char *mode_ptr     = mode;
	const char *comma        = NULL;
	int         errors       = 0;
	bool        seen_removed = false;
	bool        seen_off     = false;
	int         item;

	xdebug_global_mode = 0;

	while (true) {
		comma = strchr(mode_ptr, ',');
		item  = xdebug_lib_set_mode_item(mode_ptr, comma ? (size_t) (comma - mode_ptr) : strlen(mode_ptr), &seen_off);

		errors       += (item == XDEBUG_MODE_ITEM_INVALID);
		seen_removed |= (item == XDEBUG_MODE_ITEM_REMOVED);

		if (!comma) {
			break;
		}

		mode_ptr = comma + 1;
		while (*mode_ptr == ' ') {
			mode_ptr++;
		}
	}

	*only_removed = seen_removed && !seen_off && XDEBUG_MODE_IS_OFF();

	return !errors;
}

/* Logged at XLOG_ERR, because this runs at MINIT, before the log file and the
 * xdebug_info() diagnostics exist: only CRIT and ERR reach PHP's error log. */
#define XDEBUG_ONLY_REMOVED_MODES_PRE  "Mode '%s' set for "
#define XDEBUG_ONLY_REMOVED_MODES_POST " names only modes that PHP Debugger does not support (develop, coverage, gcstats, profile, trace), "

int xdebug_lib_set_mode(const char *mode)
{
	const char *config_name  = "XDEBUG_MODE";
	char       *config       = getenv("XDEBUG_MODE");
	int         result       = 0;
	bool        only_removed = false;

	/* XDEBUG_MODE / PHP_DEBUGGER_MODE environment variable */
	if (!config || !strlen(config)) {
		config_name = "PHP_DEBUGGER_MODE";
		config = getenv("PHP_DEBUGGER_MODE");
	}
	if (config && strlen(config)) {
		result = xdebug_lib_set_mode_from_setting(config, &only_removed);

		if (!result) {
			xdebug_log_ex(XLOG_CHAN_CONFIG, XLOG_CRIT, "ENVMODE", "Invalid mode '%s' set for '%s' environment variable, fall back to the 'xdebug.mode' / 'php_debugger.mode' configuration setting", config, config_name);
		} else if (only_removed) {
			/* Ignored, as an invalid value is, so that it does not override a
			 * working 'xdebug.mode' and turn the debugger off */
			xdebug_log_ex(XLOG_CHAN_CONFIG, XLOG_ERR, "ENVMODE-REMOVED", XDEBUG_ONLY_REMOVED_MODES_PRE "the '%s' environment variable" XDEBUG_ONLY_REMOVED_MODES_POST "fall back to the 'xdebug.mode' / 'php_debugger.mode' configuration setting", config, config_name);
		} else {
			XG_LIB(mode_from_environment) = 1;
			XG_LIB(mode_environment_name) = config_name;
			return result;
		}
	}

	/* 'xdebug.mode' configuration setting */
	result = xdebug_lib_set_mode_from_setting(mode, &only_removed);

	if (!result) {
		xdebug_log_ex(XLOG_CHAN_CONFIG, XLOG_CRIT, "MODE", "Invalid mode '%s' set for the 'xdebug.mode' / 'php_debugger.mode' configuration setting", mode);
	} else if (only_removed) {
		/* Keep the default, so that a php.ini carried over from Xdebug with
		 * only e.g. 'develop' still debugs */
		xdebug_log_ex(XLOG_CHAN_CONFIG, XLOG_ERR, "MODE-REMOVED", XDEBUG_ONLY_REMOVED_MODES_PRE "the 'xdebug.mode' / 'php_debugger.mode' configuration setting" XDEBUG_ONLY_REMOVED_MODES_POST "fall back to 'debug'", mode);
		xdebug_global_mode = XDEBUG_MODE_STEP_DEBUG;
	}

	return result;
}

#if HAVE_XDEBUG_CONTROL_SOCKET_SUPPORT
int xdebug_lib_set_control_socket_granularity(char *value)
{
	if (strcmp(value, "no") == 0 || value[0] == '\0') {
		XINI_BASE(control_socket_granularity) = XDEBUG_CONTROL_SOCKET_OFF;
		return 1;
	}

	if (strcmp(value, "default") == 0) {
		XINI_BASE(control_socket_granularity) = XDEBUG_CONTROL_SOCKET_DEFAULT;
		XINI_BASE(control_socket_threshold_ms) = 25;
		return 1;
	}

	if (strcmp(value, "time") == 0) {
		XINI_BASE(control_socket_granularity) = XDEBUG_CONTROL_SOCKET_TIME;
		XINI_BASE(control_socket_threshold_ms) = 25;
		return 1;
	}

	return 0;
}
#endif

int xdebug_lib_get_start_with_request(void)
{
	return XG_LIB(start_with_request);
}

int xdebug_lib_set_start_with_request(char *value)
{
	if (strcmp(value, "yes") == 0 || strcmp(value, "1") == 0) {
		XG_LIB(start_with_request) = XDEBUG_START_WITH_REQUEST_YES;
		return 1;
	}
	if (strcmp(value, "no") == 0 || value[0] == '\0') {
		XG_LIB(start_with_request) = XDEBUG_START_WITH_REQUEST_NO;
		return 1;
	}
	if (strcmp(value, "trigger") == 0) {
		XG_LIB(start_with_request) = XDEBUG_START_WITH_REQUEST_TRIGGER;
		return 1;
	}

	return 0;
}

int xdebug_lib_start_with_request(void)
{
	if (XG_LIB(start_with_request) == XDEBUG_START_WITH_REQUEST_YES) {
		return 1;
	}

	return 0;
}

int xdebug_lib_never_start_with_request(void)
{
	if (XG_LIB(start_with_request) == XDEBUG_START_WITH_REQUEST_NO) {
		return 1;
	}

	return 0;
}

int xdebug_lib_get_start_upon_error(void)
{
	return XG_LIB(start_upon_error);
}

int xdebug_lib_set_start_upon_error(char *value)
{
	if (strcmp(value, "default") == 0) {
		XG_LIB(start_upon_error) = XDEBUG_START_UPON_ERROR_DEFAULT;
		return 1;
	}
	if (strcmp(value, "yes") == 0 || strcmp(value, "1") == 0) {
		XG_LIB(start_upon_error) = XDEBUG_START_UPON_ERROR_YES;
		return 1;
	}
	if (strcmp(value, "no") == 0 || value[0] == '\0') {
		XG_LIB(start_upon_error) = XDEBUG_START_UPON_ERROR_NO;
		return 1;
	}

	return 0;
}

int xdebug_lib_start_upon_error(void)
{
	if (XG_LIB(start_upon_error) == XDEBUG_START_UPON_ERROR_YES) {
		return 1;
	}

	return 0;
}

const char *xdebug_lib_mode_from_value(int mode)
{
	switch (mode) {
		case XDEBUG_MODE_STEP_DEBUG:
			return "debug";
		default:
			return "?";
	}
}

/* Looks 'name' up in one of PHP's tracked variable arrays (TRACK_VARS_GET and
 * friends), guarding against the slot not holding an array.
 *
 * php_request_startup() fills PG(http_globals) in before any module RINIT runs,
 * so in practice these are always arrays — empty ones when the request has no
 * such variables. The guard matters because some of these lookups happen very
 * early (the stop-no-exec check in xdebug_debugger_rinit() runs before
 * xdebug_init_auto_globals()), and Z_ARR() on an UNDEF zval would hand a
 * garbage pointer straight to the hash lookup. */
zval *xdebug_lib_find_in_track_vars(int kind, const char *name, size_t name_len)
{
	if (Z_TYPE(PG(http_globals)[kind]) != IS_ARRAY) {
		return NULL;
	}

	return zend_hash_str_find(Z_ARR(PG(http_globals)[kind]), name, name_len);
}

/* As xdebug_lib_find_in_track_vars(), but dereferences a reference result. */
zval *xdebug_lib_find_in_track_vars_deref(int kind, const char *name, size_t name_len)
{
	if (Z_TYPE(PG(http_globals)[kind]) != IS_ARRAY) {
		return NULL;
	}

	return zend_hash_str_find_deref(Z_ARR(PG(http_globals)[kind]), name, name_len);
}

/* Values that are not strings, such as the array from '?XDEBUG_TRIGGER[]=', are
 * ignored: they can not be returned as a string. */
const char *xdebug_lib_find_in_globals(const char *element, const char **found_in_global)
{
	zval *trigger_val = NULL;
	const char *env_value = getenv(element);
	zval *st;

	/* Elements in Superglobal Symbols */
	st = zend_hash_str_find_deref(&EG(symbol_table), "_GET", strlen("_GET"));
	if (st && Z_TYPE_P(st) == IS_ARRAY && (trigger_val = zend_hash_str_find_deref(Z_ARRVAL_P(st), element, strlen(element))) != NULL && Z_TYPE_P(trigger_val) == IS_STRING) {
		*found_in_global = "GET";
		return Z_STRVAL_P(trigger_val);
	}

	st = zend_hash_str_find_deref(&EG(symbol_table), "_POST", strlen("_POST"));
	if (st && Z_TYPE_P(st) == IS_ARRAY && (trigger_val = zend_hash_str_find_deref(Z_ARRVAL_P(st), element, strlen(element))) != NULL && Z_TYPE_P(trigger_val) == IS_STRING) {
		*found_in_global = "POST";
		return Z_STRVAL_P(trigger_val);
	}

	st = zend_hash_str_find_deref(&EG(symbol_table), "_COOKIE", strlen("_COOKIE"));
	if (st && Z_TYPE_P(st) == IS_ARRAY && (trigger_val = zend_hash_str_find_deref(Z_ARRVAL_P(st), element, strlen(element))) != NULL && Z_TYPE_P(trigger_val) == IS_STRING) {
		*found_in_global = "COOKIE";
		return Z_STRVAL_P(trigger_val);
	}

	/* Actual Superglobals */
	if ((trigger_val = xdebug_lib_find_in_track_vars_deref(TRACK_VARS_GET, element, strlen(element))) != NULL && Z_TYPE_P(trigger_val) == IS_STRING) {
		*found_in_global = "GET";
		return Z_STRVAL_P(trigger_val);
	}

	if ((trigger_val = xdebug_lib_find_in_track_vars_deref(TRACK_VARS_POST, element, strlen(element))) != NULL && Z_TYPE_P(trigger_val) == IS_STRING) {
		*found_in_global = "POST";
		return Z_STRVAL_P(trigger_val);
	}

	if ((trigger_val = xdebug_lib_find_in_track_vars_deref(TRACK_VARS_COOKIE, element, strlen(element))) != NULL && Z_TYPE_P(trigger_val) == IS_STRING) {
		*found_in_global = "COOKIE";
		return Z_STRVAL_P(trigger_val);
	}

	/* Environment. This goes last. */
	if (env_value) {
		*found_in_global = "ENV";
		return env_value;
	}

	st = zend_hash_str_find_deref(&EG(symbol_table), "_ENV", strlen("_ENV"));
	if (st && Z_TYPE_P(st) == IS_ARRAY && (trigger_val = zend_hash_str_find_deref(Z_ARRVAL_P(st), element, strlen(element))) != NULL && Z_TYPE_P(trigger_val) == IS_STRING) {
		*found_in_global = "ENV";
		return Z_STRVAL_P(trigger_val);
	}

	if ((trigger_val = xdebug_lib_find_in_track_vars_deref(TRACK_VARS_ENV, element, strlen(element))) != NULL && Z_TYPE_P(trigger_val) == IS_STRING) {
		*found_in_global = "ENV";
		return Z_STRVAL_P(trigger_val);
	}

	return NULL;
}

int xdebug_lib_has_shared_secret(void)
{
	char *shared_secret = XINI_LIB(trigger_value);

	if (shared_secret != NULL && shared_secret[0] != '\0') {
		return 1;
	}

	return 0;
}

static int does_shared_secret_match_single(const char *trimmed_trigger_value, const char *trimmed_shared_secret, char **found_trigger_value)
{
	if (strcmp(trimmed_shared_secret, trimmed_trigger_value) == 0) {
		xdebug_log_ex(XLOG_CHAN_CONFIG, XLOG_DEBUG, "TRGSEC-MATCH", "The trigger value '%s' matched the shared secret '%s'", trimmed_trigger_value, trimmed_shared_secret);

		if (found_trigger_value != NULL) {
			*found_trigger_value = xdstrdup(trimmed_trigger_value);
		}

		return 1;
	}

	return 0;
}

static int does_shared_secret_match(const char *trigger_name, const char *trigger_value, char **found_trigger_value)
{
	int         retval = 0;
	const char *shared_secret = XINI_LIB(trigger_value);
	char       *trimmed_trigger_value = xdebug_trim(trigger_value);

	/* Check we have a multi-value-shared secret setting */
	if (strchr(shared_secret, ',') != NULL) {
		int         i;
		xdebug_arg *values = xdebug_arg_ctor();

		xdebug_log_ex(XLOG_CHAN_CONFIG, XLOG_DEBUG, "TRGSEC-MULT", "The shared secret (xdebug.trigger_value) is multi-value");

		xdebug_explode(",", shared_secret, values, -1);

		for (i = 0; i < values->c; i++) {
			char *trimmed_shared_secret = xdebug_trim(values->args[i]);

			retval = does_shared_secret_match_single(trimmed_trigger_value, trimmed_shared_secret, found_trigger_value);

			xdfree(trimmed_shared_secret);

			/* Jump out of the loop if we found a match */
			if (retval != 0) {
				break;
			}
		}

		xdebug_arg_dtor(values);

		if (retval == 0) {
			xdebug_log_ex(XLOG_CHAN_CONFIG, XLOG_WARN, "TRGSEC-MNO", "The trigger value '%s', as set through '%s', did not match any of the shared secrets (xdebug.trigger_value)", trimmed_trigger_value, trigger_name);
		}
	} else {
		char *trimmed_shared_secret = xdebug_trim(shared_secret);

		retval = does_shared_secret_match_single(trimmed_trigger_value, trimmed_shared_secret, found_trigger_value);

		xdfree(trimmed_shared_secret);

		if (retval == 0) {
			xdebug_log_ex(XLOG_CHAN_CONFIG, XLOG_WARN, "TRGSEC-NO", "The trigger value '%s', as set through '%s', did not match the shared secret (xdebug.trigger_value)", trimmed_trigger_value, trigger_name);
		}
	}

	xdfree(trimmed_trigger_value);

	return retval;
}

static int trigger_enabled(char **found_trigger_value)
{
	const char *trigger_value = NULL;
	const char *trigger_name = "XDEBUG_TRIGGER";
	const char *found_in_global;

	xdebug_log(XLOG_CHAN_CONFIG, XLOG_DEBUG, "Checking if trigger 'XDEBUG_TRIGGER' is enabled");

	/* First we check for the generic 'XDEBUG_TRIGGER' option */
	trigger_value = xdebug_lib_find_in_globals(trigger_name, &found_in_global);

	/* If not found, try the PHP_DEBUGGER_TRIGGER alias */
	if (!trigger_value) {
		trigger_name = "PHP_DEBUGGER_TRIGGER";
		trigger_value = xdebug_lib_find_in_globals("PHP_DEBUGGER_TRIGGER", &found_in_global);
	}

	/* If not found, we fall back to the per-mode name for backwards compatibility reasons */
	if (!trigger_value) {
		trigger_name = "XDEBUG_SESSION";
		xdebug_log(XLOG_CHAN_CONFIG, XLOG_INFO, "Trigger value for 'XDEBUG_TRIGGER' not found, falling back to '%s'", trigger_name);
		trigger_value = xdebug_lib_find_in_globals(trigger_name, &found_in_global);

		/* Also try PHP_DEBUGGER_SESSION alias */
		if (!trigger_value) {
			trigger_name = "PHP_DEBUGGER_SESSION";
			trigger_value = xdebug_lib_find_in_globals(trigger_name, &found_in_global);
		}
	}

	if (!trigger_value) {
		xdebug_log(XLOG_CHAN_CONFIG, XLOG_INFO, "Trigger value for '%s' not found, so not activating", trigger_name);

		if (found_trigger_value != NULL) {
			*found_trigger_value = NULL;
		}
		return 0;
	}

	/* If there is no configured shared secret trigger, always trigger */
	if (!xdebug_lib_has_shared_secret()) {
		xdebug_log(XLOG_CHAN_CONFIG, XLOG_INFO, "No shared secret: Activating");
		if (found_trigger_value != NULL) {
			*found_trigger_value = xdstrdup(trigger_value);
		}
		return 1;
	}

	/* Check if the configured trigger value matches the one found in the
	 * trigger element */
	if (does_shared_secret_match(trigger_name, trigger_value, found_trigger_value)) {
		return 1;
	}

	return 0;
}

static int is_mode_trigger_and_enabled(int force_trigger, char **found_trigger_value)
{
	if (XG_LIB(start_with_request) == XDEBUG_START_WITH_REQUEST_TRIGGER) {
		return force_trigger || trigger_enabled(found_trigger_value);
	}

	return 0;
}

/* Returns 1 if the mode is 'trigger' and the trigger is present. If found_trigger_value
 * is not NULL, then it is set to the found trigger value */
int xdebug_lib_start_with_trigger(char **found_trigger_value)
{
	return is_mode_trigger_and_enabled(0, found_trigger_value);
}

/* Returns 1 if the mode is 'trigger'. Does not check whether a trigger is present. */
int xdebug_lib_start_if_mode_is_trigger(void)
{
	return is_mode_trigger_and_enabled(1, NULL);
}

function_stack_entry *xdebug_get_stack_frame(int nr)
{
	if (!XG_BASE(stack)) {
		return NULL;
	}
	if (nr < 0 || nr >= XDEBUG_VECTOR_COUNT(XG_BASE(stack))) {
		return NULL;
	}

	return xdebug_vector_element_get(XG_BASE(stack), XDEBUG_VECTOR_COUNT(XG_BASE(stack)) - nr - 1);
}

static void xdebug_used_var_hash_from_llist_dtor(void *data)
{
	xdebug_str *var_name = (xdebug_str*) data;

	xdebug_str_free(var_name);
}

static int xdebug_compare_le_xdebug_str(const void *le1, const void *le2)
{
	return strcmp(
		((xdebug_str *) XDEBUG_LLIST_VALP(*(xdebug_llist_element **) le1))->d,
		((xdebug_str *) XDEBUG_LLIST_VALP(*(xdebug_llist_element **) le2))->d
	);
}

xdebug_hash* xdebug_declared_var_hash_from_llist(xdebug_llist *list)
{
	xdebug_hash          *tmp;
	xdebug_llist_element *le;
	xdebug_str           *var_name;

	tmp = xdebug_hash_alloc_with_sort(32, xdebug_used_var_hash_from_llist_dtor, xdebug_compare_le_xdebug_str);
	for (le = XDEBUG_LLIST_HEAD(list); le != NULL; le = XDEBUG_LLIST_NEXT(le)) {
		var_name = (xdebug_str*) XDEBUG_LLIST_VALP(le);
		xdebug_hash_add(tmp, var_name->d, var_name->l, xdebug_str_copy(var_name));
	}

	return tmp;
}

void xdebug_lib_set_active_data(zend_execute_data *execute_data)
{
	XG_LIB(active_execute_data) = execute_data;
	XG_LIB(active_object) = execute_data ? &execute_data->This : NULL;
}

void xdebug_lib_set_active_stack_entry(function_stack_entry *fse)
{
	XG_LIB(active_stack_entry) = fse;
}

void xdebug_lib_set_active_symbol_table(HashTable *symbol_table)
{
	XG_LIB(active_symbol_table) = symbol_table;
}

int xdebug_lib_has_active_data(void)
{
	return !!XG_LIB(active_execute_data);
}

int xdebug_lib_has_active_function(void)
{
	return !!XG_LIB(active_execute_data)->func;
}

int xdebug_lib_has_active_object(void)
{
	return !!XG_LIB(active_object);
}

int xdebug_lib_has_active_symbol_table(void)
{
	return !!XG_LIB(active_symbol_table);
}

zend_execute_data *xdebug_lib_get_active_data(void)
{
	return XG_LIB(active_execute_data);
}

zend_op_array *xdebug_lib_get_active_func_oparray(void)
{
	return &XG_LIB(active_execute_data)->func->op_array;
}

function_stack_entry *xdebug_lib_get_active_stack_entry(void)
{
	return XG_LIB(active_stack_entry);
}

HashTable *xdebug_lib_get_active_symbol_table(void)
{
	return XG_LIB(active_symbol_table);
}

zval *xdebug_lib_get_active_object(void)
{
	return XG_LIB(active_object);
}

int xdebug_isset_opcode_handler(int opcode)
{
	return xdebug_set_in(XG_LIB(opcode_handlers_set), opcode);
}

void xdebug_set_opcode_handler(int opcode, user_opcode_handler_t handler)
{
	if (xdebug_isset_opcode_handler(opcode)) {
		abort();
	}
	XG_LIB(original_opcode_handlers[opcode]) = zend_get_user_opcode_handler(opcode);
	xdebug_set_add(XG_LIB(opcode_handlers_set), opcode);
	zend_set_user_opcode_handler(opcode, handler);
}

static int xdebug_opcode_multi_handler(zend_execute_data *execute_data)
{
	const zend_op *cur_opcode = execute_data->opline;

	xdebug_multi_opcode_handler_t *handler_ptr = XG_LIB(opcode_multi_handlers[cur_opcode->opcode]);

	while (handler_ptr) {
		handler_ptr->handler(execute_data);
		handler_ptr = handler_ptr->next;
	}

	return xdebug_call_original_opcode_handler_if_set(cur_opcode->opcode, XDEBUG_OPCODE_HANDLER_ARGS_PASSTHRU);
}

void xdebug_set_opcode_multi_handler(int opcode)
{
	if (xdebug_isset_opcode_handler(opcode)) {
		abort();
	}
	XG_LIB(original_opcode_handlers[opcode]) = zend_get_user_opcode_handler(opcode);
	xdebug_set_add(XG_LIB(opcode_handlers_set), opcode);
	zend_set_user_opcode_handler(opcode, xdebug_opcode_multi_handler);
}

void xdebug_register_with_opcode_multi_handler(int opcode, user_opcode_handler_t handler)
{
	xdebug_multi_opcode_handler_t *ptr;
	xdebug_multi_opcode_handler_t *tmp = xdmalloc(sizeof(xdebug_multi_opcode_handler_t));
	tmp->handler = handler;
	tmp->next    = NULL;

	if (!xdebug_isset_opcode_handler(opcode)) {
		abort();
	}

	if (XG_LIB(opcode_multi_handlers)[opcode] == NULL) {
		XG_LIB(opcode_multi_handlers)[opcode] = tmp;
		return;
	}

	ptr = XG_LIB(opcode_multi_handlers)[opcode];
	while (ptr->next) {
		ptr = ptr->next;
	}

	ptr->next = tmp;
}

void xdebug_unset_opcode_handler(int opcode)
{
	if (xdebug_set_in(XG_LIB(opcode_handlers_set), opcode)) {
		zend_set_user_opcode_handler(opcode, XG_LIB(original_opcode_handlers[opcode]));
	}
}

int xdebug_call_original_opcode_handler_if_set(int opcode, XDEBUG_OPCODE_HANDLER_ARGS)
{
	if (xdebug_isset_opcode_handler(opcode)) {
		user_opcode_handler_t handler = XG_LIB(original_opcode_handlers[opcode]);

		if (handler) {
			return handler(XDEBUG_OPCODE_HANDLER_ARGS_PASSTHRU);
		}
	}

	return ZEND_USER_OPCODE_DISPATCH;
}

void xdebug_llist_string_dtor(void *dummy, void *elem)
{
	char *s = elem;

	if (s) {
		xdfree(s);
	}
}

zend_string *xdebug_get_trait_scope(const char *function)
{
	zend_string *trait_scope;

	if (
		function[0] != '{' &&
		function[strlen(function)-1] == '}' &&
		xdebug_hash_find(XG_LIB(trait_location_map), function, strlen(function), (void *) &trait_scope)
	) {
		return trait_scope;
	}

	return NULL;
}

zend_string *xdebug_wrap_location_around_function_name(const char *prefix, zend_op_array *opa, zend_string *fname)
{
	void *dummy;

	zend_string *wrapped = zend_strpprintf(
		0,
		"%s{%s:%s:%d-%d}",
		ZSTR_VAL(fname),
		prefix,
		ZSTR_VAL(opa->filename),
		opa->line_start,
		opa->line_end
	);

	if (!xdebug_hash_find(XG_LIB(trait_location_map), ZSTR_VAL(wrapped), ZSTR_LEN(wrapped), &dummy)) {
		xdebug_hash_add(XG_LIB(trait_location_map), ZSTR_VAL(wrapped), ZSTR_LEN(wrapped), zend_string_copy(opa->scope->name));
	}

	return wrapped;
}

#if PHP_VERSION_ID >= 80400
zend_string* xdebug_wrap_closure_location_around_function_name(zend_op_array *opa, zend_string *fname)
{
	zend_string *tmp, *tmp_loc_info;

	if (ZSTR_VAL(fname)[ZSTR_LEN(fname) - 1] != '}') {
		return zend_string_copy(fname);
	}

	tmp = zend_string_init(ZSTR_VAL(fname), strlen("{closure"), false);

	tmp_loc_info = zend_strpprintf(
		0,
		"%s:%s:%d-%d}",
		ZSTR_VAL(tmp),
		ZSTR_VAL(opa->filename),
		opa->line_start,
		opa->line_end
	);

	zend_string_release(tmp);

	return tmp_loc_info;
}
#else
zend_string* xdebug_wrap_closure_location_around_function_name(zend_op_array *opa, zend_string *fname)
{
	zend_string *tmp, *tmp_loc_info;

	if (ZSTR_VAL(fname)[ZSTR_LEN(fname) - 1] != '}') {
		return zend_string_copy(fname);
	}

	tmp = zend_string_init(ZSTR_VAL(fname), ZSTR_LEN(fname) - 1, false);

	tmp_loc_info = zend_strpprintf(
		0,
		"%s:%s:%d-%d}",
		ZSTR_VAL(tmp),
		ZSTR_VAL(opa->filename),
		opa->line_start,
		opa->line_end
	);

	zend_string_release(tmp);

	return tmp_loc_info;
}
#endif

static void xdebug_declared_var_dtor(void *dummy, void *elem)
{
	xdebug_str *s = (xdebug_str*) elem;

	xdebug_str_free(s);
}

void xdebug_lib_register_compiled_variables(function_stack_entry *fse)
{
	unsigned int i = 0;

	if (fse->declared_vars) {
		return;
	}

	/* The frame for a fiber itself has no code */
	if (!fse->op_array || !fse->op_array->vars) {
		return;
	}

	fse->declared_vars = xdebug_llist_alloc(xdebug_declared_var_dtor);

	/* gather used variables from compiled vars information */
	while (i < (unsigned int) fse->op_array->last_var) {
		xdebug_llist_insert_next(fse->declared_vars, XDEBUG_LLIST_TAIL(fse->declared_vars), xdebug_str_create(STR_NAME_VAL(fse->op_array->vars[i]), STR_NAME_LEN(fse->op_array->vars[i])));
		i++;
	}
}

bool xdebug_lib_path_mapping_enabled(void)
{
	return !!XINI_LIB(path_mapping);
}
