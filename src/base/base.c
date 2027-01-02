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

#include "lib/php-header.h"
#include "TSRM.h"
#include "php_globals.h"
#include "zend_closures.h"
#include "zend_exceptions.h"
# include "zend_attributes.h"

#include "zend_interfaces.h"

# include "base_private.h"
# include "Zend/zend_fibers.h"
# include "Zend/zend_observer.h"

#include "php_xdebug.h"
#include "php_xdebug_arginfo.h"

#include "base.h"
#if HAVE_XDEBUG_CONTROL_SOCKET_SUPPORT
# include "ctrl_socket.h"
#endif
#include "debugger/frankenphp.h"
#include "lib/lib_private.h"
#include "lib/log.h"
#include "lib/var.h"
#ifdef __linux__
# include "lib/system_utils.h"
#endif
#include "lib/xdebug_strndup.h"

ZEND_EXTERN_MODULE_GLOBALS(xdebug)

/* True globals for overloaded functions */
zif_handler orig_error_reporting_func = NULL;
zif_handler orig_set_time_limit_func = NULL;
zif_handler orig_pcntl_exec_func = NULL;
zif_handler orig_pcntl_fork_func = NULL;
zif_handler orig_exit_func = NULL;

void (*xdebug_old_error_cb)(int type, zend_string *error_filename, const uint32_t error_lineno, zend_string *message);
void (*xdebug_new_error_cb)(int type, zend_string *error_filename, const uint32_t error_lineno, zend_string *message);
static void xdebug_error_cb(int orig_type, zend_string *error_filename, const uint32_t error_lineno, zend_string *message);

/* execution redirection functions */
zend_op_array* (*old_compile_file)(zend_file_handle* file_handle, int type);
static void (*xdebug_old_execute_ex)(zend_execute_data *execute_data);

/* error_cb and execption hook overrides */
void xdebug_base_use_original_error_cb(void);
void xdebug_base_use_xdebug_error_cb(void);
void xdebug_base_use_xdebug_throw_exception_hook(void);

/* Forward declarations for function overides */
PHP_FUNCTION(xdebug_set_time_limit);
PHP_FUNCTION(xdebug_error_reporting);
PHP_FUNCTION(xdebug_pcntl_exec);
PHP_FUNCTION(xdebug_pcntl_fork);
PHP_FUNCTION(xdebug_exit);

/* {{{ zend_op_array xdebug_compile_file (file_handle, type)
 *    This function provides a hook for the execution of bananas */
static zend_op_array *xdebug_compile_file(zend_file_handle *file_handle, int type)
{
	zend_op_array *op_array;

	op_array = old_compile_file(file_handle, type);

	if (!op_array) {
		return NULL;
	}

	/* Only process compiled files when debugger is active */
	if (XG_BASE(observer_active)) {
		xdebug_debugger_compile_file(op_array);
	}

	return op_array;
}
/* }}} */

/* I don't like this API, but the function_stack_entry does not keep this as a
 * pointer, and hence we need two APIs for freeing :-S */
void xdebug_func_dtor_by_ref(xdebug_func *elem)
{
	if (elem->function) {
		zend_string_release(elem->function);
	}
	if (elem->object_class) {
		zend_string_release(elem->object_class);
	}
	if (elem->scope_class) {
		zend_string_release(elem->scope_class);
	}
	if (elem->include_filename) {
		zend_string_release(elem->include_filename);
	}
}

void xdebug_func_dtor(xdebug_func *elem)
{
	xdebug_func_dtor_by_ref(elem);
	xdfree(elem);
}

static void function_stack_entry_dtor(void *elem)
{
	unsigned int          i;
	function_stack_entry *e = elem;

	xdebug_func_dtor_by_ref(&e->function);

	if (e->filename) {
		zend_string_release(e->filename);
	}

	if (e->var) {
		for (i = 0; i < e->varc; i++) {
			if (e->var[i].name) {
				zend_string_release(e->var[i].name);
			}
			zval_ptr_dtor(&(e->var[i].data));
		}
		xdfree(e->var);
	}

	if (e->declared_vars) {
		xdebug_llist_destroy(e->declared_vars, NULL);
		e->declared_vars = NULL;
	}

}

int xdebug_include_or_eval_handler(XDEBUG_OPCODE_HANDLER_ARGS)
{
	const zend_op *opline = execute_data->opline;
	zval *inc_filename;
	zval tmp_inc_filename;

	if (opline->extended_value != ZEND_EVAL) {
		return xdebug_call_original_opcode_handler_if_set(opline->opcode, XDEBUG_OPCODE_HANDLER_ARGS_PASSTHRU);
	}

	inc_filename = xdebug_get_zval(execute_data, opline->op1_type, &opline->op1);

	/* If there is no inc_filename, we're just bailing out instead */
	if (!inc_filename) {
		return xdebug_call_original_opcode_handler_if_set(opline->opcode, XDEBUG_OPCODE_HANDLER_ARGS_PASSTHRU);
	}

	if (Z_TYPE_P(inc_filename) != IS_STRING) {
		tmp_inc_filename = *inc_filename;
		zval_copy_ctor(&tmp_inc_filename);
		convert_to_string(&tmp_inc_filename);
		inc_filename = &tmp_inc_filename;
	}

	/* Now let's store this info */
	if (XG_BASE(last_eval_statement)) {
		zend_string_release(XG_BASE(last_eval_statement));
	}
	XG_BASE(last_eval_statement) = zend_string_init(Z_STRVAL_P(inc_filename), Z_STRLEN_P(inc_filename), 0);

	if (inc_filename == &tmp_inc_filename) {
		zval_ptr_dtor_nogc(&tmp_inc_filename);
	}

	return xdebug_call_original_opcode_handler_if_set(opline->opcode, XDEBUG_OPCODE_HANDLER_ARGS_PASSTHRU);
}

static int find_line_number_for_current_execute_point(zend_execute_data *edata)
{
	zend_execute_data *ptr = edata;

	while (ptr && (!ptr->func || !ZEND_USER_CODE(ptr->func->type))) {
		ptr = ptr->prev_execute_data;
	}

	if (ptr && ptr->opline) {
		return ptr->opline->lineno;
	}

	return 0;
}

void xdebug_build_fname(xdebug_func *tmp, zend_execute_data *edata)
{
	memset(tmp, 0, sizeof(xdebug_func));

	if (edata && edata->func && edata->func == (zend_function*) &zend_pass_function) {
		tmp->type     = XFUNC_ZEND_PASS;
		tmp->function = ZSTR_INIT_LITERAL("{zend_pass}", false);
	} else if (edata && edata->func) {
		tmp->type = XFUNC_NORMAL;
		if ((Z_TYPE(edata->This)) == IS_OBJECT) {
			tmp->type = XFUNC_MEMBER;
			if (edata->func->common.scope && strstr(edata->func->common.scope->name->val, "@anonymous") != NULL) {
				char *tmp_object_class = xdebug_sprintf(
					"{anonymous-class:%s:%d-%d}",
					edata->func->common.scope->info.user.filename->val,
					edata->func->common.scope->info.user.line_start,
					edata->func->common.scope->info.user.line_end
				);
				tmp->object_class = zend_string_init(tmp_object_class, strlen(tmp_object_class), 0);
				xdfree(tmp_object_class);
			} else {
				if (edata->func->common.scope) {
					tmp->scope_class = zend_string_copy(edata->func->common.scope->name);
				}
				tmp->object_class = zend_string_copy(edata->This.value.obj->ce->name);
			}
		} else {
			if (edata->func->common.scope) {
				tmp->type = XFUNC_STATIC_MEMBER;
				tmp->object_class = zend_string_copy(edata->func->common.scope->name);
			}
		}
		if (edata->func->common.function_name) {
			if (edata->func->common.fn_flags & ZEND_ACC_CLOSURE) {
				tmp->function = xdebug_wrap_closure_location_around_function_name(&edata->func->op_array, edata->func->common.function_name);
			} else if (strncmp(ZSTR_VAL(edata->func->common.function_name), "call_user_func", 14) == 0) {
				zend_string *fname = NULL;
				int          lineno = 0;

				if (edata->prev_execute_data && edata->prev_execute_data->func && edata->prev_execute_data->func->type == ZEND_USER_FUNCTION) {
					fname = edata->prev_execute_data->func->op_array.filename;
				}

				if (!fname) {
					function_stack_entry *tmp_fse = XDEBUG_VECTOR_TAIL(XG_BASE(stack));

					if (tmp_fse->filename) {
						fname = tmp_fse->filename;
					}
				}

				if (!fname) {
					/* It wasn't a special call_user_func after all */
					goto normal_after_all;
				}

				lineno = find_line_number_for_current_execute_point(edata);

				tmp->function = zend_strpprintf(
					0,
					"%s:{%s:%d}",
					ZSTR_VAL(edata->func->common.function_name),
					ZSTR_VAL(fname),
					lineno
				);
			} else {
normal_after_all:
				tmp->function = zend_string_copy(edata->func->common.function_name);
			}
		} else if (
			edata &&
			edata->func &&
			edata->func->type == ZEND_EVAL_CODE &&
			edata->prev_execute_data &&
			edata->prev_execute_data->func &&
			edata->prev_execute_data->func->common.function_name &&
			(
				(strncmp(edata->prev_execute_data->func->common.function_name->val, "assert", 6) == 0) ||
				(strncmp(edata->prev_execute_data->func->common.function_name->val, "create_function", 15) == 0)
			)
		) {
			tmp->type = XFUNC_NORMAL;
			tmp->function = ZSTR_INIT_LITERAL("{internal eval}", false);
		} else if (
			edata &&
			edata->prev_execute_data &&
			edata->prev_execute_data->func &&
			edata->prev_execute_data->func->type == ZEND_USER_FUNCTION &&
			edata->prev_execute_data->opline &&
			edata->prev_execute_data->opline->opcode == ZEND_INCLUDE_OR_EVAL
		) {
			switch (edata->prev_execute_data->opline->extended_value) {
				case ZEND_EVAL:
					tmp->type = XFUNC_EVAL;
					break;
				case ZEND_INCLUDE:
					tmp->type = XFUNC_INCLUDE;
					break;
				case ZEND_REQUIRE:
					tmp->type = XFUNC_REQUIRE;
					break;
				case ZEND_INCLUDE_ONCE:
					tmp->type = XFUNC_INCLUDE_ONCE;
					break;
				case ZEND_REQUIRE_ONCE:
					tmp->type = XFUNC_REQUIRE_ONCE;
					break;
				default:
					tmp->type = XFUNC_UNKNOWN;
					break;
			}
		} else if (
			edata &&
			edata->prev_execute_data
		) {
			xdebug_build_fname(tmp, edata->prev_execute_data);
		} else {
			tmp->type = XFUNC_UNKNOWN;
		}
	}
}

#define NO_VARIADIC    INT_MAX
#define DEBUG          0

function_stack_entry *xdebug_add_stack_frame(zend_execute_data *zdata, zend_op_array *op_array, int type)
{
	zend_execute_data    *edata;
	zend_op             **opline_ptr = NULL;
	function_stack_entry *tmp;
	zend_op              *cur_opcode;

	if (type == XDEBUG_USER_DEFINED) {
		edata = zdata->prev_execute_data;
	} else {
		edata = zdata;
	}
	if (edata) {
		opline_ptr = (zend_op**) &edata->opline;
	}

	tmp = (function_stack_entry*) xdebug_vector_push(XG_BASE(stack));
	tmp->level         = XDEBUG_VECTOR_COUNT(XG_BASE(stack));
	tmp->user_defined  = type;
	tmp->op_array      = op_array;

	XG_BASE(function_count)++;
	tmp->function_nr = XG_BASE(function_count);
	{
		zend_execute_data *ptr = edata;
		while (ptr && (!ptr->func || !ZEND_USER_CODE(ptr->func->type))) {
			ptr = ptr->prev_execute_data;
		}
		if (ptr) {
			tmp->filename = zend_string_copy(ptr->func->op_array.filename);
		}
	}

	if (!tmp->filename) {
		/* Includes/main script etc */
		tmp->filename  = (type == XDEBUG_USER_DEFINED && op_array && op_array->filename) ? zend_string_copy(op_array->filename) : NULL;
	}
	/* Call user function locations */
	if (!tmp->filename && XG_BASE(stack)) {
		function_stack_entry *tail_fse = XDEBUG_VECTOR_TAIL(XG_BASE(stack));
		if (tail_fse->filename) {
			tmp->filename = zend_string_copy(tail_fse->filename);
		}
	}

	if (!tmp->filename) {
		tmp->filename = zend_string_init("Unknown", sizeof("Unknown") - 1, 0);
	}
	tmp->lineno = 0;

	tmp->prev_memory = XG_BASE(prev_memory);
	tmp->memory = zend_memory_usage(0);
	XG_BASE(prev_memory) = tmp->memory;

	/* Only get the time when it is actually going to be used. Profiling is not
	 * included, because it has its own points when it reads the current time.
	 * */

	xdebug_build_fname(&(tmp->function), zdata);
	if (!tmp->function.type) {
		tmp->function.function     = ZSTR_INIT_LITERAL("{main}", false);
		tmp->function.object_class = NULL;
		tmp->function.scope_class  = NULL;
		tmp->function.type         = XFUNC_MAIN;

	} else if (tmp->function.type & XFUNC_INCLUDES) {
		tmp->lineno = 0;
		if (opline_ptr) {
			cur_opcode = *opline_ptr;
			if (cur_opcode) {
				tmp->lineno = cur_opcode->lineno;
			}
		}

		if (tmp->function.type == XFUNC_EVAL && XG_BASE(last_eval_statement)) {
			tmp->function.include_filename = zend_string_copy(XG_BASE(last_eval_statement));
		} else {
			tmp->function.include_filename = zend_string_copy(zend_get_executed_filename_ex());
		}
	} else {
		tmp->lineno = find_line_number_for_current_execute_point(edata);
		tmp->is_variadic = !!(zdata->func->common.fn_flags & ZEND_ACC_VARIADIC);
		tmp->is_trampoline = !!(zdata->func->common.fn_flags & ZEND_ACC_CALL_VIA_TRAMPOLINE);

	}

	return tmp;
}

static const zend_op *find_call_opline(zend_execute_data *execute_data)
{
	zend_execute_data *caller = execute_data->prev_execute_data;

	return (caller && caller->func && ZEND_USER_CODE(caller->func->type)) ? caller->opline : NULL;
}

static void link_frame_to_call(function_stack_entry *fse, zend_execute_data *execute_data)
{
	fse->execute_data = execute_data->prev_execute_data;
	fse->call_opline  = find_call_opline(execute_data);
	if (ZEND_CALL_INFO(execute_data) & ZEND_CALL_HAS_SYMBOL_TABLE) {
		fse->symbol_table = execute_data->symbol_table;
	}
}

static const zend_op *find_first_statement(const zend_op_array *op_array)
{
	uint32_t i;

	for (i = 0; i < op_array->last; i++) {
		if (op_array->opcodes[i].opcode == ZEND_EXT_STMT) {
			return &op_array->opcodes[i];
		}
	}

	return NULL;
}

/* While an exception is handled, the opline is not one of the function's own.
 * That counts as being past the first statement. */
static bool is_past_first_statement(const zend_op *first_statement, zend_execute_data *execute_data)
{
	return execute_data->opline < execute_data->func->op_array.opcodes || execute_data->opline > first_statement;
}

static function_stack_entry *add_stack_frame_for_running_call(zend_execute_data *execute_data)
{
	int                   type = ZEND_USER_CODE(execute_data->func->type) ? XDEBUG_USER_DEFINED : XDEBUG_BUILT_IN;
	function_stack_entry *fse = xdebug_add_stack_frame(execute_data, &(execute_data->func->op_array), type);

	link_frame_to_call(fse, execute_data);

	if (type == XDEBUG_USER_DEFINED) {
		fse->first_statement = find_first_statement(&(execute_data->func->op_array));
		fse->first_statement_done = fse->first_statement && is_past_first_statement(fse->first_statement, execute_data);
	}

	return fse;
}

/*
 * Adds the frames for the 'count' innermost running calls, outermost first.
 *
 * This does not recurse, as it also runs when PHP has just reported that the C
 * stack is almost used up, with tens of thousands of calls running.
 */
static void add_stack_frames_for_running_calls(zend_execute_data *execute_data, size_t count, bool check_line_breakpoints)
{
	zend_execute_data **calls;
	size_t              i;

	if (count == 0) {
		return;
	}

	calls = xdmalloc(count * sizeof(zend_execute_data *));

	for (i = count; i > 0; execute_data = execute_data->prev_execute_data) {
		if (execute_data->func) {
			calls[--i] = execute_data;
		}
	}

	for (i = 0; i < count; i++) {
		function_stack_entry *fse = add_stack_frame_for_running_call(calls[i]);

		if (check_line_breakpoints && fse->user_defined == XDEBUG_USER_DEFINED) {
			/* The check on function entry did not run for this call. This only
			 * makes each statement look at the breakpoints, which are still
			 * compared by file and line. */
			fse->has_line_breakpoints = true;
		}
	}

	xdfree(calls);
}

static void add_fiber_main(zend_string *fiber_key);
static zend_string *create_key_for_fiber(zend_fiber_context *fiber);

static void truncate_stack(xdebug_vector *stack, size_t count)
{
	while (XDEBUG_VECTOR_COUNT(stack) > count) {
		xdebug_vector_pop(stack);
	}
}

/* The stack of a fiber starts with a frame for the fiber itself */
static bool has_frame_for_fiber(xdebug_vector *stack)
{
	function_stack_entry *fse = XDEBUG_VECTOR_HEAD(stack);

	return fse && fse->function.type == XFUNC_FIBER;
}

/* The engine links the first call of a fiber to the code that resumed it, which
 * changes with every resume, and is not part of the fiber's stack. The frame for
 * the fiber itself takes the place of this call. */
static bool is_bottom_of_fiber(zend_execute_data *execute_data)
{
	return EG(active_fiber) && execute_data == EG(active_fiber)->stack_bottom;
}

static void drop_frames_of_other_stack(void *ignored, xdebug_hash_element *element)
{
	struct xdebug_fiber_entry *entry = (struct xdebug_fiber_entry *) element->ptr;

	if (entry->stack != XG_BASE(stack)) {
		truncate_stack(entry->stack, has_frame_for_fiber(entry->stack) ? 1 : 0);
	}
}

/*
 * This function rebuilds the stack when the debugger is activated after
 * being previously deactivated. This rebuild deliberately does not fire entry side-effects,
 * like recording eval functions or checking function entry breakpoints.
 *
 * An error can start a session while no code is running, for example when the
 * main script is being compiled.
 *
 * The observer was off until now, so xdebug_observer_init() might have
 * declined functions that are running, or that are called again later. The
 * engine never reports their calls, so from here on the stack has to be
 * compared with what is running, see xdebug_sync_stack(). FrankenPHP does not
 * need this, as no function is declined there.
 *
 * The stacks of the main program and of the fibers that are not running now
 * are out of date for the same reason. Their frames are dropped, so that
 * xdebug_sync_stack() adds them again once that code continues.
 */
void xdebug_rebuild_stack(void)
{
	zend_execute_data *call;
	size_t             count = 0;

	if (!EG(active_fiber)) {
		xdebug_vector_empty(XG_BASE(stack));
	} else if (has_frame_for_fiber(XG_BASE(stack))) {
		truncate_stack(XG_BASE(stack), 1);
	} else {
		zend_string *fiber_key = create_key_for_fiber(EG(current_fiber_context));

		xdebug_vector_empty(XG_BASE(stack));
		add_fiber_main(fiber_key);
		zend_string_release(fiber_key);
	}

	for (call = EG(current_execute_data); call && !is_bottom_of_fiber(call); call = call->prev_execute_data) {
		if (call->func) {
			count++;
		}
	}
	add_stack_frames_for_running_calls(EG(current_execute_data), count, false);

	XG_BASE(stack_needs_sync) = !xdebug_frankenphp_in_use();
	if (XG_BASE(stack_needs_sync)) {
		xdebug_hash_apply(XG_BASE(fiber_stacks), NULL, drop_frames_of_other_stack);
	}
}

/*
 * An internal function, such as array_map(), can call the same function many
 * times, and nothing that the engine links a call to tells these calls apart.
 * The same goes for destructors that one statement runs. But each call starts
 * at the beginning, so a call that has not got past its first statement is not
 * the one that did so before.
 *
 * The one thing that looks the same is a 'goto' back to a label at the very
 * start of the function. Its frame is then replaced, which only means that a
 * 'step_out' stops there.
 */
static bool is_later_call(function_stack_entry *fse, zend_execute_data *execute_data)
{
	return
		fse->first_statement && fse->first_statement_done &&
		!is_past_first_statement(fse->first_statement, execute_data);
}

static bool frame_is_for_call(function_stack_entry *fse, zend_execute_data *execute_data)
{
	return
		fse->op_array == &(execute_data->func->op_array) &&
		fse->execute_data == execute_data->prev_execute_data &&
		/* Tells two calls in the same statement apart */
		fse->call_opline == find_call_opline(execute_data) &&
		!is_later_call(fse, execute_data);
}

/* Keeps the outermost 'count' frames, of which the last one is for this call */
static void keep_frames_up_to_call(size_t count, zend_execute_data *execute_data)
{
	function_stack_entry *fse;

	truncate_stack(XG_BASE(stack), count);

	fse = XDEBUG_VECTOR_TAIL(XG_BASE(stack));
	if (fse->first_statement && is_past_first_statement(fse->first_statement, execute_data)) {
		fse->first_statement_done = true;
	}
}

/* Removes the frames above the one for this call, which are for calls that have
 * returned. Changes nothing, and returns false, if this call has no frame. */
static bool drop_frames_above_call(zend_execute_data *execute_data)
{
	size_t count = XDEBUG_VECTOR_COUNT(XG_BASE(stack));

	while (count > 0 && !frame_is_for_call(xdebug_vector_element_get(XG_BASE(stack), count - 1), execute_data)) {
		count--;
	}

	if (count == 0) {
		return false;
	}

	keep_frames_up_to_call(count, execute_data);

	return true;
}

#define NEAREST_CALLS 8

/*
 * Does the same as drop_frames_above_call(), for the innermost one of the
 * nearest calls that has a frame. Returns false if none of them has one.
 * 'missing' is set to the number of calls that were found to have no frame.
 *
 * There are rarely more than a few calls without a frame, as each statement
 * adds them. Looking for all of these at once, from the top of the stack, only
 * passes frames that are then dropped. Looking for one call at a time would
 * go through the whole stack for each new call, which takes far too long in a
 * deep recursion.
 */
static bool drop_frames_above_nearest_calls(zend_execute_data *execute_data, size_t *missing)
{
	zend_execute_data *calls[NEAREST_CALLS];
	zend_execute_data *call;
	size_t             call_count = 0;
	size_t             count;
	size_t             i;

	for (call = execute_data; call && call_count < NEAREST_CALLS; call = call->prev_execute_data) {
		if (call->func) {
			calls[call_count++] = call;
		}
		if (is_bottom_of_fiber(call)) {
			break;
		}
	}

	for (count = XDEBUG_VECTOR_COUNT(XG_BASE(stack)); count > 0; count--) {
		function_stack_entry *fse = xdebug_vector_element_get(XG_BASE(stack), count - 1);

		for (i = 0; i < call_count; i++) {
			if (frame_is_for_call(fse, calls[i])) {
				keep_frames_up_to_call(count, calls[i]);
				*missing = i;
				return true;
			}
		}
	}

	*missing = call_count;
	return false;
}

/*
 * Makes the stack match the calls that are running, with 'execute_data' as the
 * innermost one: drops the frames of calls that have returned, and adds the
 * missing ones. Frames of calls that are still running are kept as they are,
 * since stepping compares their level and function number.
 *
 * Only needed while XG_BASE(stack_needs_sync) is set.
 */
void xdebug_sync_stack(zend_execute_data *execute_data)
{
	zend_execute_data *call;
	size_t             nearest_missing;
	size_t             missing = 0;

	/* Code that runs for the IDE, to evaluate something or to show a variable,
	 * runs on top of the stack that the IDE is looking at, which has to be
	 * there unchanged afterwards */
	if (!XG_BASE(stack) || !XG_BASE(observer_active) || !XG_DBG(breakpoints_allowed) || XG_BASE(stack_sync_paused)) {
		return;
	}

	if (drop_frames_above_nearest_calls(execute_data, &nearest_missing)) {
		add_stack_frames_for_running_calls(execute_data, nearest_missing, true);
		return;
	}

	/* Find the innermost call that has a frame, among the ones further out */
	for (call = execute_data; call; call = call->prev_execute_data) {
		if (!call->func) {
			continue;
		}
		if (missing >= nearest_missing && drop_frames_above_call(call)) {
			break;
		}
		if (is_bottom_of_fiber(call) && has_frame_for_fiber(XG_BASE(stack))) {
			truncate_stack(XG_BASE(stack), 1);
			break;
		}
		missing++;
	}

	/* None of the recorded calls is still running */
	if (!call) {
		xdebug_vector_empty(XG_BASE(stack));
	}

	add_stack_frames_for_running_calls(execute_data, missing, true);
}

/* For the statement handler, which runs once for each statement of a call */
void xdebug_sync_stack_at_statement(zend_execute_data *execute_data)
{
	function_stack_entry *fse;

	xdebug_sync_stack(execute_data);

	fse = XG_BASE(stack) ? XDEBUG_VECTOR_TAIL(XG_BASE(stack)) : NULL;
	if (fse && frame_is_for_call(fse, execute_data)) {
		fse->first_statement_done = true;
	}
}

/** Function interceptors and dispatchers to modules ***********************/

/* The begin handlers do nothing when the observer is inactive at call entry,
 * but the observer can be switched on part-way through that call: FrankenPHP
 * arms it per request inside the worker loop, xdebug_break() and
 * xdebug_connect_to_client() attach mid-request, and the control socket can
 * attach from outside at any point. The end handler then runs for a call
 * whose frame was never pushed, and popping there would discard the caller's
 * frame instead. Both begin handlers stamp the frame with the calling
 * execute_data, so the end handlers can tell whether the frame on top of the
 * stack is really theirs.
 *
 * This is the return path of every function call, but only of calls the
 * engine has installed our handlers on — which happens when a debug session
 * is active, or on FrankenPHP. Requests with no debugger never reach it. */
static bool xdebug_frame_belongs_to_call(function_stack_entry *fse, zend_execute_data *execute_data)
{
	if (XDEBUG_VECTOR_COUNT(XG_BASE(stack)) == 0 || !fse) {
		return false;
	}

	return fse->execute_data == execute_data->prev_execute_data;
}

static void xdebug_execute_user_code_begin(zend_execute_data *execute_data)
{
	zend_op_array     *op_array = &(execute_data->func->op_array);

	function_stack_entry *fse;

	/* For PHP 7, we need to reset the opline to the start, so that all opcode
	 * handlers are being hit. But not for generators, as that would make an
	 * endless loop. TODO: Fix RECV handling with generators. */
	if (!(EX(func)->op_array.fn_flags & ZEND_ACC_GENERATOR)) {
		EX(opline) = EX(func)->op_array.opcodes;
	}

	/* An empty stack means below that this is the first call of the request. But
	 * xdebug_rebuild_stack() also drops the frames of the main program when it
	 * runs in a fiber, so these have to be added again first. */
	if (UNEXPECTED(XG_BASE(stack_needs_sync)) && XDEBUG_VECTOR_COUNT(XG_BASE(stack)) == 0) {
		xdebug_sync_stack(execute_data->prev_execute_data);
	}

	if (XG_BASE(in_execution) && XDEBUG_VECTOR_COUNT(XG_BASE(stack)) == 0 && ((EG(flags) & EG_FLAGS_IN_SHUTDOWN) == 0)) {
		xdebug_debugger_set_program_name(op_array->filename);
		xdebug_debug_init_if_requested_at_startup();

		/* After first-call init, deactivate observer if no debugger connected */
		if (!xdebug_is_debug_connection_active()) {
			if (!XINI_DBG(on_demand_debugging_enabled)) {
				XG_BASE(observer_active) = 0;
				return;
			}
		}
	}

	/* Also after the above, as a session that starts there adds a frame for
	 * this call */
	if (UNEXPECTED(XG_BASE(stack_needs_sync))) {
		xdebug_sync_stack(execute_data->prev_execute_data);
	}

	fse = xdebug_add_stack_frame(execute_data, op_array, XDEBUG_USER_DEFINED);
	fse->function.internal = 0;

	/* A hack to make __call work. The function *is* user defined after all. */
	if (fse && xdebug_vector_element_is_valid(XG_BASE(stack), fse - 1) && fse->function.function && zend_string_equals_literal(fse->function.function, "__call")) {
		(fse - 1)->user_defined = XDEBUG_USER_DEFINED;
	}

#if HAVE_XDEBUG_CONTROL_SOCKET_SUPPORT
	xdebug_control_socket_dispatch();
#endif

	link_frame_to_call(fse, execute_data);

	/* If we're in an eval, we need to create an ID for it. */
	if (fse->function.type == XFUNC_EVAL) {
		xdebug_debugger_register_eval(fse);
	}

	/* Check for entry breakpoints */
	xdebug_debugger_handle_breakpoints(fse, XDEBUG_BREAKPOINT_TYPE_CALL|XDEBUG_BREAKPOINT_TYPE_EXTERNAL, NULL);

}

static void xdebug_execute_user_code_end(zend_execute_data *execute_data, zval *retval)
{
	zend_op_array        *op_array = &(execute_data->func->op_array);
	function_stack_entry *fse;
	zval *return_value = NULL;

	if (UNEXPECTED(XG_BASE(stack_needs_sync))) {
		drop_frames_above_call(execute_data);
	}

	fse = XDEBUG_VECTOR_TAIL(XG_BASE(stack));

	if (!xdebug_frame_belongs_to_call(fse, execute_data)) {
		return;
	}

	if (!fse->is_trampoline && retval && !(op_array->fn_flags & ZEND_ACC_GENERATOR)) {
		return_value = execute_data->return_value;
	}

	/* Check for return breakpoints */
	xdebug_debugger_handle_breakpoints(fse, XDEBUG_BREAKPOINT_TYPE_RETURN|XDEBUG_BREAKPOINT_TYPE_EXTERNAL, return_value);

	if (XG_BASE(stack)) {
		xdebug_vector_pop(XG_BASE(stack));
	}
}

static bool should_run_user_handler(zend_execute_data *execute_data)
{
	zend_op_array     *op_array = &(execute_data->func->op_array);
	zend_execute_data *prev_edata = execute_data->prev_execute_data;

	if (!ZEND_USER_CODE(op_array->type)) {
		return false;
	}

	/* If we're evaluating for the debugger's eval capability, just bail out */
	if (op_array && ZEND_USER_CODE(op_array->type) && op_array->filename && op_array->filename && strcmp("xdebug://debug-eval", STR_NAME_VAL(op_array->filename)) == 0) {
		return false;
	}

	/* if we're in a ZEND_EXT_STMT, we ignore this function call as it's likely
	   that it's just being called to check for breakpoints with conditions */
	if (prev_edata && prev_edata->func && ZEND_USER_CODE(prev_edata->func->type) && prev_edata->opline && prev_edata->opline->opcode == ZEND_EXT_STMT) {
		return false;
	}

	if (execute_data->func->type == ZEND_EVAL_CODE)
	{
		return false;
	}

	return true;
}

static bool should_run_user_handler_wrapper(zend_execute_data *execute_data)
{
	/* If the stack vector hasn't been initialised yet, we should abort immediately */
	if (!XG_BASE(stack)) {
		return false;
	}

	return !should_run_user_handler(execute_data);
}

/* We still need this to do "include", "require", and "eval" */
static void xdebug_execute_ex(zend_execute_data *execute_data)
{
	bool run_user_handler = should_run_user_handler_wrapper(execute_data);

	if (run_user_handler) {
		xdebug_execute_user_code_begin(execute_data);
	}

	xdebug_old_execute_ex(execute_data);

	if (run_user_handler) {
		xdebug_execute_user_code_end(execute_data, execute_data->return_value);
	}
}

static int check_soap_call(function_stack_entry *fse, zend_execute_data *execute_data)
{
	if (
		fse->function.object_class &&
		Z_OBJ(EX(This)) &&
		Z_TYPE(EX(This)) == IS_OBJECT &&
		(zend_hash_str_find_ptr(&module_registry, "soap", sizeof("soap") - 1) != NULL)
	) {
		zend_class_entry *soap_server_ce, *soap_client_ce;

		soap_server_ce = zend_hash_str_find_ptr(CG(class_table), "soapserver", 10);
		soap_client_ce = zend_hash_str_find_ptr(CG(class_table), "soapclient", 10);

		if (!soap_server_ce || !soap_client_ce) {
			return 0;
		}

		if (
			(instanceof_function(Z_OBJCE(EX(This)), soap_server_ce)) ||
			(instanceof_function(Z_OBJCE(EX(This)), soap_client_ce))
		) {
			return 1;
		}
	}
	return 0;
}

static bool should_run_internal_handler(zend_execute_data *execute_data)
{
	/* If the stack vector hasn't been initialised yet, we should abort immediately */
	if (!XG_BASE(stack)) {
		return false;
	}

	if (!execute_data || !execute_data->func || ZEND_USER_CODE(execute_data->func->type)) {
		return false;
	}

	return true;
}

static void xdebug_execute_internal_begin(zend_execute_data *execute_data)
{
	function_stack_entry *fse;

	if (UNEXPECTED(XG_BASE(stack_needs_sync))) {
		xdebug_sync_stack(execute_data->prev_execute_data);
	}

	fse = xdebug_add_stack_frame(execute_data, &execute_data->func->op_array, XDEBUG_BUILT_IN);
	fse->function.internal = 1;

	link_frame_to_call(fse, execute_data);

	/* Check for entry breakpoints */
	xdebug_debugger_handle_breakpoints(fse, XDEBUG_BREAKPOINT_TYPE_CALL, NULL);

	/* Check for SOAP */
	if (check_soap_call(fse, execute_data)) {
		fse->soap_error_cb = zend_error_cb;
		xdebug_base_use_original_error_cb();
	}

}

static void xdebug_execute_internal_end(zend_execute_data *execute_data, zval *return_value)
{
	function_stack_entry *fse;

	if (UNEXPECTED(XG_BASE(stack_needs_sync))) {
		drop_frames_above_call(execute_data);
	}

	/* Re-acquire the tail as nested calls through
	 * nested calls might have reallocated the vector */
	fse = XDEBUG_VECTOR_TAIL(XG_BASE(stack));

	if (!xdebug_frame_belongs_to_call(fse, execute_data)) {
		return;
	}

	/* Restore SOAP situation if needed */
	if (fse->soap_error_cb) {
		zend_error_cb = fse->soap_error_cb;
	}

	/* Check for return breakpoints */
	xdebug_debugger_handle_breakpoints(fse, XDEBUG_BREAKPOINT_TYPE_RETURN, return_value);

	if (XG_BASE(stack)) {
		xdebug_vector_pop(XG_BASE(stack));
	}
}


static void xdebug_execute_begin(zend_execute_data *execute_data)
{
	/* Fast path: skip all work when no debug session is active, unless it is
	 * still to be decided whether this FrankenPHP worker request gets one */
	if (EXPECTED(!XG_BASE(observer_active)) && EXPECTED(!xdebug_frankenphp_reinit_pending())) {
		return;
	}

	/* If the stack vector hasn't been initialised yet, we should abort immediately */
	if (!XG_BASE(stack)) {
		return;
	}

	/* First call of a FrankenPHP worker request: decide whether to debug it */
	if (UNEXPECTED(xdebug_frankenphp_reinit_pending()) && !xdebug_frankenphp_request_reinit(execute_data)) {
		return;
	}

	if (should_run_user_handler(execute_data)) {
		xdebug_execute_user_code_begin(execute_data);
	}
	if (should_run_internal_handler(execute_data)) {
		xdebug_execute_internal_begin(execute_data);
	}
}

static void xdebug_execute_end(zend_execute_data *execute_data, zval *retval)
{
	/* Fast path: skip all work when no debug session is active */
	if (EXPECTED(!XG_BASE(observer_active))) {
		return;
	}

	/* If the stack vector hasn't been initialised yet, we should abort immediately */
	if (!XG_BASE(stack)) {
		return;
	}

	if (should_run_user_handler(execute_data)) {
		xdebug_execute_user_code_end(execute_data, retval);
	}
	if (should_run_internal_handler(execute_data)) {
		xdebug_execute_internal_end(execute_data, retval);
	}
}

static zend_observer_fcall_handlers xdebug_observer_init(zend_execute_data *execute_data)
{
	/* The engine caches this decision per zend_function, so declining here
	 * keeps our handlers away from that function for as long as the
	 * function lives. That is what we want everywhere except FrankenPHP:
	 * a request without a debug session costs nothing at all, and the next
	 * request recompiles anyway. FrankenPHP worker mode reuses op_arrays
	 * across requests within one process, so declining once would blacklist
	 * the function for the rest of the worker's life — including for later
	 * requests that do carry a trigger. Install unconditionally there and
	 * let the handlers fast-path on !observer_active. */
	if (!XG_BASE(observer_active) && !xdebug_frankenphp_in_use()) {
		return (zend_observer_fcall_handlers){NULL, NULL};
	}

	return (zend_observer_fcall_handlers){xdebug_execute_begin, xdebug_execute_end};
}
/***************************************************************************/

static void xdebug_base_overloaded_functions_setup(void)
{
	zend_function *orig;

	/* Override set_time_limit with our own function to prevent timing out while debugging */
	orig = zend_hash_str_find_ptr(CG(function_table), "set_time_limit", sizeof("set_time_limit") - 1);
	if (orig) {
		orig_set_time_limit_func = orig->internal_function.handler;
		orig->internal_function.handler = zif_xdebug_set_time_limit;
	}

	/* Override error_reporting with our own function, to be able to give right answer during DBGp's
	 * 'eval' commands */
	orig = zend_hash_str_find_ptr(CG(function_table), "error_reporting", sizeof("error_reporting") - 1);
	if (orig) {
		orig_error_reporting_func = orig->internal_function.handler;
		orig->internal_function.handler = zif_xdebug_error_reporting;
	}

	orig = zend_hash_str_find_ptr(CG(function_table), "pcntl_exec", sizeof("pcntl_exec") - 1);
	if (orig) {
		orig_pcntl_exec_func = orig->internal_function.handler;
		orig->internal_function.handler = zif_xdebug_pcntl_exec;
	}

	/* Override pcntl_fork with our own function to be able
	 * to start the debugger for the forked process */
	orig = zend_hash_str_find_ptr(CG(function_table), "pcntl_fork", sizeof("pcntl_fork") - 1);
	if (orig) {
		orig_pcntl_fork_func = orig->internal_function.handler;
		orig->internal_function.handler = zif_xdebug_pcntl_fork;
	}

	orig = zend_hash_str_find_ptr(CG(function_table), "exit", sizeof("exit") - 1);
	if (orig) {
		orig_exit_func = orig->internal_function.handler;
		orig->internal_function.handler = zif_xdebug_exit;
	}
}

static int xdebug_closure_serialize_deny_wrapper(zval *object, unsigned char **buffer, size_t *buf_len, zend_serialize_data *data)
{
	zend_class_entry *ce = Z_OBJCE_P(object);

	if (!XG_BASE(in_var_serialisation)) {
		zend_throw_exception_ex(NULL, 0, "Serialization of '%s' is not allowed", STR_NAME_VAL(ce->name));
	}
	return FAILURE;
}

/** Handling fibers ********************************************************/
static struct xdebug_fiber_entry* xdebug_fiber_entry_ctor(xdebug_vector *stack)
{
	struct xdebug_fiber_entry *tmp = xdmalloc(sizeof(struct xdebug_fiber_entry));

	tmp->stack = stack;

	return tmp;
}

static void xdebug_fiber_entry_dtor(void *ptr)
{
	struct xdebug_fiber_entry *entry = (struct xdebug_fiber_entry *) ptr;
	xdebug_vector_destroy(entry->stack);
	xdfree(entry);
}

static zend_string *create_key_for_fiber(zend_fiber_context *fiber)
{
	return zend_strpprintf(0, "{fiber:%0" PRIXPTR "}", ((uintptr_t) fiber));
}

static void add_fiber_main(zend_string *fiber_key)
{
	function_stack_entry *tmp = (function_stack_entry*) xdebug_vector_push(XG_BASE(stack));

	tmp->level        = XDEBUG_VECTOR_COUNT(XG_BASE(stack));
	tmp->user_defined = XDEBUG_BUILT_IN;
	tmp->function.type = XFUNC_FIBER;
	tmp->function.object_class = NULL;
	tmp->function.scope_class = NULL;
	tmp->function.function = zend_string_copy(fiber_key);
	tmp->filename = zend_string_copy(zend_get_executed_filename_ex());
	tmp->lineno = zend_get_executed_lineno();

	tmp->prev_memory = XG_BASE(prev_memory);
	tmp->memory = zend_memory_usage(0);
	XG_BASE(prev_memory) = tmp->memory;

	tmp->nanotime = xdebug_get_nanotime();
}

static xdebug_vector* create_stack_for_fiber(zend_string *fiber_key, zend_fiber_context *fiber)
{
	xdebug_vector             *tmp_stack = xdebug_vector_alloc(sizeof(function_stack_entry), function_stack_entry_dtor);
	struct xdebug_fiber_entry *entry     = xdebug_fiber_entry_ctor(tmp_stack);

	xdebug_hash_add(XG_BASE(fiber_stacks), ZSTR_VAL(fiber_key), ZSTR_LEN(fiber_key), entry);

	return tmp_stack;
}

static void remove_stack_for_fiber(zend_string *fiber_key, zend_fiber_context *fiber)
{
	xdebug_hash_delete(XG_BASE(fiber_stacks), ZSTR_VAL(fiber_key), ZSTR_LEN(fiber_key));
}

static xdebug_vector *find_stack_for_fiber(zend_string *fiber_key, zend_fiber_context *fiber)
{
	struct xdebug_fiber_entry *entry = NULL;

	xdebug_hash_find(XG_BASE(fiber_stacks), ZSTR_VAL(fiber_key), ZSTR_LEN(fiber_key), (void*) &entry);

	return entry->stack;
}

static void xdebug_fiber_switch_observer(zend_fiber_context *from, zend_fiber_context *to)
{
	xdebug_vector *current_stack;
	zend_string   *to_key = create_key_for_fiber(to);

	if (from->status == ZEND_FIBER_STATUS_DEAD) {
		zend_string *from_key = create_key_for_fiber(from);

		if (XG_DBG(context).next_stack == find_stack_for_fiber(from_key, from)) {
			XG_DBG(context).next_stack = NULL;
		}

		remove_stack_for_fiber(from_key, from);

		zend_string_release(from_key);
	}
	if (to->status == ZEND_FIBER_STATUS_INIT) {
		current_stack = create_stack_for_fiber(to_key, to);
	} else {
		current_stack = find_stack_for_fiber(to_key, to);
	}
	XG_BASE(stack) = current_stack;

	if (to->status == ZEND_FIBER_STATUS_INIT) {
		add_fiber_main(to_key);
	}

	zend_string_release(to_key);
}
/***************************************************************************/


void xdebug_base_minit(INIT_FUNC_ARGS)
{
	/* Record Zend and Xdebug error callbacks, the actual setting is done in
	 * base on RINIT */
	xdebug_old_error_cb = zend_error_cb;
	xdebug_new_error_cb = xdebug_error_cb;

	/* User Code + Internal Functions via Observer API */
	zend_observer_fcall_register(xdebug_observer_init);
	xdebug_old_execute_ex = zend_execute_ex;

	XG_BASE(error_reporting_override) = 0;
	XG_BASE(error_reporting_overridden) = 0;

	zend_observer_fiber_switch_register(xdebug_fiber_switch_observer);

	XG_BASE(private_tmp) = NULL;
#ifdef __linux__
	xdebug_read_systemd_private_tmp_directory(&XG_BASE(private_tmp));
#endif

#if HAVE_XDEBUG_CONTROL_SOCKET_SUPPORT
	XG_BASE(control_socket_path) = NULL;
# ifdef __linux__
	XG_BASE(control_socket_fd) = 0;
	XG_BASE(control_socket_last_trigger) = 0;
# elif WIN32
	XG_BASE(control_socket_h) = 0;
	XG_BASE(control_socket_last_trigger) = 0;
# endif
#endif
	xdebug_base_overloaded_functions_setup();
}

void xdebug_base_mshutdown(void)
{
	/* Reset compile, function and error callbacks */
	zend_compile_file = old_compile_file;
	zend_error_cb = xdebug_old_error_cb;
	zend_execute_ex = xdebug_old_execute_ex;

#ifdef __linux__
	if (XG_BASE(private_tmp)) {
		xdfree(XG_BASE(private_tmp));
	}
#endif
}

void xdebug_base_post_startup(void)
{
	old_compile_file = zend_compile_file;
	zend_compile_file = xdebug_compile_file;
}

void xdebug_base_rinit(void)
{
	XG_BASE(statement_handler_enabled) = true;
	XG_BASE(observer_active) = true;
	XG_BASE(stack_needs_sync) = false;
	XG_BASE(stack_sync_paused) = false;
	XG_BASE(opcache_disabled_for_request) = false;

	{
		zend_string *fiber_key = create_key_for_fiber(EG(main_fiber_context));

		XG_BASE(fiber_stacks) = xdebug_hash_alloc(64, xdebug_fiber_entry_dtor);
		XG_BASE(stack) = create_stack_for_fiber(fiber_key, EG(main_fiber_context));

		zend_string_release(fiber_key);
	}
	XG_BASE(in_debug_info) = 0;
	XG_BASE(prev_memory)   = 0;
	XG_BASE(function_count) = -1;
	XG_BASE(last_eval_statement) = NULL;
	XG_BASE(last_exception_trace) = NULL;

	/* Initialize start time */
	XG_BASE(start_nanotime) = xdebug_get_nanotime();

	XG_BASE(in_var_serialisation) = 0;
	zend_ce_closure->serialize = xdebug_closure_serialize_deny_wrapper;

#if HAVE_XDEBUG_CONTROL_SOCKET_SUPPORT
	/* Set-up Control Socket */

# if HAVE_XDEBUG_CLOCK_GETTIME
	/* Check whether we have a broken TSC clock, and adjust if needed */
	if (!XG_BASE(working_tsc_clock)) {
		if (XINI_BASE(control_socket_granularity) == XDEBUG_CONTROL_SOCKET_DEFAULT) {
			xdebug_log_ex(XLOG_CHAN_CONFIG, XLOG_WARN, "TSC-NO", "Not setting up control socket with default value due to unavailable 'tsc' clock");
			XINI_BASE(control_socket_granularity) = XDEBUG_CONTROL_SOCKET_OFF;
		}
		if (XINI_BASE(control_socket_granularity) == XDEBUG_CONTROL_SOCKET_TIME) {
			xdebug_log_ex(XLOG_CHAN_CONFIG, XLOG_WARN, "TSC-INFREQ", "Due to unavailable TSC clock, setting poll granularity to 100ms instead of 25ms");
			XINI_BASE(control_socket_threshold_ms) = 100;
		}
	}
# endif
#endif

#if HAVE_XDEBUG_CONTROL_SOCKET_SUPPORT
	if (XINI_BASE(control_socket_granularity) != XDEBUG_CONTROL_SOCKET_OFF) {
		xdebug_control_socket_setup();
	}
#endif

	/* Signal that we're in a request now */
	XG_BASE(in_execution) = 1;

	/* Observer starts active to allow first-call debug init check */
	XG_BASE(observer_active) = 1;

	/* Warn about Private Temp Directory */
	if (XG_BASE(private_tmp)) {
		xdebug_log_ex(XLOG_CHAN_CONFIG, XLOG_INFO, "PRIVTMP", "Systemd Private Temp Directory is enabled (%s)", XG_BASE(private_tmp));
	}
}

void xdebug_base_rinit_if_enabled(void)
{
	CG(compiler_options) = CG(compiler_options) | ZEND_COMPILE_EXTENDED_STMT;
	if (!xdebug_opcache_shared_is_effective()) {
		XG_BASE(opcache_disabled_for_request) = xdebug_disable_opcache_for_request();
	} else {
		XG_BASE(opcache_disabled_for_request) = false;
	}
	EG(no_extensions) = 0;
	zend_execute_ex = xdebug_execute_ex;

	/* Hack: We check for a soap header here, if that's existing, we don't use
	 * Xdebug's error handler to keep soap fault from fucking up. */
	if (xdebug_lib_find_in_track_vars(TRACK_VARS_SERVER, "HTTP_SOAPACTION", sizeof("HTTP_SOAPACTION") - 1) == NULL) {
		xdebug_base_use_xdebug_error_cb();
		xdebug_base_use_xdebug_throw_exception_hook();
	}
}

void xdebug_base_post_deactivate(void)
{
	xdebug_hash_destroy(XG_BASE(fiber_stacks));
	XG_BASE(fiber_stacks) = NULL;
	XG_BASE(stack) = NULL;

	XG_BASE(in_debug_info)    = 0;

	if (XG_BASE(last_eval_statement)) {
		zend_string_release(XG_BASE(last_eval_statement));
		XG_BASE(last_eval_statement) = NULL;
	}
	if (XG_BASE(last_exception_trace)) {
		xdfree(XG_BASE(last_exception_trace));
		XG_BASE(last_exception_trace) = NULL;
	}

#if HAVE_XDEBUG_CONTROL_SOCKET_SUPPORT
	/* Close Down Control Socket */
	xdebug_control_socket_teardown();
#endif
}

void xdebug_base_rshutdown(void)
{
	/* Signal that we're no longer in a request */
	XG_BASE(in_execution) = 0;
}

/* Error callback for formatting stack traces */
static void xdebug_error_cb(int orig_type, zend_string *error_filename, const unsigned int error_lineno, zend_string *message)
{
	int type                        = orig_type & E_ALL;
	char *error_type_str            = xdebug_error_type(type);

	xdebug_debugger_error_cb(error_filename, error_lineno, type, error_type_str, ZSTR_VAL(message));

	xdfree(error_type_str);

	xdebug_old_error_cb(orig_type, error_filename, error_lineno, message);
}

void xdebug_base_use_original_error_cb(void)
{
	zend_error_cb = xdebug_old_error_cb;
}

void xdebug_base_use_xdebug_error_cb(void)
{
	zend_error_cb = xdebug_new_error_cb;
}

static void xdebug_throw_exception_hook(zend_object *exception)
{
	zval *code, *message, *file, *line;
	zend_class_entry *exception_ce;
	char *code_str = NULL;
	zval dummy;

	if (!exception) {
		return;
	}

	if (zend_is_unwind_exit(exception)) {
		return;
	}

	if (zend_is_graceful_exit(exception)) {
		return;
	}

	exception_ce = exception->ce;

	code =    zend_read_property(exception_ce, exception, "code",    sizeof("code")-1,    0, &dummy);
	message = zend_read_property(exception_ce, exception, "message", sizeof("message")-1, 0, &dummy);
	file =    zend_read_property(exception_ce, exception, "file",    sizeof("file")-1,    0, &dummy);
	line =    zend_read_property(exception_ce, exception, "line",    sizeof("line")-1,    0, &dummy);

	if (Z_TYPE_P(code) == IS_LONG) {
		if (Z_LVAL_P(code) != 0) {
			code_str = xdebug_sprintf("%lu", Z_LVAL_P(code));
		}
	} else if (Z_TYPE_P(code) != IS_STRING) {
		code_str = xdstrdup("");
	}

	if (Z_TYPE_P(message) != IS_STRING) {
		message = NULL;
	}

	convert_to_string_ex(file);
	convert_to_long_ex(line);

	xdebug_debugger_throw_exception_hook(exception, file, line, code, code_str, message);

	/* Free code_str if necessary */
	if (code_str) {
		xdfree(code_str);
	}
}

void xdebug_base_use_xdebug_throw_exception_hook(void)
{
	zend_throw_exception_hook = xdebug_throw_exception_hook;
}

/* {{{ proto void xdebug_set_time_limit(void)
   Dummy function to prevent time limit from being set within the script */
PHP_FUNCTION(xdebug_set_time_limit)
{
	if (!xdebug_is_debug_connection_active()) {
		orig_set_time_limit_func(INTERNAL_FUNCTION_PARAM_PASSTHRU);
		return;
	}

	RETURN_FALSE;
}
/* }}} */

/* {{{ proto int xdebug_error_reporting(void)
   Dummy function to return original error reporting level when 'eval' has turned it into 0 */
PHP_FUNCTION(xdebug_error_reporting)
{
	if (ZEND_NUM_ARGS() == 0 && XG_BASE(error_reporting_overridden) && xdebug_is_debug_connection_active()) {
		RETURN_LONG(XG_BASE(error_reporting_override));
	}
	orig_error_reporting_func(INTERNAL_FUNCTION_PARAM_PASSTHRU);
}
/* }}} */

/* {{{ proto void xdebug_pcntl_exec(void)
   Dummy function for pcntl_exec interception */
PHP_FUNCTION(xdebug_pcntl_exec)
{

	orig_pcntl_exec_func(INTERNAL_FUNCTION_PARAM_PASSTHRU);
}
/* }}} */

/* {{{ proto void xdebug_exit(void)
   Dummy function for exit interception */
PHP_FUNCTION(xdebug_exit)
{
	orig_exit_func(INTERNAL_FUNCTION_PARAM_PASSTHRU);

}
/* }}} */

/* {{{ proto int xdebug_pcntl_fork(void)
   Dummy function to set a new connection when forking a process */
PHP_FUNCTION(xdebug_pcntl_fork)
{
	orig_pcntl_fork_func(INTERNAL_FUNCTION_PARAM_PASSTHRU);

	/* pcntl_fork() returns 0 in the child, the child's PID in the parent and
	 * -1 on failure: only the child needs a session of its own */
	if (Z_TYPE_P(return_value) == IS_LONG && Z_LVAL_P(return_value) == 0) {
		xdebug_debugger_restart_in_forked_child();
	}
}
/* }}} */
