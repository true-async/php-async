/*
+----------------------------------------------------------------------+
  | Copyright (c) The PHP Group                                          |
  +----------------------------------------------------------------------+
  | This source file is subject to version 3.01 of the PHP license,      |
  | that is bundled with this package in the file LICENSE, and is        |
  | available through the world-wide-web at the following url:           |
  | https://www.php.net/license/3_01.txt                                 |
  | If you did not receive a copy of the PHP license and are unable to   |
  | obtain it through the world-wide-web, please send a note to          |
  | license@php.net so we can mail you a copy immediately.               |
  +----------------------------------------------------------------------+
  | Author: Edmond                                                       |
  +----------------------------------------------------------------------+
*/
#include "php_async.h"
#include "exceptions.h"

#include <zend_API.h>
#include <zend_exceptions.h>
#include "php.h"

#include "exceptions_arginfo.h"
#include "zend_common.h"
#include "zend_smart_str.h"

zend_class_entry *async_ce_async_exception = NULL;
zend_class_entry *async_ce_cancellation_exception = NULL;
zend_class_entry *async_ce_operation_cancelled_exception = NULL;
zend_class_entry *async_ce_input_output_exception = NULL;
zend_class_entry *async_ce_timeout_exception = NULL;
zend_class_entry *async_ce_poll_exception = NULL;
zend_class_entry *async_ce_dns_exception = NULL;
zend_class_entry *async_ce_deadlock_error = NULL;
zend_class_entry *async_ce_composite_exception = NULL;
zend_class_entry *async_ce_service_unavailable_exception = NULL;

PHP_METHOD(Async_CompositeException, addException)
{
	zval *exception;

	ZEND_PARSE_PARAMETERS_START(1, 1)
	Z_PARAM_OBJECT_OF_CLASS(exception, zend_ce_throwable)
	ZEND_PARSE_PARAMETERS_END();

	zval *object = ZEND_THIS;
	/* The PHP parameter binding lends us a borrowed reference — the caller
	 * still owns it — so pass transfer=false and let the helper ADDREF. */
	async_composite_exception_add_exception(Z_OBJ_P(object), Z_OBJ_P(exception), false);
}

PHP_METHOD(Async_CompositeException, getExceptions)
{
	ZEND_PARSE_PARAMETERS_NONE();

	zval *object = ZEND_THIS;
	/* silent=1 so an uninitialised typed property returns UNDEF instead of
	 * throwing — an empty composite should read back as `[]`, not a fatal. */
	zval *exceptions_prop = zend_read_property(
			async_ce_composite_exception, Z_OBJ_P(object), "exceptions", sizeof("exceptions") - 1, 1, NULL);

	if (exceptions_prop != NULL && Z_TYPE_P(exceptions_prop) == IS_ARRAY) {
		RETURN_ZVAL(exceptions_prop, 1, 0);
	} else {
		array_init(return_value);
	}
}

void async_register_exceptions_ce(void)
{
	async_ce_async_exception = register_class_Async_AsyncException(zend_ce_exception);
	async_ce_cancellation_exception = register_class_Async_AsyncCancellation(zend_ce_cancellation);
	async_ce_operation_cancelled_exception =
			register_class_Async_OperationCanceledException(async_ce_cancellation_exception);
	async_ce_input_output_exception = register_class_Async_InputOutputException(zend_ce_exception);
	async_ce_timeout_exception = register_class_Async_TimeoutException(zend_ce_exception);
	async_ce_poll_exception = register_class_Async_PollException(zend_ce_exception);
	async_ce_dns_exception = register_class_Async_DnsException(zend_ce_exception);
	async_ce_deadlock_error = register_class_Async_DeadlockError(zend_ce_error);
	async_ce_composite_exception = register_class_Async_CompositeException(zend_ce_exception);
	async_ce_service_unavailable_exception = register_class_Async_ServiceUnavailableException(async_ce_async_exception);
}

PHP_ASYNC_API zend_object *async_new_exception(zend_class_entry *exception_ce, const char *format, ...)
{
	zval exception, message_val;

	/* shutdown_executor() frees the object store and clears EG(active) before
	 * zend_deactivate() stops the reactor, so object_init_ex would write into a
	 * NULL bucket table. */
	if (UNEXPECTED(!EG(active))) {
		return NULL;
	}

	if (!exception_ce) {
		exception_ce = zend_ce_exception;
	}

	ZEND_ASSERT(instanceof_function(exception_ce, zend_ce_throwable) && "Exceptions must implement Throwable");

	/* A cancellation lives as long as the coroutine it ended. Arguments in its trace would keep what the coroutine was
	 * given until then, and their destructors would run that late. */
	const bool ignore_args = EG(exception_ignore_args);

	if (instanceof_function(exception_ce, async_ce_cancellation_exception)) {
		EG(exception_ignore_args) = true;
	}

	object_init_ex(&exception, exception_ce);
	EG(exception_ignore_args) = ignore_args;

	va_list args;
	va_start(args, format);
	zend_string *message = zend_vstrpprintf(0, format, args);
	va_end(args);

	if (message) {
		ZVAL_STR(&message_val, message);
		zend_update_property_ex(exception_ce, Z_OBJ(exception), ZSTR_KNOWN(ZEND_STR_MESSAGE), &message_val);
	}

	zend_string_release(message);

	return Z_OBJ(exception);
}

PHP_ASYNC_API ZEND_COLD zend_object *async_throw_error(const char *format, ...)
{
	va_list args;
	va_start(args, format);
	zend_string *message = zend_vstrpprintf(0, format, args);
	va_end(args);

	zend_object *obj = NULL;

	if (EXPECTED(EG(current_execute_data))) {
		obj = zend_throw_exception(async_ce_async_exception, ZSTR_VAL(message), 0);
	} else {
		obj = async_new_exception(async_ce_async_exception, ZSTR_VAL(message));
		async_apply_exception_to_context(obj);
	}

	zend_string_release(message);
	return obj;
}

PHP_ASYNC_API ZEND_COLD zend_object *async_throw_cancellation(const char *format, ...)
{
	const zend_object *previous_exception = EG(exception);

	if (format == NULL && previous_exception != NULL &&
		instanceof_function(previous_exception->ce, async_ce_cancellation_exception)) {
		format = "The operation was canceled by timeout";
	} else {
		format = format ? format : "The operation was canceled";
	}

	va_list args;
	va_start(args, format);

	zend_object *obj = NULL;

	if (EXPECTED(EG(current_execute_data))) {
		obj = zend_throw_exception_ex(async_ce_cancellation_exception, 0, format, args);
	} else {
		obj = async_new_exception(async_ce_cancellation_exception, format, args);
		async_apply_exception_to_context(obj);
	}

	va_end(args);
	return obj;
}

PHP_ASYNC_API ZEND_COLD zend_object *async_throw_input_output(const char *format, ...)
{
	format = format ? format : "An input/output error occurred.";

	va_list args;
	va_start(args, format);

	zend_object *obj = NULL;

	if (EXPECTED(EG(current_execute_data))) {
		obj = zend_throw_exception_ex(async_ce_input_output_exception, 0, format, args);
	} else {
		obj = async_new_exception(async_ce_input_output_exception, format, args);
		async_apply_exception_to_context(obj);
	}

	va_end(args);
	return obj;
}

PHP_ASYNC_API ZEND_COLD zend_object *async_throw_timeout(const char *format, const zend_long timeout)
{
	format = format ? format : "A timeout of %u microseconds occurred";

	if (EXPECTED(EG(current_execute_data))) {
		return zend_throw_exception_ex(async_ce_timeout_exception, 0, format, timeout);
	} else {
		zend_object *obj = async_new_exception(async_ce_timeout_exception, format, timeout);
		async_apply_exception_to_context(obj);
		return obj;
	}
}

PHP_ASYNC_API ZEND_COLD zend_object *async_throw_poll(const char *format, ...)
{
	va_list args;
	va_start(args, format);

	zend_object *obj = NULL;

	if (EXPECTED(EG(current_execute_data))) {
		obj = zend_throw_exception_ex(async_ce_poll_exception, 0, format, args);
	} else {
		obj = async_new_exception(async_ce_poll_exception, format, args);
		async_apply_exception_to_context(obj);
	}

	va_end(args);
	return obj;
}

PHP_ASYNC_API ZEND_COLD zend_object *async_throw_deadlock(const char *format, ...)
{
	format = format ? format : "A deadlock was detected";

	va_list args;
	va_start(args, format);

	zend_object *obj = NULL;

	if (EXPECTED(EG(current_execute_data))) {
		obj = zend_throw_exception_ex(async_ce_deadlock_error, 0, format, args);
	} else {
		obj = async_new_exception(async_ce_deadlock_error, format, args);
		async_apply_exception_to_context(obj);
	}

	va_end(args);
	return obj;
}

PHP_ASYNC_API ZEND_COLD zend_object *async_throw_service_unavailable(const char *format, ...)
{
	format = format ? format : "Service is unavailable";

	va_list args;
	va_start(args, format);

	zend_object *obj = NULL;

	if (EXPECTED(EG(current_execute_data))) {
		obj = zend_throw_exception_ex(async_ce_service_unavailable_exception, 0, format, args);
	} else {
		obj = async_new_exception(async_ce_service_unavailable_exception, format, args);
		async_apply_exception_to_context(obj);
	}

	va_end(args);
	return obj;
}

PHP_ASYNC_API ZEND_COLD zend_object *async_new_composite_exception(void)
{
	zval composite;
	object_init_ex(&composite, async_ce_composite_exception);
	return Z_OBJ(composite);
}

zend_string *async_exception_get_message(zend_object *exception)
{
	zval rv;
	const zval *message = zend_read_property_ex(exception->ce, exception, ZSTR_KNOWN(ZEND_STR_MESSAGE), 1, &rv);
	const bool is_composite = instanceof_function(exception->ce, async_ce_composite_exception);

	if (Z_TYPE_P(message) == IS_STRING && (Z_STRLEN_P(message) > 0 || false == is_composite)) {
		return zend_string_copy(Z_STR_P(message));
	}

	const zval *exceptions = is_composite && false == GC_IS_RECURSIVE(exception)
			? zend_read_property(async_ce_composite_exception, exception, "exceptions", sizeof("exceptions") - 1, 1, NULL)
			: NULL;

	if (exceptions == NULL || Z_TYPE_P(exceptions) != IS_ARRAY) {
		return ZSTR_INIT_LITERAL("Unknown error", 0);
	}

	smart_str messages = { 0 };
	zval *item;

	GC_PROTECT_RECURSION(exception);

	ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(exceptions), item)
	{
		if (Z_TYPE_P(item) != IS_OBJECT) {
			continue;
		}

		zend_string *item_message = async_exception_get_message(Z_OBJ_P(item));

		if (messages.s != NULL) {
			smart_str_appends(&messages, ", ");
		}

		smart_str_append(&messages, item_message);
		zend_string_release(item_message);
	}
	ZEND_HASH_FOREACH_END();

	GC_UNPROTECT_RECURSION(exception);

	return smart_str_extract(&messages);
}

zend_object *async_find_only_cancellation(zend_object *exception)
{
	if (instanceof_function(exception->ce, async_ce_cancellation_exception)) {
		return exception;
	}

	/* A CompositeException can hold itself. */
	if (false == instanceof_function(exception->ce, async_ce_composite_exception) || GC_IS_RECURSIVE(exception)) {
		return NULL;
	}

	const zval *exceptions = zend_read_property(
			async_ce_composite_exception, exception, "exceptions", sizeof("exceptions") - 1, 1, NULL);

	if (Z_TYPE_P(exceptions) != IS_ARRAY) {
		return NULL;
	}

	zend_object *first = NULL;
	zval *item;

	GC_PROTECT_RECURSION(exception);

	ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(exceptions), item)
	{
		zend_object *cancellation = Z_TYPE_P(item) == IS_OBJECT ? async_find_only_cancellation(Z_OBJ_P(item)) : NULL;

		if (cancellation == NULL) {
			first = NULL;
			break;
		}

		if (first == NULL) {
			first = cancellation;
		}
	}
	ZEND_HASH_FOREACH_END();

	GC_UNPROTECT_RECURSION(exception);

	return first;
}

PHP_ASYNC_API void
async_composite_exception_add_exception(zend_object *composite, zend_object *exception, bool transfer)
{
	if (composite == NULL || exception == NULL) {
		return;
	}

	/* Read the typed `$exceptions` property through the proper property API.
	 * Using silent=1 (BP_VAR_IS) returns UNDEF for an uninitialised typed
	 * property instead of throwing "must not be accessed before initialisation". */
	zval *exceptions_prop = zend_read_property(
			async_ce_composite_exception, composite,
			"exceptions", sizeof("exceptions") - 1, 1, NULL);

	zval fresh_array;
	bool needs_update = (exceptions_prop == NULL || Z_TYPE_P(exceptions_prop) != IS_ARRAY);

	if (needs_update) {
		array_init(&fresh_array);
		exceptions_prop = &fresh_array;
	}

	zval exception_zval;
	ZVAL_OBJ(&exception_zval, exception);

	if (UNEXPECTED(zend_hash_next_index_insert(Z_ARRVAL_P(exceptions_prop), &exception_zval) == NULL)) {
		zend_error(E_CORE_WARNING, "Failed to add exception to composite exception");
		if (transfer) {
			OBJ_RELEASE(exception);
		}
		if (needs_update) {
			zval_ptr_dtor(&fresh_array);
		}
		return;
	}

	if (false == transfer) {
		GC_ADDREF(exception);
	}

	if (needs_update) {
		/* First write into the slot: go through update_property so the typed
		 * array property is initialised (and type-checked). Subsequent adds
		 * land directly in the stored array via the zend_read_property above. */
		zend_update_property(async_ce_composite_exception, composite,
				"exceptions", sizeof("exceptions") - 1, &fresh_array);
		zval_ptr_dtor(&fresh_array);
	}
}

void async_exception_coroutine_dispose(zend_coroutine_t *coroutine)
{
	if (coroutine->extended_data != NULL) {
		zend_object *exception_obj = coroutine->extended_data;
		coroutine->extended_data = NULL;

		/* Another failure has cancelled the scope before the exception was thrown: it still goes to the handlers
		 * of the scopes above. */
		if (coroutine->scope != NULL && false == ZEND_ASYNC_GRACEFUL_SHUTDOWN
			&& ZEND_ASYNC_SCOPE_CATCH(coroutine->scope,
									  coroutine,
									  NULL,
									  exception_obj,
									  false,
									  ZEND_ASYNC_SCOPE_IS_DISPOSE_SAFELY(coroutine->scope))) {
			OBJ_RELEASE(exception_obj);
			return;
		}

		/* What a handler has thrown takes its place. */
		async_rethrow_exception(zend_exception_merge(exception_obj, true, true));
	}
}

static void exception_coroutine_entry(void)
{
	zend_coroutine_t *coroutine = ZEND_ASYNC_CURRENT_COROUTINE;

	if (UNEXPECTED(coroutine == NULL || coroutine->extended_data == NULL)) {
		return;
	}

	zend_object *exception = coroutine->extended_data;
	coroutine->extended_data = NULL;

	async_rethrow_exception(exception);
}

zend_coroutine_t *async_spawn_exception_coroutine(zend_async_scope_t *scope, const int32_t priority)
{
	if (scope == NULL) {
		scope = ZEND_ASYNC_CURRENT_SCOPE;
	}

	// If the current Scope can no longer create coroutines, we use a trick.
	// We create a child Scope with a single coroutine.
	if (ZEND_ASYNC_SCOPE_IS_CANCELLED(scope) || ZEND_ASYNC_SCOPE_IS_CLOSED(scope)) {
		scope = ZEND_ASYNC_NEW_SCOPE(scope);
		if (UNEXPECTED(scope == NULL)) {
			async_warning("Failed to create a new Scope for throwing an exception in a coroutine.");
			return NULL;
		}
	}

	zend_coroutine_t *coroutine = ZEND_ASYNC_SPAWN_WITH_SCOPE_EX(scope, priority);
	if (UNEXPECTED(coroutine == NULL)) {
		async_warning("Failed to spawn a coroutine for throwing an exception.");
	}

	return coroutine;
}

bool async_spawn_and_throw(zend_object *exception, zend_async_scope_t *scope, int32_t priority)
{
	zend_coroutine_t *coroutine = async_spawn_exception_coroutine(scope, priority);

	if (UNEXPECTED(coroutine == NULL)) {
		return false;
	}

	coroutine->internal_entry = exception_coroutine_entry;
	ZEND_COROUTINE_SET_ANY_STACK(coroutine);
	coroutine->extended_data = exception;
	coroutine->extended_dispose = async_exception_coroutine_dispose;
	GC_ADDREF(exception);

	return true;
}

/**
 * Extracts the current exception from the global state, saves it, and clears it.
 *
 * @return The extracted exception object with an increased reference count.
 */
zend_object *async_extract_exception(void)
{
	zend_object *exception = EG(exception);
	GC_ADDREF(exception);
	zend_clear_exception();

	return exception;
}

/**
 * Applies the current exception to the provided exception pointer.
 *
 * If the current exception is not a cancellation exception or a graceful/unwind exit,
 * it extracts the current exception and sets it as the new exception.
 * If `to_exception` is not NULL, it sets the previous exception to the extracted one.
 *
 * @param to_exception Pointer to a pointer where the new exception will be set.
 */
void async_apply_exception(zend_object **to_exception)
{
	if (UNEXPECTED(
				EG(exception) &&
				false ==
						(instanceof_function(EG(exception)->ce, ZEND_ASYNC_GET_CE(ZEND_ASYNC_EXCEPTION_CANCELLATION)) ||
						 zend_is_graceful_exit(EG(exception)) || zend_is_unwind_exit(EG(exception))))) {

		zend_object *exception = async_extract_exception();

		if (*to_exception != NULL) {
			zend_exception_set_previous(exception, *to_exception);
		}

		*to_exception = exception;
	}
}

PHP_ASYNC_API void async_rethrow_exception(zend_object *exception)
{
	if (EG(current_execute_data)) {
		zend_throw_exception_internal(exception);
	} else {
		async_apply_exception_to_context(exception);
	}
}

void async_apply_exception_to_context(zend_object *exception)
{
	if (UNEXPECTED(exception == NULL)) {
		return;
	}

	zend_object *previous = EG(exception);

	if (previous && zend_is_unwind_exit(previous)) {
		/* Don't replace unwinding exception with different exception. */
		OBJ_RELEASE(exception);
		return;
	}

	zend_exception_set_previous(exception, previous);

	EG(exception) = exception;

	if (previous) {
		return;
	}
}