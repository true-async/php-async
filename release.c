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
#include "release.h"

#include "context.h"
#include "coroutine.h"
#include "php_async.h"
#include "scope.h"
#include "zend_exceptions.h"
#include "zend_lazy_objects.h"

/* How many values are looked through for a destructor. A bigger structure gets a coroutine without a further search. */
#define RELEASE_LOOKUP_LIMIT 64

typedef struct
{
	uint32_t count;
	zval values[1];
} release_context_t;

bool async_can_wait(void)
{
	if (ZEND_ASYNC_SCHEDULER_CONTEXT) {
		return false;
	}

	const zend_coroutine_t *const coroutine = ZEND_ASYNC_CURRENT_COROUTINE;

	/* Without a scheduler this is the main flow, and the first wait makes it a coroutine. */
	if (coroutine == NULL) {
		return ZEND_ASYNC_SCHEDULER == NULL;
	}

	if (coroutine == ZEND_ASYNC_SCHEDULER || ZEND_COROUTINE_IS_FINISHED(coroutine)) {
		return false;
	}

	/* Between the start of a wait and the switch the coroutine is still the current one. */
	const zend_async_waker_t *const waker = coroutine->waker;

	return waker == NULL || waker->status == ZEND_ASYNC_WAKER_NO_STATUS || waker->status == ZEND_ASYNC_WAKER_RESULT;
}

static bool release_may_run_code(const zval *value, uint32_t *left);

static bool release_table_may_run_code(const HashTable *table, uint32_t *left)
{
	zval *element;

	/* An indirect element of a property table is a slot of the object, which has been looked at. */
	ZEND_HASH_FOREACH_VAL(table, element)
	{
		if (Z_TYPE_P(element) != IS_INDIRECT && release_may_run_code(element, left)) {
			return true;
		}
	}
	ZEND_HASH_FOREACH_END();

	return false;
}

/* Whether code that may wait can run when the value goes: a destructor, or the handlers of an internal class, such as
 * the finally block of a generator or the close of a connection. References from elsewhere are not looked at, except
 * by the caller for the value itself: two of them may both come from what is released. */
static bool release_may_run_code(const zval *value, uint32_t *left)
{
	if (false == Z_REFCOUNTED_P(value) || Z_TYPE_P(value) == IS_STRING) {
		return false;
	}

	if (*left == 0) {
		return true;
	}

	(*left)--;

	if (Z_TYPE_P(value) == IS_REFERENCE) {
		return release_may_run_code(Z_REFVAL_P(value), left);
	}

	if (Z_TYPE_P(value) == IS_ARRAY) {
		return release_table_may_run_code(Z_ARRVAL_P(value), left);
	}

	if (Z_TYPE_P(value) != IS_OBJECT) {
		return true;
	}

	zend_object *const object = Z_OBJ_P(value);

	/* Internal, but it only holds values. */
	if (object->ce == async_ce_context) {
		const async_context_t *const context =
				(const async_context_t *) ((const char *) object - offsetof(async_context_t, std));

		return release_table_may_run_code(&context->values, left) || release_table_may_run_code(&context->keys, left);
	}

	if (object->ce->destructor != NULL || object->handlers->dtor_obj != zend_objects_destroy_object
			|| object->handlers->free_obj != zend_object_std_dtor || zend_object_is_lazy(object)) {
		return true;
	}

	for (int i = 0; i < object->ce->default_properties_count; i++) {
		if (release_may_run_code(OBJ_PROP_NUM(object, i), left)) {
			return true;
		}
	}

	return object->properties != NULL && release_table_may_run_code(object->properties, left);
}

static void release_plainly(const zval *values, const uint32_t count)
{
	for (uint32_t i = 0; i < count; i++) {
		zval value;
		ZVAL_COPY_VALUE(&value, &values[i]);
		zval_ptr_dtor(&value);
	}
}

void async_release_coroutine_entry(void)
{
	release_context_t *const context = ZEND_ASYNC_CURRENT_COROUTINE->extended_data;
	ZEND_ASYNC_CURRENT_COROUTINE->extended_data = NULL;

	release_plainly(context->values, context->count);
	efree(context);
}

static zend_string *release_coroutine_info(zend_async_event_t *event)
{
	return zend_coroutine_gen_info((zend_coroutine_t *) event, "release of values");
}

/* Returns false when the coroutine cannot be started. */
static bool release_in_coroutine(const zval *values, const uint32_t count, zend_async_scope_t *scope)
{
	/* Nothing can be spawned over a pending exception, and that one is not about these values. */
	zend_object *const pending = EG(exception);
	EG(exception) = NULL;

	zend_async_scope_t *target = scope;

	if (scope == NULL) {
		target = async_scope_weak_resolve(NULL);
	} else if (ZEND_ASYNC_SCOPE_IS_CLOSED(scope)) {
		/* As for finally handlers: a child keeps the closed scope alive, with what the values need from it. */
		target = ZEND_ASYNC_NEW_SCOPE(scope);
	}

	zend_coroutine_t *const coroutine =
			target != NULL ? ZEND_ASYNC_SPAWN_WITH_SCOPE_EX(target, ZEND_COROUTINE_HI_PRIORITY) : NULL;

	if (UNEXPECTED(coroutine == NULL)) {
		if (target != NULL && target != scope && target != ZEND_ASYNC_MAIN_SCOPE) {
			ZEND_ASYNC_SCOPE_RELEASE(target);
		}

		zend_clear_exception();
		EG(exception) = pending;
		return false;
	}

	release_context_t *const context = safe_emalloc(count, sizeof(zval), offsetof(release_context_t, values));
	context->count = count;
	memcpy(context->values, values, count * sizeof(zval));

	coroutine->internal_entry = async_release_coroutine_entry;
	ZEND_COROUTINE_SET_ANY_STACK(coroutine);
	coroutine->extended_data = context;
	coroutine->event.info = release_coroutine_info;
	EG(exception) = pending;
	return true;
}

void async_release_values(const zval *values, const uint32_t count, zend_async_scope_t *scope)
{
	if (async_can_wait() || UNEXPECTED(CG(unclean_shutdown))) {
		release_plainly(values, count);
		return;
	}

	for (uint32_t i = 0; i < count; i++) {
		uint32_t left = RELEASE_LOOKUP_LIMIT;

		if (false == Z_REFCOUNTED(values[i])) {
			continue;
		}

		if (Z_REFCOUNT(values[i]) > 1 || false == release_may_run_code(&values[i], &left)) {
			release_plainly(&values[i], 1);
			continue;
		}

		/* The rest goes along: it may hold the same objects, and the order of the values is kept. */
		if (UNEXPECTED(false == release_in_coroutine(&values[i], count - i, scope))) {
			/* A wait fails with an exception in the scheduler context. */
			const bool in_scheduler_context = ZEND_ASYNC_SCHEDULER_CONTEXT;
			ZEND_ASYNC_SCHEDULER_CONTEXT = true;
			release_plainly(&values[i], count - i);
			ZEND_ASYNC_SCHEDULER_CONTEXT = in_scheduler_context;
		}

		return;
	}
}

void async_release_object(zend_object *object, zend_async_scope_t *scope)
{
	if (GC_REFCOUNT(object) > 1 || async_can_wait()) {
		OBJ_RELEASE(object);
		return;
	}

	zval value;
	ZVAL_OBJ(&value, object);
	async_release_values(&value, 1, scope);
}
