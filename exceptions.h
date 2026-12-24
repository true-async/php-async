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
#ifndef ASYNC_EXCEPTIONS_H
#define ASYNC_EXCEPTIONS_H

#include <zend_portability.h>
#include <zend_exceptions.h>
#include <zend_property_hooks.h>
#include <Zend/zend_async_API.h>
#include "php_async_api.h"

BEGIN_EXTERN_C()

PHP_ASYNC_API extern zend_class_entry *async_ce_async_exception;
PHP_ASYNC_API extern zend_class_entry *async_ce_cancellation_exception;
PHP_ASYNC_API extern zend_class_entry *async_ce_operation_cancelled_exception;
PHP_ASYNC_API extern zend_class_entry *async_ce_input_output_exception;
PHP_ASYNC_API extern zend_class_entry *async_ce_timeout_exception;
PHP_ASYNC_API extern zend_class_entry *async_ce_poll_exception;
PHP_ASYNC_API extern zend_class_entry *async_ce_dns_exception;
PHP_ASYNC_API extern zend_class_entry *async_ce_deadlock_error;
PHP_ASYNC_API extern zend_class_entry *async_ce_composite_exception;
PHP_ASYNC_API extern zend_class_entry *async_ce_service_unavailable_exception;

void async_register_exceptions_ce(void);

/* Builds an exception of `exception_ce` (Exception when NULL) carrying the
 * formatted message, with one reference for the caller to release. Returns NULL
 * while EG(active) is 0: the reactor outlives shutdown_executor(), and no object
 * can be built past it. A caller reached from a reactor callback takes that NULL. */
PHP_ASYNC_API ZEND_COLD zend_object *async_new_exception(zend_class_entry *exception_ce, const char *format, ...);
PHP_ASYNC_API ZEND_COLD zend_object *async_throw_error(const char *format, ...);
PHP_ASYNC_API ZEND_COLD zend_object *async_throw_cancellation(const char *format, ...);
PHP_ASYNC_API ZEND_COLD zend_object *async_throw_input_output(const char *format, ...);
PHP_ASYNC_API ZEND_COLD zend_object *async_throw_timeout(const char *format, const zend_long timeout);
PHP_ASYNC_API ZEND_COLD zend_object *async_throw_poll(const char *format, ...);
PHP_ASYNC_API ZEND_COLD zend_object *async_throw_deadlock(const char *format, ...);
PHP_ASYNC_API ZEND_COLD zend_object *async_throw_service_unavailable(const char *format, ...);
PHP_ASYNC_API ZEND_COLD zend_object *async_new_composite_exception(void);
PHP_ASYNC_API void
async_composite_exception_add_exception(zend_object *composite, zend_object *exception, bool transfer);
/* The message; for a CompositeException without one, those of its exceptions. */
zend_string *async_exception_get_message(zend_object *exception);
/* The exception when it is a cancellation, the first one of a CompositeException made of nothing else, or NULL. */
zend_object *async_find_only_cancellation(zend_object *exception);
bool async_spawn_and_throw(zend_object *exception, zend_async_scope_t *scope, int32_t priority);
/* A coroutine whose only work is to throw an exception into the scope, or into a new child of one that starts no
 * coroutines any more. The caller sets the entry, the data and the dispose function. NULL when it cannot start. */
zend_coroutine_t *async_spawn_exception_coroutine(zend_async_scope_t *scope, int32_t priority);
/* The dispose function for such a coroutine: throws the exception in `extended_data`, which it owns, although the
 * coroutine was cancelled before it started. */
void async_exception_coroutine_dispose(zend_coroutine_t *coroutine);
void async_apply_exception_to_context(zend_object *exception);
zend_object *async_extract_exception(void);
PHP_ASYNC_API void async_rethrow_exception(zend_object *exception);
void async_apply_exception(zend_object **to_exception);

END_EXTERN_C()

/* An exception set aside while a destructor of ours runs code. */
typedef struct
{
	zend_object *exception;
	/* The opline of the current frame that the exception came from. */
	const zend_op *opline;
	/* The running coroutine, if it had no exception stored. */
	zend_coroutine_t *coroutine;
} async_exception_stash_t;

/* What has cancelled the running coroutine came after the exception that unwinds it. */
void async_coroutine_cancelled_while_unwinding(zend_coroutine_t *coroutine);

/* An object may go while an exception unwinds the stack. The exception is no failure of what its destructor calls,
 * and what they throw must find the current frame as if nothing were pending. After zend_objects_destroy_object(). */
static zend_always_inline void async_exception_stash(async_exception_stash_t *stash)
{
	zend_execute_data *execute_data = EG(current_execute_data);

	stash->exception = EG(exception);
	stash->opline = NULL;
	stash->coroutine = NULL;

	if (EXPECTED(stash->exception == NULL)) {
		return;
	}

	if (ZEND_ASYNC_CURRENT_COROUTINE != NULL && ZEND_ASYNC_CURRENT_COROUTINE->exception == NULL) {
		stash->coroutine = ZEND_ASYNC_CURRENT_COROUTINE;
	}

	if (execute_data != NULL) {
		if (execute_data->func != NULL && ZEND_USER_CODE(execute_data->func->common.type)) {
			/* When a function is left, its caller is the current frame and does not know of the exception yet. */
			zend_rethrow_exception(execute_data);
		}

		execute_data->opline = EG(opline_before_exception);
		stash->opline = EG(opline_before_exception);
	}

	EG(exception) = NULL;
}

/* An exception thrown meanwhile goes on instead, with the one set aside as its previous one. */
static zend_always_inline void async_exception_unstash(const async_exception_stash_t *stash)
{
	if (EXPECTED(stash->exception == NULL)) {
		return;
	}

	if (UNEXPECTED(stash->coroutine != NULL && stash->coroutine->exception != NULL)) {
		async_coroutine_cancelled_while_unwinding(stash->coroutine);
	}

	if (EG(current_execute_data) != NULL) {
		EG(current_execute_data)->opline = EG(exception_op);
		EG(opline_before_exception) = stash->opline;
	}

	if (EG(exception) != NULL) {
		zend_exception_set_previous(EG(exception), stash->exception);
	} else {
		EG(exception) = stash->exception;
	}
}

#endif // ASYNC_EXCEPTIONS_H
