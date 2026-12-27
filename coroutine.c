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

///////////////////////////////////////////////////////////
/// 1. Headers, Constants, and Declarations
///////////////////////////////////////////////////////////

#include "coroutine.h"
#include "future.h"

#include "context.h"
#include "coroutine_arginfo.h"
#include "exceptions.h"
#include "iterator.h"
#include "php_async.h"

#include "release.h"
#include "scheduler.h"
#include "scope.h"
#include "zend_common.h"
#include "zend_exceptions.h"
#include "zend_generators.h"
#include "zend_ini.h"
#include "zend_builtin_functions.h"
#include "main/php_output.h"

#define METHOD(name) PHP_METHOD(Async_Coroutine, name)
#define THIS_COROUTINE ((async_coroutine_t *) ZEND_ASYNC_OBJECT_TO_EVENT(Z_OBJ_P(ZEND_THIS)))

zend_class_entry *async_ce_coroutine = NULL;

static zend_object_handlers coroutine_handlers;

// Forward declarations for internal functions
static void coroutine_call_finally_handlers(async_coroutine_t *coroutine);
static void finally_context_dtor(finally_handlers_context_t *context);
static void coroutine_clear_cancelled(async_coroutine_t *coroutine);

// Forward declarations for event system
static bool coroutine_event_start(zend_async_event_t *event);
static bool coroutine_event_stop(zend_async_event_t *event);
static bool coroutine_add_callback(zend_async_event_t *event, zend_async_event_callback_t *callback);
static bool coroutine_del_callback(zend_async_event_t *event, zend_async_event_callback_t *callback);
static bool coroutine_replay(zend_async_event_t *event,
							 zend_async_event_callback_t *callback,
							 zval *result,
							 zend_object **exception);
static zend_string *coroutine_info(zend_async_event_t *event);
static bool coroutine_dispose(zend_async_event_t *event);

///////////////////////////////////////////////////////////
/// 2. Object Lifecycle Management
///////////////////////////////////////////////////////////

///////////////////////////////////////////////////////////
/// Embedded Waker API
///////////////////////////////////////////////////////////

zend_async_waker_t *async_waker_new(zend_coroutine_t *coroutine)
{
	if (UNEXPECTED(coroutine == NULL)) {
		coroutine = ZEND_ASYNC_CURRENT_COROUTINE;
	}

	if (UNEXPECTED(coroutine == NULL)) {
		zend_error(E_CORE_ERROR, "Cannot create waker for a coroutine that is not running");
		return NULL;
	}

	async_coroutine_t *async_coroutine = (async_coroutine_t *) coroutine;
	zend_async_waker_t *waker = &async_coroutine->waker;

	ZEND_ASSERT(waker != NULL && "Embedded waker must never be NULL");

	if (waker->status != ZEND_ASYNC_WAKER_NO_STATUS) {
		zend_async_waker_clean(coroutine);
	}

	return waker;
}

void async_waker_destroy(zend_coroutine_t *coroutine)
{
	if (UNEXPECTED(coroutine->waker == NULL)) {
		return;
	}

	zend_async_waker_t *waker = coroutine->waker;

	if (waker->dtor != NULL) {
		waker->dtor(coroutine);
		waker->dtor = NULL;
	}

	waker->status = ZEND_ASYNC_WAKER_NO_STATUS;

	if (waker->error != NULL) {
		zend_object_release(waker->error);
		waker->error = NULL;
	}

	if (waker->triggered_events != NULL) {
		zend_hash_clean(waker->triggered_events);
	}

	if (waker->filename != NULL) {
		zend_string_release(waker->filename);
		waker->filename = NULL;
		waker->lineno = 0;
	}

	zval_ptr_dtor(&waker->result);
	ZVAL_UNDEF(&waker->result);
	ZEND_ASYNC_WAKER_CLEAN_EVENTS(waker);
}

bool async_event_is_coroutine(const zend_async_event_t *event)
{
	return event->dispose == coroutine_dispose;
}

static zend_object *coroutine_object_create(zend_class_entry *class_entry)
{
	async_coroutine_t *coroutine = zend_object_alloc(sizeof(async_coroutine_t), class_entry);

	ZVAL_UNDEF(&coroutine->coroutine.result);

	ZEND_ASYNC_EVENT_SET_ZEND_OBJ(&coroutine->coroutine.event);
	ZEND_ASYNC_EVENT_SET_NO_FREE_MEMORY(&coroutine->coroutine.event);
	ZEND_ASYNC_EVENT_SET_ZEND_OBJ_OFFSET(&coroutine->coroutine.event, offsetof(async_coroutine_t, std));

	/* Initialize embedded waker */
	coroutine->coroutine.waker = &coroutine->waker;

	/* Initialize waker contents (memory is already zeroed by zend_object_alloc) */
	zend_async_waker_init(&coroutine->waker);

	/* Initialize switch handlers */
	coroutine->coroutine.switch_handlers = NULL;

	zend_async_event_t *event = &coroutine->coroutine.event;

	event->start = coroutine_event_start;
	event->stop = coroutine_event_stop;
	event->add_callback = coroutine_add_callback;
	event->del_callback = coroutine_del_callback;
	event->replay = coroutine_replay;
	event->info = coroutine_info;
	event->dispose = coroutine_dispose;

	coroutine->coroutine.extended_data = NULL;
	coroutine->finally_handlers = NULL;

	zend_object_std_init(&coroutine->std, class_entry);
	object_properties_init(&coroutine->std, class_entry);

	return &coroutine->std;
}

/* Reports an exception nobody observed when no PHP frame is left to throw it into, the way an
 * uncaught exception is reported: through set_exception_handler(), else as a fatal error. Set into
 * EG(exception) instead, it would outlive the destructor at shutdown and be lost. Takes ownership.
 * A pending exception wins: only one is in flight, and this one is dropped. Without `use_handler`
 * the exception is fatal at once, as Zend reports an exception thrown while a handler runs. */
void async_report_unobserved_exception(zend_object *exception, const bool use_handler)
{
	if (UNEXPECTED(EG(exception) != NULL)) {
		OBJ_RELEASE(exception);
		return;
	}

	EG(exception) = exception;

	if (use_handler) {
		zend_try_exception_handler();
	}

	if (EG(exception) != NULL) {
		zend_exception_error(EG(exception), E_ERROR);
	}
}

/* PHP code can still run: the executor is active and its values are not being destroyed. Past
 * that point a user handler or __toString() cannot be called. */
bool async_can_report_exception(void)
{
	return EG(active) && false == (EG(flags) & EG_FLAGS_IN_RESOURCE_SHUTDOWN);
}

void async_track_unobserved_exception(zend_async_event_t *event)
{
	zend_hash_index_update_ptr(&ASYNC_G(unobserved_exceptions), async_ptr_to_index(event), event);
}

void async_untrack_unobserved_exception(zend_async_event_t *event)
{
	zend_hash_index_del(&ASYNC_G(unobserved_exceptions), async_ptr_to_index(event));
}

/* Marks a listed event as listed no more, without touching the list. */
static void unobserved_exception_forget(zend_async_event_t *event)
{
	if (ZEND_ASYNC_EVENT_IS_ZEND_OBJ(event)) {
		((async_coroutine_t *) event)->exception_unobserved = false;
	}
}

static void coroutine_track_unobserved_exception(async_coroutine_t *coroutine)
{
	if (false == coroutine->exception_unobserved) {
		coroutine->exception_unobserved = true;
		async_track_unobserved_exception(&coroutine->coroutine.event);
	}
}

static void coroutine_untrack_unobserved_exception(async_coroutine_t *coroutine)
{
	if (coroutine->exception_unobserved) {
		coroutine->exception_unobserved = false;
		async_untrack_unobserved_exception(&coroutine->coroutine.event);
	}
}

/* An exception that a Future still holds goes to the scope of the Future. Of a coroutine the scope was asked when it
 * ended. */
static void unobserved_exception_report(zend_async_event_t *event, const bool use_handler)
{
	if (false == ZEND_ASYNC_EVENT_IS_ZEND_OBJ(event)) {
		async_future_deliver_failure((zend_future_t *) event);
		return;
	}

	zend_coroutine_t *coroutine = (zend_coroutine_t *) event;
	zend_object *exception = coroutine->exception;

	if (exception != NULL && false == ZEND_ASYNC_EVENT_WILL_EXC_CAUGHT(event)
		&& false == instanceof_function(exception->ce, ZEND_ASYNC_GET_CE(ZEND_ASYNC_EXCEPTION_CANCELLATION))) {
		coroutine->exception = NULL;
		ZEND_ASYNC_EVENT_SET_EXC_CAUGHT(event);
		async_report_unobserved_exception(exception, use_handler);
	}
}

/* Reports the exceptions of finished coroutines and of Futures that nobody took while their handles are
 * still kept: in an array, a property, a static variable or a cycle. Such a handle is destroyed only once
 * PHP code can no longer run, so its destructor cannot report. Called at shutdown, after the
 * destructors and a scheduler pass; reports what is listed at the call, one generation.
 * Coroutines that a report finishes are listed for the next one. */
void async_coroutine_report_unobserved_exceptions(const bool use_handler)
{
	HashTable *table = &ASYNC_G(unobserved_exceptions);
	const uint32_t count = zend_hash_num_elements(table);

	if (count == 0) {
		return;
	}

	/* A snapshot that holds each of them: a report may list more or drop the last
	 * outside reference to one of this generation. */
	zend_async_event_t **generation = safe_emalloc(count, sizeof(zend_async_event_t *), 0);
	uint32_t index = 0;
	zend_async_event_t *event;

	ZEND_HASH_FOREACH_PTR(table, event)
	{
		ZEND_ASYNC_EVENT_ADD_REF(event);
		unobserved_exception_forget(event);
		generation[index++] = event;
	}
	ZEND_HASH_FOREACH_END();

	zend_hash_clean(table);

	bool do_bailout = false;

	for (index = 0; index < count; index++) {
		event = generation[index];

		if (false == do_bailout) {
			/* A handler that fails fatally bails out: the generation's references are dropped first. */
			zend_try
			{
				unobserved_exception_report(event, use_handler);
			}
			zend_catch
			{
				do_bailout = true;
			}
			zend_end_try();
		}

		ZEND_ASYNC_EVENT_RELEASE(event);
	}

	efree(generation);

	if (UNEXPECTED(do_bailout)) {
		zend_bailout();
	}
}

/* Marks the listed exceptions observed without reporting them: a report that keeps failing is cut
 * here, as Zend stops after the fatal error of an exception thrown while its handler runs. */
static void coroutine_drop_unobserved_exceptions(void)
{
	zend_async_event_t *event;

	ZEND_HASH_FOREACH_PTR(&ASYNC_G(unobserved_exceptions), event)
	{
		unobserved_exception_forget(event);
		ZEND_ASYNC_EVENT_SET_EXC_CAUGHT(event);
	}
	ZEND_HASH_FOREACH_END();

	zend_hash_clean(&ASYNC_G(unobserved_exceptions));
}

/* Forgets what is still listed, which stays alive past the request's async state. */
void async_coroutine_unobserved_exceptions_dtor(void)
{
	zend_async_event_t *event;

	ZEND_HASH_FOREACH_PTR(&ASYNC_G(unobserved_exceptions), event)
	{
		unobserved_exception_forget(event);
	}
	ZEND_HASH_FOREACH_END();

	zend_hash_destroy(&ASYNC_G(unobserved_exceptions));
}

/* Releases the arguments the coroutine was given, with the variables of its function and not with the coroutine object:
 * a destructor may wait here, and what it throws is an exception of the coroutine. */
static void coroutine_release_arguments(zend_fcall_t *fcall)
{
	zval *const params = fcall->fci.params;
	const uint32_t count = fcall->fci.param_count;
	HashTable *const named_params = fcall->fci.named_params;

	fcall->fci.params = NULL;
	fcall->fci.param_count = 0;
	fcall->fci.named_params = NULL;

	if (count > 0) {
		for (uint32_t i = 0; i < count; i++) {
			zval_ptr_dtor(&params[i]);
		}

		efree(params);
	}

	if (named_params != NULL) {
		zend_array_release(named_params);
	}
}

/* What a coroutine owns when it ends: its callable, the array of its arguments, the named ones, the context, the
 * result, the exception, a deferred cancellation, the finally handlers. */
#define COROUTINE_VALUES_MAX 8

/* Whether a coroutine that has run holds anything to destroy. */
static zend_always_inline bool coroutine_has_values(const async_coroutine_t *coroutine)
{
	return Z_REFCOUNTED(coroutine->coroutine.result) || coroutine->coroutine.context != NULL ||
			coroutine->coroutine.exception != NULL || coroutine->deferred_cancellation != NULL;
}

/* Takes everything that may run a destructor out of the coroutine, into `values`: while they go, others may find the
 * coroutine, the garbage collector for one. */
static uint32_t coroutine_take_values(async_coroutine_t *coroutine, zval *values)
{
	uint32_t count = 0;
	zend_fcall_t *const fcall = coroutine->coroutine.fcall;

	/* One that has run keeps neither its callable nor the arguments: see async_coroutine_execute(). */
	if (fcall != NULL) {
		coroutine->coroutine.fcall = NULL;

		/* No destructor runs then, and there may be no memory left for an array. */
		if (UNEXPECTED(CG(unclean_shutdown))) {
			coroutine_release_arguments(fcall);
		}

		if (fcall->fci.param_count > 0) {
			zval *const params = &values[count++];
			array_init_size(params, fcall->fci.param_count);

			for (uint32_t i = 0; i < fcall->fci.param_count; i++) {
				zend_hash_next_index_insert(Z_ARRVAL_P(params), &fcall->fci.params[i]);
			}

			efree(fcall->fci.params);
		}

		if (fcall->fci.named_params != NULL) {
			ZVAL_ARR(&values[count++], fcall->fci.named_params);
		}

		ZVAL_COPY_VALUE(&values[count++], &fcall->fci.function_name);
		efree(fcall);
	}

	if (coroutine->coroutine.context != NULL) {
		ZVAL_OBJ(&values[count++], &((async_context_t *) coroutine->coroutine.context)->std);
		coroutine->coroutine.context = NULL;
	}

	ZVAL_COPY_VALUE(&values[count++], &coroutine->coroutine.result);
	ZVAL_UNDEF(&coroutine->coroutine.result);

	if (coroutine->coroutine.exception != NULL) {
		ZVAL_OBJ(&values[count++], coroutine->coroutine.exception);
		coroutine->coroutine.exception = NULL;
	}

	if (coroutine->deferred_cancellation != NULL) {
		ZVAL_OBJ(&values[count++], coroutine->deferred_cancellation);
		coroutine->deferred_cancellation = NULL;
	}

	if (coroutine->finally_handlers != NULL) {
		ZVAL_ARR(&values[count++], coroutine->finally_handlers);
		coroutine->finally_handlers = NULL;
	}

	return count;
}

static void coroutine_object_destroy(zend_object *object)
{
	async_coroutine_t *coroutine = (async_coroutine_t *) ZEND_ASYNC_OBJECT_TO_EVENT(object);

	ZEND_ASSERT(ZEND_ASYNC_WAKER_NOT_IN_QUEUE(&coroutine->waker) &&
				"Coroutine waker must be dequeued before destruction");

	coroutine_untrack_unobserved_exception(coroutine);

	/* Unlink fiber if still attached to prevent use-after-free. */
	if (ZEND_COROUTINE_IS_FIBER(&coroutine->coroutine) && coroutine->coroutine.extended_data != NULL) {
		zend_fiber *fiber = (zend_fiber *) coroutine->coroutine.extended_data;
		fiber->coroutine = NULL;
		coroutine->coroutine.extended_data = NULL;

		/* The garbage collector destroys the coroutine first: nobody else can give the Fiber's reference back. */
		if (GC_REFCOUNT(object) > 1) {
			GC_DELREF(object);
		}
	}

	if (coroutine->coroutine.scope != NULL) {
		async_scope_notify_coroutine_finished(coroutine);
		coroutine->coroutine.scope = NULL;
	}

	if (coroutine->coroutine.filename) {
		zend_string_release_ex(coroutine->coroutine.filename, 0);
		coroutine->coroutine.filename = NULL;
	}

	// Cleanup embedded waker contents: first clean for reuse, then final destroy
	ZEND_ASYNC_WAKER_DESTROY(&coroutine->coroutine);

	if (coroutine->waker.triggered_events != NULL) {
		zend_hash_destroy(coroutine->waker.triggered_events);
		efree(coroutine->waker.triggered_events);
		coroutine->waker.triggered_events = NULL;
	}

	zend_hash_destroy(&coroutine->waker.events);
	coroutine->coroutine.waker = NULL;

	if (coroutine->coroutine.internal_context != NULL) {
		zend_async_coroutine_internal_context_dispose(&coroutine->coroutine);
	}

	zend_object *unobserved_exception = NULL;

	if (coroutine->coroutine.exception != NULL && false == ZEND_ASYNC_EVENT_WILL_EXC_CAUGHT(&coroutine->coroutine.event) &&
		false == instanceof_function(coroutine->coroutine.exception->ce,
									 ZEND_ASYNC_GET_CE(ZEND_ASYNC_EXCEPTION_CANCELLATION))) {
		unobserved_exception = coroutine->coroutine.exception;
		coroutine->coroutine.exception = NULL;
	}

	zval values[COROUTINE_VALUES_MAX];
	async_release_values(values, coroutine_take_values(coroutine, values), NULL);

	if (unobserved_exception == NULL) {
		return;
	}

	if (EG(current_execute_data) != NULL) {
		async_rethrow_exception(unobserved_exception);
	} else if (async_can_report_exception()) {
		async_report_unobserved_exception(unobserved_exception, true);
	} else {
		/* Too late for PHP code; async_coroutine_report_unobserved_exceptions() ran before. */
		OBJ_RELEASE(unobserved_exception);
	}
}

static void coroutine_free(zend_object *object)
{
	async_coroutine_t *coroutine = (async_coroutine_t *) ZEND_ASYNC_OBJECT_TO_EVENT(object);

	/* After a fatal error no dtor runs, and the scope would keep a pointer to a Fiber's coroutine
	 * that was not started. */
	if (UNEXPECTED(coroutine->coroutine.scope != NULL)) {
		async_scope_forget_coroutine(coroutine);
	}

	coroutine_untrack_unobserved_exception(coroutine);
	zend_async_callbacks_free(&coroutine->coroutine.event);
	zend_object_std_dtor(object);
}

static HashTable *async_coroutine_object_gc(zend_object *object, zval **table, int *num)
{
	async_coroutine_t *coroutine = (async_coroutine_t *) ZEND_ASYNC_OBJECT_TO_EVENT(object);
	zend_get_gc_buffer *buf = zend_get_gc_buffer_create();

	/* Always add basic ZVALs from coroutine structure */
	zend_get_gc_buffer_add_zval(buf, &coroutine->coroutine.result);

	/* Add objects that may be present */
	if (coroutine->coroutine.exception) {
		zend_get_gc_buffer_add_obj(buf, coroutine->coroutine.exception);
	}

	if (coroutine->deferred_cancellation) {
		zend_get_gc_buffer_add_obj(buf, coroutine->deferred_cancellation);
	}

	/* Add finally handlers if present */
	if (coroutine->finally_handlers) {
		zval *val;
		ZEND_HASH_FOREACH_VAL(coroutine->finally_handlers, val)
		{
			zend_get_gc_buffer_add_zval(buf, val);
		}
		ZEND_HASH_FOREACH_END();
	}

	/* Add internal context HashTable if present */
	if (coroutine->coroutine.internal_context) {
		zval *val;
		ZEND_HASH_FOREACH_VAL(coroutine->coroutine.internal_context, val)
		{
			zend_get_gc_buffer_add_zval(buf, val);
		}
		ZEND_HASH_FOREACH_END();
	}

	/* Add fcall function name and parameters if present */
	if (coroutine->coroutine.fcall) {
		zend_get_gc_buffer_add_zval(buf, &coroutine->coroutine.fcall->fci.function_name);

		/* Add function parameters */
		if (coroutine->coroutine.fcall->fci.param_count > 0 && coroutine->coroutine.fcall->fci.params) {
			for (uint32_t i = 0; i < coroutine->coroutine.fcall->fci.param_count; i++) {
				zend_get_gc_buffer_add_zval(buf, &coroutine->coroutine.fcall->fci.params[i]);
			}
		}
	}

	/* Add waker-related ZVALs if present */
	if (coroutine->coroutine.waker) {
		zend_get_gc_buffer_add_zval(buf, &coroutine->waker.result);

		if (coroutine->waker.error) {
			zend_get_gc_buffer_add_obj(buf, coroutine->waker.error);
		}

		/* Add events HashTable contents */
		zend_async_waker_trigger_t *trigger;
		zval zval_object;
		ZEND_HASH_FOREACH_PTR(&coroutine->waker.events, trigger)
		{
			zend_async_event_t *event = trigger->event;

			if (event == NULL) {
				continue;
			}

			if (ZEND_ASYNC_EVENT_IS_REFERENCE(event) || ZEND_ASYNC_EVENT_IS_ZEND_OBJ(event)) {
				ZVAL_OBJ(&zval_object, ZEND_ASYNC_EVENT_TO_OBJECT(event));
				zend_get_gc_buffer_add_zval(buf, &zval_object);
			}
		}
		ZEND_HASH_FOREACH_END();

		zval *event_val;
		/* Add triggered events if present */
		if (coroutine->waker.triggered_events) {
			ZEND_HASH_FOREACH_VAL(coroutine->waker.triggered_events, event_val)
			{
				zend_get_gc_buffer_add_zval(buf, event_val);
			}
			ZEND_HASH_FOREACH_END();
		}
	}

	/* The coroutine owns the Context object, which exposes its values and keys to GC. */
	if (coroutine->coroutine.context) {
		async_context_t *context = (async_context_t *) coroutine->coroutine.context;
		zend_get_gc_buffer_add_obj(buf, &context->std);
	}

	async_fiber_context_t *fiber_context = coroutine->fiber_context;

	/* Check if we should traverse execution stack (similar to fibers).
	 * In coroutine mode, fiber_context->context.status stays INIT,
	 * so we check: skip if running (current coroutine) or finished. */
	if (fiber_context == NULL || !fiber_context->execute_data
		|| ZEND_ASYNC_CURRENT_COROUTINE == &coroutine->coroutine
		|| ZEND_COROUTINE_IS_FINISHED(&coroutine->coroutine)) {
		zend_get_gc_buffer_use(buf, table, num);
		return NULL;
	}

	/* Traverse execution stack for suspended coroutines */
	HashTable *lastSymTable = NULL;
	zend_execute_data *ex = fiber_context->execute_data;
	for (; ex; ex = ex->prev_execute_data) {
		HashTable *symTable;
		if (ZEND_CALL_INFO(ex) & ZEND_CALL_GENERATOR) {
			zend_generator *generator = (zend_generator *) ex->return_value;
			if (!(generator->flags & ZEND_GENERATOR_CURRENTLY_RUNNING)) {
				continue;
			}
			symTable = zend_generator_frame_gc(buf, generator);
		} else {
			symTable = zend_unfinished_execution_gc_ex(
					ex, ex->func && ZEND_USER_CODE(ex->func->type) ? ex->call : NULL, buf, false);
		}

		if (symTable) {
			/*
			 * Skip if this is the same symbol_table as previous frame (include shares symbol_table)
			 * Include operators inherit the symbol_table,
			 * which causes the same zval to be registered twice in the garbage collector.
			 * This leads to a double ZVAL_DELREF attempt.
			 */
			if (lastSymTable && lastSymTable == symTable) {
				continue;
			}

			if (lastSymTable) {
				zval *val;
				ZEND_HASH_FOREACH_VAL(lastSymTable, val)
				{
					if (EXPECTED(Z_TYPE_P(val) == IS_INDIRECT)) {
						val = Z_INDIRECT_P(val);
					}
					zend_get_gc_buffer_add_zval(buf, val);
				}
				ZEND_HASH_FOREACH_END();
			}
			lastSymTable = symTable;
		}
	}

	zend_get_gc_buffer_use(buf, table, num);
	return lastSymTable;
}

zend_coroutine_t *async_new_coroutine(zend_async_scope_t *scope)
{
	zend_object *object = coroutine_object_create(async_ce_coroutine);

	if (UNEXPECTED(object == NULL || EG(exception))) {
		if (object != NULL) {
			zend_object_release(object);
		}
		return NULL;
	}

	async_coroutine_t *coroutine = (async_coroutine_t *) ZEND_ASYNC_OBJECT_TO_EVENT(object);
	coroutine->runs_finally_handlers = async_in_finally_handlers();

	if (scope != NULL) {
		// Add the coroutine to the scope before calling the enqueue hook
		zval options;
		ZVAL_UNDEF(&options);
		if (!scope->before_coroutine_enqueue(&coroutine->coroutine, scope, &options)) {
			zval_ptr_dtor(&options);
			coroutine->coroutine.event.dispose(&coroutine->coroutine.event);
			return NULL;
		}
		zval_ptr_dtor(&options);
	}

	return &coroutine->coroutine;
}

void async_register_coroutine_ce(void)
{
	async_ce_coroutine = register_class_Async_Coroutine(async_ce_completable);

	async_ce_coroutine->create_object = coroutine_object_create;

	async_ce_coroutine->default_object_handlers = &coroutine_handlers;

	coroutine_handlers = std_object_handlers;
	coroutine_handlers.offset = offsetof(async_coroutine_t, std);
	coroutine_handlers.clone_obj = NULL;
	coroutine_handlers.dtor_obj = coroutine_object_destroy;
	coroutine_handlers.free_obj = coroutine_free;
	coroutine_handlers.get_gc = async_coroutine_object_gc;
}

///////////////////////////////////////////////////////////
/// 3. Core Coroutine State Management
///////////////////////////////////////////////////////////

/* A coroutine cancelled before it started: its callable is released, not called, and its cancellation
 * is thrown, for async_coroutine_finalize() to take. Released before that, while the coroutine can
 * still suspend, since a destructor of an argument may wait. */
static void coroutine_release_unstarted(async_coroutine_t *coroutine)
{
	zend_async_waker_t *waker = coroutine->coroutine.waker;
	zend_fcall_t *const fcall = coroutine->coroutine.fcall;
	zend_object *error = NULL;

	if (EXPECTED(waker != NULL)) {
		waker->status = ZEND_ASYNC_WAKER_RESULT;
		error = waker->error;
		waker->error = NULL;
		zend_async_waker_clean(&coroutine->coroutine);
	}

	const bool is_release = coroutine->coroutine.internal_entry == async_release_coroutine_entry;

	if (fcall != NULL || UNEXPECTED(is_release)) {
		/* A destructor may cancel the coroutine again: an argument that holds the last reference to the
		 * scope does. What that brings is kept apart from the exception the coroutine has. */
		zend_object *const exception = coroutine->coroutine.exception;
		coroutine->coroutine.exception = NULL;
		coroutine->coroutine.fcall = NULL;

		/* To a cancellation that comes while a destructor waits, the coroutine is a started one. */
		ZEND_COROUTINE_SET_STARTED(&coroutine->coroutine);

		if (UNEXPECTED(is_release)) {
			async_release_coroutine_entry();
		} else {
			coroutine_release_arguments(fcall);
			zend_fcall_release(fcall);
		}

		coroutine->coroutine.event.flags &= ~ZEND_COROUTINE_F_STARTED;

		zend_object *const later = coroutine->coroutine.exception;
		coroutine->coroutine.exception = exception;
		coroutine->cancelled_while_unwinding = false;

		if (UNEXPECTED(later != NULL)) {
			const bool is_cancellation =
					instanceof_function(later->ce, ZEND_ASYNC_GET_CE(ZEND_ASYNC_EXCEPTION_CANCELLATION));

			if (is_cancellation && (error != NULL || exception != NULL)) {
				/* The first cancellation wins. */
				OBJ_RELEASE(later);
			} else if (EG(exception) != NULL) {
				zend_exception_set_previous(EG(exception), later);
			} else {
				/* Nothing else has ended the coroutine. */
				async_rethrow_exception(later);
			}
		}
	}

	if (error != NULL) {
		if (UNEXPECTED(EG(exception) != NULL)) {
			zend_exception_set_previous(EG(exception), error);
		} else {
			async_rethrow_exception(error);
		}
	}
}

/* Whether the coroutine alone ends by a fatal error of its own: see ZEND_ASYNC_SCOPE_F_FAILS_ALONE. */
static zend_always_inline bool coroutine_fails_alone(const async_coroutine_t *coroutine)
{
	return ZEND_COROUTINE_FAILS_ALONE(&coroutine->coroutine) && false == ZEND_COROUTINE_IS_BAILOUT(&coroutine->coroutine);
}

/* A fatal error has ended what a coroutine did: a bailout has left it, or a memory-limit error has unwound it with an exit.
 * Returns false if the script ends by it. Otherwise the engine goes on as before the code that has failed, and `frame` is
 * what runs. */
static bool coroutine_survive_fatal_error(const bool fails_alone, const bool is_bailout, zend_execute_data *frame)
{
	/* A bailout out of the event loop, which runs on the stack of any coroutine that waits, has left it half way. */
	if (EXPECTED(false == fails_alone) || ZEND_ASYNC_IS_SCHEDULER_CONTEXT) {
		return false;
	}

	EG(current_execute_data) = frame;

	if (ZEND_HAS_OOM()) {
		/* The limit may have been passed in C code, and then nothing has reported it yet. */
		zend_handle_delayed_oom();
		EG(delayed_oom).state = ZEND_OOM_STATE_NONE;

		if (EG(exception) != NULL && zend_is_unwind_exit(EG(exception))) {
			zend_clear_exception();
		}
	}

	if (is_bailout) {
		zend_bailout_survived(frame);
	} else {
		/* The unwinding has released everything. The report of the error was a bailout, too. */
		zend_bailout_take_back(frame);
	}

	return true;
}

/* What ends such a coroutine, for whoever awaits it or for the exception handlers of its scope. The error itself has been
 * reported as any fatal error. */
static void coroutine_throw_fatal_error(void)
{
	zend_object *const error = async_new_exception(zend_ce_error, "%s",
		PG(last_error_message) != NULL ? ZSTR_VAL(PG(last_error_message)) : "A fatal error has ended the coroutine");

	if (PG(last_error_file) != NULL) {
		zend_update_property_str(zend_ce_error, error, ZEND_STRL("file"), PG(last_error_file));
		zend_update_property_long(zend_ce_error, error, ZEND_STRL("line"), PG(last_error_lineno));
	}

	async_rethrow_exception(error);
}

ZEND_STACK_ALIGNED void async_coroutine_execute(async_coroutine_t *coroutine)
{
	bool is_bailout = false;
	bool fails_alone;
	volatile bool is_released = false;
	/* The root frame */
	zend_execute_data *const frame = EG(current_execute_data);

	zend_async_waker_t *waker = coroutine->coroutine.waker;

	if (UNEXPECTED(waker == NULL || waker->status == ZEND_ASYNC_WAKER_IGNORED)) {

		/* The scheduler sets an error without a cancellation if there is no fiber for the coroutine. */
		const bool is_ended = ZEND_COROUTINE_IS_CANCELLED(&coroutine->coroutine) || (waker != NULL && waker->error != NULL);

		zend_try
		{
			if (is_ended) {
				coroutine_release_unstarted(coroutine);
			}
		}
		zend_catch
		{
			ZEND_ASYNC_WAKER_DESTROY(&coroutine->coroutine);
			is_bailout = true;
		}
		zend_end_try();

		fails_alone = coroutine_fails_alone(coroutine);

		if (UNEXPECTED(is_bailout || ZEND_HAS_OOM()) && coroutine_survive_fatal_error(fails_alone, is_bailout, frame)) {
			is_bailout = false;
			coroutine_throw_fatal_error();
		}

		zend_try
		{
			if (is_ended) {
				async_coroutine_finalize(coroutine);
			}

			is_released = true;
			coroutine->coroutine.event.dispose(&coroutine->coroutine.event);
		}
		zend_catch
		{
			is_bailout = true;
		}
		zend_end_try();

		goto exit;
	}

	if (UNEXPECTED(waker->status == ZEND_ASYNC_WAKER_WAITING)) {
		zend_error(E_ERROR, "Attempt to resume a coroutine that has not been resolved");
		coroutine->coroutine.event.dispose(&coroutine->coroutine.event);

		if (EXPECTED(ZEND_ASYNC_CURRENT_COROUTINE == &coroutine->coroutine)) {
			ZEND_ASYNC_CURRENT_COROUTINE = NULL;
		}

		return;
	}

	waker->status = ZEND_ASYNC_WAKER_RESULT;
	zend_object *error = waker->error;

	// The Waker object can be destroyed immediately if the result is an error.
	// It will be delivered to the coroutine as an exception.
	if (UNEXPECTED(error)) {
		waker->error = NULL;
		async_rethrow_exception(error);
	}

	zend_async_waker_clean(&coroutine->coroutine);

	ZEND_COROUTINE_SET_STARTED(&coroutine->coroutine);

	/* That of its request, perhaps, before the coroutine got its turn. */
	if (UNEXPECTED(ZEND_ASYNC_G(is_time_limit_passed))) {
		zend_async_time_limit_resume();
	}

	zend_try
	{
		if (EXPECTED(coroutine->coroutine.internal_entry == NULL)) {
			ZEND_ASSERT(coroutine->coroutine.fcall != NULL && "Coroutine function call is not set");
			coroutine->coroutine.fcall->fci.retval = &coroutine->coroutine.result;

			zend_call_function(&coroutine->coroutine.fcall->fci, &coroutine->coroutine.fcall->fci_cache);

			coroutine->coroutine.fcall->fci.retval = NULL;
			coroutine_release_arguments(coroutine->coroutine.fcall);
			zval_ptr_dtor(&coroutine->coroutine.fcall->fci.function_name);
			ZVAL_UNDEF(&coroutine->coroutine.fcall->fci.function_name);
		} else {
			coroutine->coroutine.internal_entry();
		}

		/* Pin fiber_context->execute_data to the current EG so later readers
		 * (getTrace, finally handlers, scope cancel-path) never see a freed frame. */
		if (coroutine->fiber_context != NULL) {
			coroutine->fiber_context->execute_data = EG(current_execute_data);
		}
	}
	zend_catch
	{
		ZEND_ASYNC_WAKER_DESTROY(&coroutine->coroutine);
		is_bailout = true;
	}
	zend_end_try();

	fails_alone = coroutine_fails_alone(coroutine);

	if (UNEXPECTED(is_bailout || ZEND_HAS_OOM()) && coroutine_survive_fatal_error(fails_alone, is_bailout, frame)) {
		is_bailout = false;
		coroutine_throw_fatal_error();
	}

	/* The output buffers that the code has left open: their callbacks are code of the coroutine as well. */
	if (UNEXPECTED(coroutine->coroutine.internal_context != NULL) && UNEXPECTED(php_output_get_level() > 0)) {
		const bool is_completed = async_coroutine_flush_output();

		if (UNEXPECTED(false == is_completed || ZEND_HAS_OOM())) {
			if (coroutine_survive_fatal_error(fails_alone, false == is_completed, frame)) {
				coroutine_throw_fatal_error();
			} else {
				is_bailout = is_bailout || false == is_completed;
			}
		}
	}

	zend_try
	{
		async_coroutine_finalize(coroutine);
		is_released = true;
		OBJ_RELEASE(&coroutine->std);
	}
	zend_catch
	{
		is_bailout = true;
	}
	zend_end_try();

exit:

	/* An error of the finalization: there is nobody left to tell. */
	if (UNEXPECTED(is_bailout || ZEND_HAS_OOM()) && coroutine_survive_fatal_error(fails_alone, is_bailout, frame)) {
		is_bailout = false;

		if (false == is_released) {
			zend_try
			{
				OBJ_RELEASE(&coroutine->std);
			}
			zend_catch
			{
				coroutine_survive_fatal_error(fails_alone, true, frame);
			}
			zend_end_try();
		}
	}

	if (EXPECTED(ZEND_ASYNC_CURRENT_COROUTINE == &coroutine->coroutine)) {
		ZEND_ASYNC_CURRENT_COROUTINE = NULL;
	}

	bool should_start_graceful_shutdown = is_bailout;

	/* A memory-limit error is not a bailout: the engine reports it, unwinds
	 * the coroutine with an exit (EG(delayed_oom), zend_handle_delayed_oom)
	 * and the error state lasts until request shutdown. Function calls fail
	 * silently in that state, so the request ends here, as for a fatal error,
	 * rather than leaving the other coroutines running with no effect. The
	 * engine left the objects of those coroutines their destructors, in case
	 * the error was to end this one alone. */
	if (UNEXPECTED(ZEND_HAS_OOM())) {
		/* The limit may have been passed in C code, and then nothing has reported it yet. */
		zend_handle_delayed_oom();
		zend_objects_store_mark_destructed(&EG(objects_store));
		should_start_graceful_shutdown = true;
		is_bailout = true;
	}

	if (UNEXPECTED(should_start_graceful_shutdown)) {
		/* OOM bailout: allocator is at limit; ZEND_ASYNC_SHUTDOWN() will hit
		 * OOM again and surface a noisy second warning. Skip it. */
		if (!zend_alloc_pop_is_oom()) {
			zend_try
			{
				ZEND_ASYNC_SHUTDOWN();
			}
			zend_catch
			{
				zend_error(E_CORE_WARNING,
						   "A critical error was detected during the initiation of the graceful shutdown mode.");
				zend_bailout();
			}
			zend_end_try();
		}
	}

	if (is_bailout) {
		zend_bailout();
	}
}

/* Marks a spawned coroutine as background work. Called right after the spawn, while the coroutine
 * is in ASYNC_G(coroutines): finalize removes it from there and from the background count. */
void async_coroutine_set_background(async_coroutine_t *coroutine)
{
	if (coroutine->background) {
		return;
	}

	coroutine->background = true;
	ASYNC_G(background_coroutines)++;
}

/* Takes the token that exit() unwinds with out of EG(exception), if it is there. Returns whether it was an exit(): a
 * memory-limit error and a forced termination unwind with it too, and a graceful exit ends only its coroutine. */
static bool coroutine_take_exit(const async_coroutine_t *coroutine)
{
	const zend_object *const token = EG(exception);

	if (EXPECTED(token == NULL) || (false == zend_is_unwind_exit(token) && false == zend_is_graceful_exit(token))) {
		return false;
	}

	const bool is_exit = zend_is_unwind_exit(token) && false == ZEND_HAS_OOM() && false == coroutine->terminated;

	ASYNC_G(exit_called) = ASYNC_G(exit_called) || is_exit;
	zend_clear_exception();

	return is_exit;
}

void async_coroutine_finalize(async_coroutine_t *coroutine)
{
	// Before finalizing the coroutine
	// we check that we're properly finishing the coroutine's execution.
	// The coroutine must not be in the queue!
	if (UNEXPECTED(ZEND_ASYNC_WAKER_IN_QUEUE(coroutine->coroutine.waker))) {
		ZEND_ASYNC_ACT_AS_START(&coroutine->coroutine);
		zend_error(E_CORE_WARNING, "Attempt to finalize a coroutine that is still in the queue");
		ZEND_ASYNC_ACT_AS_END();
	}

	ZEND_COROUTINE_SET_FINISHED(&coroutine->coroutine);

	/* Call switch handlers for coroutine finishing */
	if (UNEXPECTED(coroutine->coroutine.switch_handlers)) {
		ZEND_COROUTINE_FINISH(&coroutine->coroutine);
	}

	bool do_bailout = false;
	/* exit() ends the script, from any coroutine: its unwind ends here and the shutdown follows. */
	bool exit_called = false;
	zend_object **exception_ptr = &EG(exception);
	zend_object *prev_exception = NULL;
	zend_object **prev_exception_ptr = &prev_exception;
	ZEND_ASYNC_ACT_AS_START(&coroutine->coroutine);

	zend_try
	{

		/* Cleanup switch handlers */
		zend_coroutine_switch_handlers_destroy(&coroutine->coroutine);

		// call coroutines handlers
		zend_object *exception = NULL;

		if (UNEXPECTED(*exception_ptr)) {
			if (*prev_exception_ptr) {
				zend_exception_set_previous(*exception_ptr, *prev_exception_ptr);
				*prev_exception_ptr = NULL;
			}

			exception = *exception_ptr;
			GC_ADDREF(exception);

			zend_clear_exception();

			if (zend_is_graceful_exit(exception) || zend_is_unwind_exit(exception)) {
				/* A memory-limit error and a forced termination unwind with the exit token too. */
				exit_called = zend_is_unwind_exit(exception) && false == ZEND_HAS_OOM() && false == coroutine->terminated;
				ASYNC_G(exit_called) = ASYNC_G(exit_called) || exit_called;
				OBJ_RELEASE(exception);
				exception = NULL;
			}
		}

		// The exception or the exit() that ended the coroutine was on its way before the cancellation came.
		if ((exception != NULL || exit_called) && coroutine->cancelled_while_unwinding &&
			coroutine->coroutine.exception != NULL) {
			OBJ_RELEASE(coroutine->coroutine.exception);
			coroutine->coroutine.exception = NULL;
			coroutine_clear_cancelled(coroutine);
		}

		// A cancelled coroutine that awaited the cancelled tasks of a TaskGroup ends by a cancellation too.
		if (exception != NULL && async_coroutine_is_told_to_end(&coroutine->coroutine)) {
			zend_object *cancellation = async_find_only_cancellation(exception);

			if (cancellation != NULL && cancellation != exception) {
				GC_ADDREF(cancellation);
				OBJ_RELEASE(exception);
				exception = cancellation;
			}
		}

		// Hold the exception inside coroutine if it is not NULL.
		if (exception != NULL) {
			if (coroutine->coroutine.exception != NULL) {
				if (false == instanceof_function(exception->ce, ZEND_ASYNC_GET_CE(ZEND_ASYNC_EXCEPTION_CANCELLATION))) {
					zend_exception_set_previous(exception, coroutine->coroutine.exception);
					coroutine->coroutine.exception = exception;
					GC_ADDREF(exception);
				}
			} else {
				coroutine->coroutine.exception = exception;
				GC_ADDREF(exception);
			}
		} else if (coroutine->coroutine.exception != NULL) {
			// If the coroutine has an exception, we keep it.
			exception = coroutine->coroutine.exception;
			GC_ADDREF(exception);
		}

		zend_exception_save_fast(exception_ptr, prev_exception_ptr);
		// Mark second parameter of zend_async_callbacks_notify as ZVAL
		ZEND_ASYNC_EVENT_SET_ZVAL_RESULT(&coroutine->coroutine.event);
		ZEND_COROUTINE_CLR_EXCEPTION_HANDLED(&coroutine->coroutine);
		ZEND_ASYNC_CALLBACKS_NOTIFY(&coroutine->coroutine.event, &coroutine->coroutine.result, exception);

		if (coroutine->late_error_ignored > 0) {
			ZEND_COROUTINE_SET_EXCEPTION_HANDLED(&coroutine->coroutine);
		}

		if (exception != NULL && ZEND_COROUTINE_IS_EXCEPTION_HANDLED(&coroutine->coroutine)) {
			ZEND_ASYNC_EVENT_SET_EXC_CAUGHT(&coroutine->coroutine.event);
		}

		zend_async_callbacks_free(&coroutine->coroutine.event);

		if (coroutine->coroutine.internal_context != NULL) {
			zend_async_coroutine_internal_context_dispose(&coroutine->coroutine);
		}

		// Call finally handlers if any
		if (coroutine->finally_handlers != NULL && zend_hash_num_elements(coroutine->finally_handlers) > 0) {
			coroutine_call_finally_handlers(coroutine);
		}

		ZEND_ASYNC_WAKER_DESTROY(&coroutine->coroutine);

		if (coroutine->coroutine.extended_dispose != NULL) {
			const zend_async_coroutine_dispose dispose = coroutine->coroutine.extended_dispose;
			coroutine->coroutine.extended_dispose = NULL;
			dispose(&coroutine->coroutine);
		}

		/* extended_dispose runs after the notify window, and a thread-pool task
		 * claims its exception from there: unconverted, coroutine_object_destroy()
		 * rethrows it into the worker and the scheduler shuts that thread down. */
		if (exception != NULL && ZEND_COROUTINE_IS_EXCEPTION_HANDLED(&coroutine->coroutine)) {
			ZEND_ASYNC_EVENT_SET_EXC_CAUGHT(&coroutine->coroutine.event);
		}

		zend_exception_restore_fast(exception_ptr, prev_exception_ptr);

		// If the exception was handled by any handler, we do not propagate it further.
		// Cancellation-type exceptions are considered handled in all cases and are not propagated further.
		if (exception != NULL &&
			(ZEND_COROUTINE_IS_EXCEPTION_HANDLED(&coroutine->coroutine) ||
			 instanceof_function(exception->ce, ZEND_ASYNC_GET_CE(ZEND_ASYNC_EXCEPTION_CANCELLATION)))) {
			OBJ_RELEASE(exception);
			exception = NULL;
		}

		// Before the exception leads to graceful termination,
		// we give one last chance to handle it using Scope handlers.
		if (exception != NULL && false == coroutine->exception_refused &&
			ZEND_ASYNC_SCOPE_CATCH(coroutine->coroutine.scope,
								   &coroutine->coroutine,
								   NULL,
								   exception,
								   false,
								   ZEND_ASYNC_SCOPE_IS_DISPOSE_SAFELY(coroutine->coroutine.scope))) {
			ZEND_ASYNC_EVENT_SET_EXC_CAUGHT(&coroutine->coroutine.event);
			OBJ_RELEASE(exception);
			exception = NULL;
		}

		/* A handler of the scope has called exit(): what follows is not done over a pending token. */
		exit_called = coroutine_take_exit(coroutine) || exit_called;

		/* A handler has thrown an exception of its own. That is not what an await() of the coroutine gives, so nobody can
		 * take it any more. */
		const bool is_from_handler = exception != NULL && EG(exception) != NULL;

		if (UNEXPECTED(is_from_handler)) {
			exception = zend_exception_merge(exception, true, true);
		}

		/* Nobody else holds the coroutine, and its object goes next. What it owns is released while it is still in its
		 * scope: whoever waits for the scope waits for the destructors too. */
		if (GC_REFCOUNT(&coroutine->std) == 1 && coroutine_has_values(coroutine) &&
			false == ZEND_COROUTINE_IS_FIBER(&coroutine->coroutine)) {
			zval values[COROUTINE_VALUES_MAX];
			async_release_values(values, coroutine_take_values(coroutine, values), coroutine->coroutine.scope);
		}

		// Notify the async scope that the coroutine has finished.
		// For the Scheduler, the coroutine's Scope may be undefined.
		if (EXPECTED(coroutine->coroutine.scope != NULL)) {
			async_scope_notify_coroutine_finished(coroutine);
			coroutine->coroutine.scope = NULL;
		}

		// No outside reference to the handle means no late await() can ever observe
		// the exception, so surface it immediately as a fire-and-forget safety net.
		// Fiber-backed coroutines also surface eagerly: the fiber awaits via its
		// yield_event, not the coroutine handle, so a late await() never arrives.
		// Otherwise the handle is alive and the exception waits for await() or dtor.
		if (exception != NULL && (is_from_handler || GC_REFCOUNT(&coroutine->std) <= 1 ||
								  ZEND_COROUTINE_IS_MAIN(&coroutine->coroutine) ||
								  ZEND_COROUTINE_IS_FIBER(&coroutine->coroutine))) {
			ZEND_ASYNC_EVENT_SET_EXC_CAUGHT(&coroutine->coroutine.event);
			async_rethrow_exception(exception);
		} else if (exception != NULL) {
			coroutine_track_unobserved_exception(coroutine);
			OBJ_RELEASE(exception);
			exception = NULL;
		}
	}
	zend_catch
	{
		do_bailout = true;

		/* It may have ended code that waited here, for a timer that would keep the event loop alive. */
		ZEND_ASYNC_WAKER_DESTROY(&coroutine->coroutine);
		ZEND_COROUTINE_CLR_IN_HANDLER(&coroutine->coroutine);

		/* It may have left the loop over the callbacks. */
		coroutine->coroutine.event.callbacks.current_iterator = NULL;
		zend_async_callbacks_free(&coroutine->coroutine.event);

		/* The fatal error takes the place of an exception that a handler of the scope was called for. */
		ZEND_ASYNC_EVENT_SET_EXC_CAUGHT(&coroutine->coroutine.event);
	}
	zend_end_try();

	/* Whoever has made the coroutine keeps pointers that end here: the HTTP server does to a request. */
	if (UNEXPECTED(do_bailout && coroutine->coroutine.extended_dispose != NULL)) {
		const zend_async_coroutine_dispose dispose = coroutine->coroutine.extended_dispose;
		coroutine->coroutine.extended_dispose = NULL;

		zend_try
		{
			dispose(&coroutine->coroutine);
		}
		zend_end_try();
	}

	/* The calls that did not return may keep the coroutine for good, and whoever waits for the scope would wait for it. */
	if (UNEXPECTED(do_bailout && coroutine_fails_alone(coroutine) && coroutine->coroutine.scope != NULL)) {
		async_scope_notify_coroutine_finished(coroutine);
		coroutine->coroutine.scope = NULL;
	}

	exit_called = coroutine_take_exit(coroutine) || exit_called;

	if (EXPECTED(ZEND_ASYNC_SCHEDULER != &coroutine->coroutine)) {
		// Permanently remove the coroutine from the Scheduler.
		if (UNEXPECTED(zend_hash_index_del(&ASYNC_G(coroutines), coroutine->std.handle) == FAILURE)) {
			zend_error(E_CORE_ERROR, "Failed to remove coroutine from the list");
		}

		// Decrease the active coroutine count if the coroutine is not a zombie.
		if (false == ZEND_COROUTINE_IS_ZOMBIE(&coroutine->coroutine)) {
			ZEND_ASYNC_DECREASE_COROUTINE_COUNT
		}

		if (UNEXPECTED(coroutine->background)) {
			coroutine->background = false;
			ASYNC_G(background_coroutines)--;
		}

		if (UNEXPECTED(coroutine->orphan_cancelled)) {
			coroutine->orphan_cancelled = false;
			ASYNC_G(orphan_cancelled_count)--;

			// The timer is an event: left armed, it would keep the process waiting for nobody.
			if (ASYNC_G(orphan_cancelled_count) == 0 && false == ZEND_ASYNC_GRACEFUL_SHUTDOWN) {
				async_shutdown_timer_stop();
			}
		}
	}

	if (zend_hash_num_elements(&ASYNC_G(coroutines)) == 0) {
		async_shutdown_timer_stop();
	}

	/* After the removal above: the shutdown cancels every coroutine still listed. A coroutine that
	 * exits while the shutdown already unwinds it only ends itself. */
	if (UNEXPECTED(exit_called && false == do_bailout && false == ZEND_ASYNC_GRACEFUL_SHUTDOWN)) {
		ZEND_ASYNC_SHUTDOWN();
	}

	coroutine->fiber_context = NULL;
	ZEND_ASYNC_ACT_AS_END();

	if (UNEXPECTED(do_bailout)) {
		zend_bailout();
	}
}

/**
 * The function suspends the execution of the coroutine and triggers a switch to another one.
 * After calling this function, you must properly clean up the coroutine waker object
 * (example zend_async_waker_clean).
 *
 * @param from_main For main coroutine
 * @param is_bailout Whether this is called during bailout
 */
#define COROUTINE_REPORTED_GENERATIONS 2

static zend_always_inline bool coroutine_scheduler_has_work(void)
{
	return circular_buffer_is_not_empty(&ASYNC_G(microtasks)) || zend_hash_num_elements(&ASYNC_G(coroutines)) > 0;
}

bool async_coroutine_suspend(const bool from_main, const bool is_bailout)
{
	if (UNEXPECTED(from_main)) {
		/* The pass that php_request_shutdown() makes after the destructors is the last point where a
		 * kept handle's exception can still be reported; the pass after the script is too early, as
		 * a shutdown function or a destructor may still await it. A user handler may start async
		 * work, so the scheduler runs again until a report leaves nothing to run. */
		bool report = (EG(flags) & EG_FLAGS_IN_SHUTDOWN) && async_can_report_exception();
#ifdef EG_FLAGS_BEFORE_DESTRUCTORS
		/* The pass after the shutdown functions: a destructor may still await the handle. */
		report = report && false == (EG(flags) & EG_FLAGS_BEFORE_DESTRUCTORS);
#endif
		/* The first generation goes to set_exception_handler(), the second, failures of reporting the
		 * first, is fatal; later ones are dropped, or a report that fails again never ends. */
		uint32_t generation = 0;
		/* The same for the exception that has ended the script: a failure of what the handler has started is fatal, and so is
		 * what has cut the handler off. */
		bool is_handler_called = false;
		bool result = true;

		bool with_bailout = is_bailout;

		/* A memory-limit error of the main script is a fatal error, and unwinds it with an exit. */
		if (UNEXPECTED(ZEND_HAS_OOM())) {
			zend_objects_store_mark_destructed(&EG(objects_store));
			with_bailout = true;
		}

		/* A callback that ends fatally takes the coroutines it has started with it. */
		if ((EG(flags) & EG_FLAGS_IN_SHUTDOWN) && ZEND_ASYNC_CURRENT_COROUTINE == NULL
				&& false == async_scheduler_flush_output_at_shutdown()) {
			with_bailout = true;
		}

		do {
			// If the Scheduler was never used, it means no coroutines were created,
			// so execution can be finished without doing anything.
			if (coroutine_scheduler_has_work()) {
				result = async_scheduler_main_coroutine_suspend(with_bailout);
			}

			if (UNEXPECTED(EG(flags) & EG_FLAGS_EXCEPTION_HANDLER_CUT_OFF)) {
				EG(flags) &= ~EG_FLAGS_EXCEPTION_HANDLER_CUT_OFF;
				is_handler_called = true;
			}

			/* An uncaught exception of a coroutine has ended the script. Zend calls the handler for one of the main script
			 * only. */
			const bool is_uncaught = EG(exception) != NULL && false == is_handler_called
					&& Z_TYPE(EG(user_exception_handler)) != IS_UNDEF;

			if (false == is_uncaught
				&& (false == report || zend_hash_num_elements(&ASYNC_G(unobserved_exceptions)) == 0)) {
				break;
			}

			if (false == is_uncaught && generation >= COROUTINE_REPORTED_GENERATIONS) {
				coroutine_drop_unobserved_exceptions();
				continue;
			}

			/* A handler that fails fatally bails out, possibly with the scheduler it started still
			 * running: it gets its bailout pass, as main/main.c gives the script, or its timers fire
			 * after the object store is gone. */
			bool do_bailout = false;

			zend_try
			{
				if (is_uncaught) {
					zend_user_exception_handler();
				} else {
					async_coroutine_report_unobserved_exceptions(generation == 0);
				}
			}
			zend_catch
			{
				do_bailout = true;
			}
			zend_end_try();

			if (UNEXPECTED(do_bailout)) {
				if (coroutine_scheduler_has_work()) {
					async_scheduler_main_coroutine_suspend(true);
				}

				zend_bailout();
			}

			if (is_uncaught) {
				is_handler_called = true;
				result = EG(exception) == NULL;
			} else {
				generation++;
			}

			/* An exit() of the handler ends the coroutines that it has started as any exit() does. */
		} while ((EG(exception) == NULL || (zend_is_unwind_exit(EG(exception)) && coroutine_scheduler_has_work()))
				 && (coroutine_scheduler_has_work() || zend_hash_num_elements(&ASYNC_G(unobserved_exceptions)) > 0));

		/* The status is set, and nothing is left to unwind. */
		if (UNEXPECTED(EG(exception) != NULL && zend_is_unwind_exit(EG(exception)))) {
			zend_clear_exception();
			result = false;
		}

		return result;
	}

	return async_scheduler_coroutine_suspend();
}

bool async_coroutine_resume(zend_coroutine_t *coroutine, zend_object *error, const bool transfer_error)
{
	zend_async_waker_t *waker = coroutine->waker;

	if (UNEXPECTED(waker == NULL ||
				(waker->status == ZEND_ASYNC_WAKER_NO_STATUS && !ZEND_ASYNC_SCHEDULER_CONTEXT))) {
		async_throw_error("Cannot resume a coroutine that has not been suspended");
		return false;
	}

	if (error != NULL) {
		if (waker->error != NULL) {

			/* The tasks of a TaskGroup are cancelled with the coroutine that awaits them: their
			 * CompositeException does not replace its cancellation. */
			if (async_find_only_cancellation(error) == NULL) {
				zend_exception_set_previous(error, waker->error);
				waker->error = error;

				if (false == transfer_error) {
					GC_ADDREF(error);
				}
			} else {
				if (transfer_error) {
					OBJ_RELEASE(error);
				}
			}
		} else {
			waker->error = error;

			if (false == transfer_error) {
				GC_ADDREF(error);
			}
		}
	}

	if (UNEXPECTED(waker->status == ZEND_ASYNC_WAKER_QUEUED)) {
		return true;
	}

	const bool in_scheduler_context = ZEND_ASYNC_SCHEDULER_CONTEXT;

	// **Short execution path**:
	// If the event handlers are running under the scheduler
	// And this is the current coroutine
	// There is no point in returning it to the queue,
	// we will execute it immediately!
	if (UNEXPECTED(in_scheduler_context && coroutine == ZEND_ASYNC_CURRENT_COROUTINE)) {
		const bool was_waiting = waker->status != ZEND_ASYNC_WAKER_NO_STATUS;
		waker->status = ZEND_ASYNC_WAKER_RESULT;
		if (was_waiting) {
			ZEND_ASYNC_WAKER_CLEAN_EVENTS(coroutine->waker);
		}
		return true;
	}

	if (UNEXPECTED(circular_buffer_push_ptr_with_resize(&ASYNC_G(coroutine_queue), coroutine)) == FAILURE) {
		async_throw_error("Failed to enqueue coroutine");
		return false;
	}

	waker->status = ZEND_ASYNC_WAKER_QUEUED;

	// Add to resumed_coroutines queue for event cleanup
	if (in_scheduler_context) {
		circular_buffer_push_ptr_with_resize(&ASYNC_G(resumed_coroutines), coroutine);
	} else if (coroutine->waker != NULL) {
		ZEND_ASYNC_WAKER_CLEAN_EVENTS(coroutine->waker);
	}

	return true;
}

/* Whether the function of the running coroutine has ended, and only what it held is released: its variables, its
 * closure, with the destructors that this runs. */
static bool coroutine_is_body_over(const zend_coroutine_t *coroutine)
{
	if (coroutine->internal_entry != NULL || coroutine->fcall == NULL || false == ZEND_COROUTINE_IS_STARTED(coroutine)) {
		return false;
	}

	const zend_execute_data *frame = EG(current_execute_data);

	if (async_is_root_frame(frame)) {
		return true;
	}

	while (frame != NULL && false == async_is_root_frame(frame->prev_execute_data)) {
		frame = frame->prev_execute_data;
	}

	/* There is no handler to compare with for a call through __call(). */
	const zend_function *const function = coroutine->fcall->fci_cache.function_handler;

	return frame != NULL && function != NULL && frame->func != function;
}

void async_coroutine_disposal_begin(async_coroutine_disposal_t *disposal)
{
	zend_coroutine_t *const coroutine = ZEND_ASYNC_CURRENT_COROUTINE;

	disposal->coroutine = coroutine;

	if (coroutine != NULL) {
		disposal->exception = coroutine->exception;
		disposal->was_cancelled = ZEND_COROUTINE_IS_CANCELLED(coroutine);
		disposal->was_marked = ((async_coroutine_t *) coroutine)->cancelled_while_unwinding;
		coroutine->exception = NULL;
	}
}

/* Unless something else has cancelled the coroutine: a thrown cancellation, or the safe one that makes a zombie. */
static void coroutine_clear_cancelled(async_coroutine_t *coroutine)
{
	if (false == coroutine->cancellation_thrown && false == ZEND_COROUTINE_IS_ZOMBIE(&coroutine->coroutine)) {
		coroutine->coroutine.event.flags &= ~ZEND_COROUTINE_F_CANCELLED;
	}
}

void async_coroutine_cancelled_while_unwinding(zend_coroutine_t *coroutine)
{
	((async_coroutine_t *) coroutine)->cancelled_while_unwinding = true;
}

void async_coroutine_disposal_end(const async_coroutine_disposal_t *disposal)
{
	async_coroutine_t *const coroutine = (async_coroutine_t *) disposal->coroutine;

	if (coroutine == NULL) {
		return;
	}

	zend_object *const cancellation = coroutine->coroutine.exception;

	if (EXPECTED(cancellation == NULL)) {
		coroutine->coroutine.exception = disposal->exception;
		return;
	}

	if (disposal->exception == NULL && false == coroutine_is_body_over(&coroutine->coroutine)) {
		return;
	}

	coroutine->coroutine.exception = disposal->exception;
	coroutine->cancelled_while_unwinding = disposal->was_marked;
	OBJ_RELEASE(cancellation);

	if (false == disposal->was_cancelled) {
		coroutine_clear_cancelled(coroutine);
	}
}

/* A zombie has already left the active count: a repeated safe cancellation must not take another one out. */
static void coroutine_become_zombie(zend_coroutine_t *coroutine)
{
	if (false == ZEND_COROUTINE_IS_ZOMBIE(coroutine)) {
		async_scope_mark_coroutine_zombie((async_coroutine_t *) coroutine);
		ZEND_ASYNC_DECREASE_COROUTINE_COUNT
	}
}

bool async_coroutine_cancel(zend_coroutine_t *zend_coroutine,
							zend_object *error,
							bool transfer_error,
							const bool is_safely)
{
	transfer_error = error != NULL ? transfer_error : false;

	ZEND_ASSERT(zend_coroutine != ZEND_ASYNC_SCHEDULER && "A Scheduler coroutine cannot be canceled");

	// If the coroutine finished, do nothing.
	if (ZEND_COROUTINE_IS_FINISHED(zend_coroutine)) {
		/* Its exception handler may still wait, and goes on as a zombie: it does not keep the process alive alone. */
		if (is_safely && async_coroutine_is_end_waiting(zend_coroutine)) {
			coroutine_become_zombie(zend_coroutine);
		}

		if (transfer_error && error != NULL) {
			OBJ_RELEASE(error);
		}

		return true;
	}

	// An attempt to cancel a coroutine that is currently running.
	// In this case, nothing actually happens immediately;
	// however, the coroutine is marked as having been cancelled,
	// and the cancellation exception is stored as its result.
	//
	// `zend_coroutine->waker->status == ZEND_ASYNC_WAKER_WAITING`
	// The condition means: exclude the coroutine if it is in a waiting state.
	//
	// **Explanation:**
	// ZEND_ASYNC_CURRENT_COROUTINE may point to a coroutine that is waiting
	// for an event but has not yet switched. Canceling such a coroutine
	// is performed in the usual way.
	//
	// A QUEUED waker is the same case: suspend() or delay(0) has put the coroutine
	// back into the queue and it is switching out. Marked only, it would never see
	// the cancellation, since nothing is thrown at its next resume.
	//
	if (UNEXPECTED(zend_coroutine == ZEND_ASYNC_CURRENT_COROUTINE &&
				   false == (zend_coroutine->waker != NULL &&
							 (zend_coroutine->waker->status == ZEND_ASYNC_WAKER_WAITING ||
							  zend_coroutine->waker->status == ZEND_ASYNC_WAKER_QUEUED)))) {

		ZEND_COROUTINE_SET_CANCELLED(zend_coroutine);

		if (zend_coroutine->exception == NULL) {
			zend_coroutine->exception = error;

			if (error && false == transfer_error) {
				GC_ADDREF(error);
			}
		} else if (transfer_error) {
			OBJ_RELEASE(error);
		}

		if (zend_coroutine->exception == NULL) {
			zend_coroutine->exception = async_new_exception(async_ce_cancellation_exception, "Coroutine cancelled");
		}

		return true;
	}

	zend_async_waker_t *waker = zend_async_waker_define(zend_coroutine);

	const bool is_error_null = (error == NULL);

	if (is_error_null) {
		error = async_new_exception(async_ce_cancellation_exception, "Coroutine cancelled");
		transfer_error = true;
		if (UNEXPECTED(EG(exception))) {
			return false;
		}
	}

	// If the coroutine is currently protected from cancellation, defer the cancellation.
	if (ZEND_COROUTINE_IS_PROTECTED(zend_coroutine)) {
		async_coroutine_t *coroutine = (async_coroutine_t *) zend_coroutine;

		if (coroutine->deferred_cancellation == NULL) {
			coroutine->deferred_cancellation = error;

			if (false == transfer_error) {
				GC_ADDREF(error);
			}
		} else if (transfer_error) {
			OBJ_RELEASE(error);
		}

		return true;
	}

	bool was_cancelled = ZEND_COROUTINE_IS_CANCELLED(zend_coroutine);
	ZEND_COROUTINE_SET_CANCELLED(zend_coroutine);

	if (false == ZEND_COROUTINE_IS_STARTED(zend_coroutine)) {

		if (false == ZEND_ASYNC_WAKER_IN_QUEUE(waker)) {
			//
			// Situation: the coroutine is not in the queue, but a cancellation is requested.
			// It might seem like we can simply remove the coroutine,
			// but doing so would break the flow of the coroutine's handlers.
			// Therefore, to normalize the flow,
			// we place the coroutine in the queue with a status of ignored,
			// so that the flow is executed correctly.
			//
			// The only reference of a Fiber's coroutine belongs to the Fiber or to a handle
			// taken from it, so the queue needs one of its own.
			//
			if (ZEND_COROUTINE_IS_FIBER(zend_coroutine)) {
				ZEND_ASYNC_EVENT_ADD_REF(&zend_coroutine->event);
			}

			async_scheduler_coroutine_enqueue(zend_coroutine);
		}

		waker->status = ZEND_ASYNC_WAKER_IGNORED;

		//
		// Exception override:
		// If the coroutine already has an exception
		// and it's a cancellation exception, then nothing needs to be done.
		// In any other case, the cancellation exception overrides the existing exception.
		//
		ZEND_ASYNC_WAKER_APPLY_CANCELLATION(waker, error, transfer_error);
		return async_scheduler_coroutine_enqueue(zend_coroutine);
	}

	// In safely mode, we don't forcibly terminate the coroutine,
	// but we do mark it as a Zombie.
	if (is_safely) {
		coroutine_become_zombie(zend_coroutine);

		if (transfer_error && error != NULL) {
			OBJ_RELEASE(error);
		}

		return true;
	}

	((async_coroutine_t *) zend_coroutine)->cancellation_thrown = true;

	/* An exit, which no catch block may take, is not replaced: it unwinds a destroyed Fiber. */
	if (was_cancelled && waker->error != NULL &&
		(instanceof_function(waker->error->ce, ZEND_ASYNC_GET_CE(ZEND_ASYNC_EXCEPTION_CANCELLATION))
			|| zend_is_graceful_exit(waker->error) || zend_is_unwind_exit(waker->error))) {
		if (transfer_error) {
			OBJ_RELEASE(error);
		}
	} else {
		ZEND_ASYNC_WAKER_APPLY_CANCELLATION(waker, error, transfer_error);
	}

	return async_scheduler_coroutine_enqueue(zend_coroutine);
}

void async_coroutine_throw_deferred_cancellation(async_coroutine_t *coroutine)
{
	if (EXPECTED(coroutine->deferred_cancellation == NULL)) {
		return;
	}

	ZEND_COROUTINE_SET_CANCELLED(&coroutine->coroutine);
	coroutine->cancellation_thrown = true;
	async_rethrow_exception(coroutine->deferred_cancellation);
	coroutine->deferred_cancellation = NULL;
}

bool async_hold_cancellation(const bool hold)
{
	zend_coroutine_t *const coroutine = ZEND_ASYNC_CURRENT_COROUTINE;

	if (false == hold) {
		ZEND_COROUTINE_CLR_PROTECTED(coroutine);
		async_coroutine_throw_deferred_cancellation((async_coroutine_t *) coroutine);
		return false;
	}

	if (coroutine == NULL || coroutine == ZEND_ASYNC_SCHEDULER || ZEND_COROUTINE_IS_PROTECTED(coroutine)) {
		return false;
	}

	ZEND_COROUTINE_SET_PROTECTED(coroutine);

	return true;
}

/*
 * Forced termination of coroutines that outlive their cancellation.
 *
 * A coroutine that catches the cancellation in a retry loop never ends, and a
 * graceful shutdown, a scope drain or a process left with only zombies would
 * wait for it forever. Once
 * async.shutdown_grace runs out, such a coroutine is resumed with the exit
 * token (zend_create_unwind_exit): no catch block can take it, finally blocks
 * are skipped, destructors still run. A cancellation that can be caught cannot
 * end a coroutine that catches everything; exit() is the only unwinding PHP
 * code cannot stop.
 */
void async_coroutine_terminate(zend_coroutine_t *coroutine, zend_object *exit_token)
{
	if (ZEND_COROUTINE_IS_FINISHED(coroutine)) {
		if (async_coroutine_is_end_waiting(coroutine)) {
			((async_coroutine_t *) coroutine)->terminated = true;
			ZEND_ASYNC_RESUME_WITH_ERROR(coroutine, exit_token, false);
		}

		return;
	}

	// It never ran, so it has nothing to catch with: an ordinary cancellation ends it.
	if (false == ZEND_COROUTINE_IS_STARTED(coroutine)) {
		ZEND_ASYNC_CANCEL(coroutine, NULL, false);
		return;
	}

	if (ZEND_COROUTINE_IS_PROTECTED(coroutine)) {
		ZEND_COROUTINE_CLR_PROTECTED(coroutine);
	}

	((async_coroutine_t *) coroutine)->terminated = true;

	// The exit token leaves no result behind: an awaiter has to read the end as a cancellation.
	if (coroutine->exception == NULL) {
		coroutine->exception = async_new_exception(async_ce_cancellation_exception, "Coroutine terminated");
	}

	ZEND_ASYNC_CANCEL(coroutine, exit_token, false);
}

///////////////////////////////////////////////////////////
/// 4. Event System Interface
///////////////////////////////////////////////////////////

static bool coroutine_event_start(zend_async_event_t *event)
{
	return true;
}

static bool coroutine_event_stop(zend_async_event_t *event)
{
	// Empty implementation - coroutines don't need explicit stop
	return true;
}

static bool coroutine_add_callback(zend_async_event_t *event, zend_async_event_callback_t *callback)
{
	return zend_async_callbacks_push(event, callback);
}

static bool coroutine_del_callback(zend_async_event_t *event, zend_async_event_callback_t *callback)
{
	return zend_async_callbacks_remove(event, callback);
}

/**
 * The method allows you to retrieve the results of a coroutine once it has completed.
 * The method can only be called if the coroutine has completed; otherwise, it does nothing.
 *
 * @param event The coroutine event to replay.
 * @param callback The callback to call with the result and exception (can be NULL).
 * @param result The result to copy into, if not NULL.
 * @param exception The exception to set, if not NULL.
 */
static bool coroutine_replay(zend_async_event_t *event,
							 zend_async_event_callback_t *callback,
							 zval *result,
							 zend_object **exception)
{
	async_coroutine_t *coroutine = (async_coroutine_t *) event;

	if (UNEXPECTED(false == ZEND_COROUTINE_IS_FINISHED(&coroutine->coroutine))) {
		ZEND_ASSERT("Cannot replay coroutine, because the coroutine is not finished");
		return false;
	}

	if (callback != NULL) {
		callback->callback(event, callback, &coroutine->coroutine.result, coroutine->coroutine.exception);
		return true;
	}

	if (result != NULL) {
		ZVAL_COPY(result, &coroutine->coroutine.result);
	}

	if (exception == NULL && coroutine->coroutine.exception != NULL) {
		GC_ADDREF(coroutine->coroutine.exception);
		async_rethrow_exception(coroutine->coroutine.exception);
	} else if (exception != NULL && coroutine->coroutine.exception != NULL) {
		*exception = coroutine->coroutine.exception;
		GC_ADDREF(*exception);
	}

	return coroutine->coroutine.exception != NULL || Z_TYPE(coroutine->coroutine.result) != IS_UNDEF;
}

static zend_string *coroutine_info(zend_async_event_t *event)
{
	const async_coroutine_t *coroutine = (async_coroutine_t *) event;

	zend_string *zend_coroutine_name = zend_coroutine_callable_name(&coroutine->coroutine);
	zend_string *result;

	if (ZEND_COROUTINE_SUSPENDED(&coroutine->coroutine)) {
		result = zend_strpprintf(0,
								 "Coroutine %d spawned at %s:%d, suspended at %s:%d (%s)",
								 coroutine->std.handle,
								 coroutine->coroutine.filename ? ZSTR_VAL(coroutine->coroutine.filename) : "",
								 coroutine->coroutine.lineno,
								 coroutine->waker.filename ? ZSTR_VAL(coroutine->waker.filename) : "",
								 coroutine->waker.lineno,
								 ZSTR_VAL(zend_coroutine_name));
	} else {
		result = zend_strpprintf(0,
								 "Coroutine %d spawned at %s:%d (%s)",
								 coroutine->std.handle,
								 coroutine->coroutine.filename ? ZSTR_VAL(coroutine->coroutine.filename) : "",
								 coroutine->coroutine.lineno,
								 ZSTR_VAL(zend_coroutine_name));
	}

	zend_string_release(zend_coroutine_name);
	return result;
}

static bool coroutine_dispose(zend_async_event_t *event)
{
	async_coroutine_t *coroutine = (async_coroutine_t *) event;
	OBJ_RELEASE(&coroutine->std);
	return true;
}

///////////////////////////////////////////////////////////
/// 5. Context Management API
///////////////////////////////////////////////////////////

bool async_coroutine_context_set(zend_coroutine_t *z_coroutine, zval *key, zval *value)
{
	async_coroutine_t *coroutine =
			(async_coroutine_t *) (z_coroutine != NULL ? z_coroutine : ZEND_ASYNC_CURRENT_COROUTINE);

	if (UNEXPECTED(coroutine == NULL || coroutine->coroutine.context == NULL)) {
		return false;
	}

	coroutine->coroutine.context->set(coroutine->coroutine.context, key, value);
	return true;
}

bool async_coroutine_context_get(zend_coroutine_t *z_coroutine, zval *key, zval *result)
{
	async_coroutine_t *coroutine =
			(async_coroutine_t *) (z_coroutine != NULL ? z_coroutine : ZEND_ASYNC_CURRENT_COROUTINE);

	if (UNEXPECTED(coroutine == NULL || coroutine->coroutine.context == NULL)) {
		if (result != NULL) {
			ZVAL_NULL(result);
		}
		return false;
	}

	return coroutine->coroutine.context->find(coroutine->coroutine.context, key, result, false);
}

bool async_coroutine_context_has(zend_coroutine_t *z_coroutine, zval *key)
{
	async_coroutine_t *coroutine =
			(async_coroutine_t *) (z_coroutine != NULL ? z_coroutine : ZEND_ASYNC_CURRENT_COROUTINE);

	if (UNEXPECTED(coroutine == NULL || coroutine->coroutine.context == NULL)) {
		return false;
	}

	return coroutine->coroutine.context->find(coroutine->coroutine.context, key, NULL, false);
}

bool async_coroutine_context_delete(zend_coroutine_t *z_coroutine, zval *key)
{
	async_coroutine_t *coroutine =
			(async_coroutine_t *) (z_coroutine != NULL ? z_coroutine : ZEND_ASYNC_CURRENT_COROUTINE);

	if (UNEXPECTED(coroutine == NULL || coroutine->coroutine.context == NULL)) {
		return false;
	}

	return coroutine->coroutine.context->unset(coroutine->coroutine.context, key);
}

///////////////////////////////////////////////////////////
/// 6. Finally Handler System
///////////////////////////////////////////////////////////

static zend_result finally_handlers_iterator_handler(async_iterator_t *iterator, zval *current, zval *key)
{
	finally_handlers_context_t *context = (finally_handlers_context_t *) iterator->extended_data;
	zval rv;
	ZVAL_UNDEF(&rv);
	call_user_function(NULL, NULL, current, &rv, context->params_count, context->params);
	zval_ptr_dtor(&rv);
	ZVAL_UNDEF(&rv);

	zend_object **exception_ptr = &EG(exception);

	// Check for exceptions after handler execution
	if (UNEXPECTED(*exception_ptr)) {
		zend_object *prev_exception = NULL;
		zend_object **prev_exception_ptr = &prev_exception;
		zend_exception_save_fast(exception_ptr, prev_exception_ptr);
		zend_exception_restore_fast(exception_ptr, prev_exception_ptr);
		zend_object *current_exception = *exception_ptr;
		GC_ADDREF(current_exception);
		zend_clear_exception();

		// Check for graceful/unwind exit exceptions
		if (zend_is_graceful_exit(current_exception) || zend_is_unwind_exit(current_exception)) {
			// Release CompositeException if exists
			if (context->composite_exception) {
				OBJ_RELEASE(context->composite_exception);
				context->composite_exception = NULL;
			}
			// Throw graceful/unwind exit and stop iteration
			async_rethrow_exception(current_exception);
			return SUCCESS;
		}

		// A handler that was cancelled has not failed
		if (async_coroutine_is_told_to_end(ZEND_ASYNC_CURRENT_COROUTINE)
			&& async_find_only_cancellation(current_exception) != NULL) {
			OBJ_RELEASE(current_exception);
			return SUCCESS;
		}

		// Handle regular exceptions
		if (context->composite_exception == NULL) {
			context->composite_exception = current_exception;
		} else if (!instanceof_function(context->composite_exception->ce, async_ce_composite_exception)) {
			// Create CompositeException and add first exception
			zend_object *composite_exception = async_new_composite_exception();
			if (UNEXPECTED(composite_exception == NULL)) {
				// If we can't create CompositeException, throw the current one
				async_rethrow_exception(current_exception);
				return SUCCESS;
			}

			async_composite_exception_add_exception(composite_exception, context->composite_exception, true);
			async_composite_exception_add_exception(composite_exception, current_exception, true);
			context->composite_exception = composite_exception;
		} else {
			// Add exception to existing CompositeException
			async_composite_exception_add_exception(context->composite_exception, current_exception, true);
		}
	}

	return SUCCESS;
}

/* In the last coroutine and not when the scheduler drops the iterator: destructors of what the handlers captured may
 * wait. */
static void finally_handlers_iterator_release_array(zend_async_iterator_t *zend_iterator)
{
	async_iterator_t *const iterator = (async_iterator_t *) zend_iterator;
	const zval handlers = iterator->array;

	if (iterator->hash_iterator != -1) {
		zend_hash_iterator_del(iterator->hash_iterator);
		iterator->hash_iterator = -1;
	}

	ZVAL_UNDEF(&iterator->array);
	async_release_values(&handlers, 1, iterator->scope);
}

static void finally_handlers_iterator_dtor(zend_async_iterator_t *zend_iterator)
{
	async_iterator_t *iterator = (async_iterator_t *) zend_iterator;

	if (UNEXPECTED(iterator->extended_data == NULL)) {
		return;
	}

	finally_handlers_context_t *context = iterator->extended_data;
	async_scope_t *scope = (async_scope_t *) context->scope;
	context->scope = NULL;

	// Throw CompositeException if any exceptions were collected
	if (context->composite_exception != NULL) {
		zend_coroutine_t *const current = ZEND_ASYNC_IS_SCHEDULER_CONTEXT ? NULL : ZEND_ASYNC_CURRENT_COROUTINE;
		const bool was_cancelled = current != NULL && current->exception != NULL;

		// The handlers of a scope, a TaskGroup or a thread belong to no coroutine: the current one, the last
		// of those started for them, is reported then.
		zend_coroutine_t *coroutine =
				context->coroutine != NULL ? &context->coroutine->coroutine : ZEND_ASYNC_CURRENT_COROUTINE;

		if (ZEND_ASYNC_SCOPE_CATCH(&scope->scope,
								   coroutine,
								   NULL,
								   context->composite_exception,
								   false,
								   ZEND_ASYNC_SCOPE_IS_DISPOSE_SAFELY(&scope->scope))) {
			OBJ_RELEASE(context->composite_exception);
			context->composite_exception = NULL;
		} else {
			/* What a handler of the scope has thrown takes its place. The end of the coroutine does not call the
			 * handlers again. */
			context->composite_exception = zend_exception_merge(context->composite_exception, true, true);

			if (current != NULL) {
				((async_coroutine_t *) current)->exception_refused = true;
			}

			/* The failure has cancelled the scope, and this coroutine is in it. */
			if (current != NULL && false == was_cancelled && current->exception != NULL) {
				async_coroutine_cancelled_while_unwinding(current);
			}
		}
	}

	zend_object *composite_exception = context->composite_exception;
	context->composite_exception = NULL;

	if (context->dtor != NULL) {
		context->dtor(context);
		context->dtor = NULL;
	}

	// Free the context
	efree(context);
	iterator->extended_data = NULL;

	scope->finally_iterators--;
	ZEND_ASYNC_SCOPE_RELEASE(&scope->scope);

	if (composite_exception != NULL) {
		async_rethrow_exception(composite_exception);
	}

	//
	// If everything is correct,
	// the Scope will destroy itself as soon as the coroutine created within it completes execution.
	// Therefore, there's no point in taking additional actions to clean up resources.
	//
}

bool async_in_finally_handlers(void)
{
	return ZEND_ASYNC_GRACEFUL_SHUTDOWN && false == ASYNC_G(shutdown_grace_over) &&
			ZEND_ASYNC_CURRENT_COROUTINE != NULL &&
			((async_coroutine_t *) ZEND_ASYNC_CURRENT_COROUTINE)->runs_finally_handlers;
}

bool async_call_finally_handlers(HashTable *finally_handlers, finally_handlers_context_t *context, int32_t priority)
{
	if (finally_handlers == NULL || zend_hash_num_elements(finally_handlers) == 0) {
		return false;
	}

	// Create a special child scope for finally handlers
	zend_async_scope_t *child_scope = ZEND_ASYNC_NEW_SCOPE(context->scope);
	if (UNEXPECTED(child_scope == NULL)) {
		return false;
	}

	zval handlers;
	ZVAL_ARR(&handlers, finally_handlers);

	async_iterator_t *iterator =
			async_iterator_new(&handlers, NULL, NULL, finally_handlers_iterator_handler, child_scope, 0, priority, 0);

	zval_ptr_dtor(&handlers);
	ZVAL_UNDEF(&handlers);

	if (UNEXPECTED(EG(exception))) {
		return false;
	}

	context->composite_exception = NULL;
	iterator->extended_data = context;
	iterator->extended_dtor = finally_handlers_iterator_dtor;
	iterator->last_coroutine_dtor = finally_handlers_iterator_release_array;
	iterator->runs_finally_handlers = false == ASYNC_G(shutdown_grace_over);
	async_iterator_run_in_coroutine(iterator, priority, false);

	//
	// We retain ownership of the Scope in order to be able to handle exceptions from the Finally handlers.
	// example: finally_handlers_iterator_dtor
	// If the finally handlers throw an exception, it will end up in the Scope,
	// so it's important that the Scope is not destroyed before that moment.
	//
	ZEND_ASYNC_EVENT_ADD_REF(&context->scope->event);
	((async_scope_t *) context->scope)->finally_iterators++;

	if (UNEXPECTED(EG(exception))) {
		return false;
	}

	return true;
}

static void finally_context_dtor(finally_handlers_context_t *context)
{
	if (context->coroutine != NULL) {
		// Release the coroutine reference
		OBJ_RELEASE(&context->coroutine->std);
		context->coroutine = NULL;
	}
}

static zend_always_inline void coroutine_call_finally_handlers(async_coroutine_t *coroutine)
{
	HashTable *finally_handlers = coroutine->finally_handlers;
	coroutine->finally_handlers = NULL;

	// During bailout, don't call finally handlers — just destroy them
	if (UNEXPECTED(ZEND_COROUTINE_IS_BAILOUT(&coroutine->coroutine)
		|| (coroutine->coroutine.scope != NULL && ZEND_ASYNC_SCOPE_IS_BAILOUT(coroutine->coroutine.scope)))) {
		/* The captured values may hold the last reference to a socket, whose close waits for the
		 * peer on Windows. The coroutine being torn down cannot suspend for it: in the scheduler
		 * context every such wait takes its synchronous path. */
		const bool in_scheduler_context = ZEND_ASYNC_SCHEDULER_CONTEXT;
		ZEND_ASYNC_SCHEDULER_CONTEXT = true;
		zend_array_destroy(finally_handlers);
		ZEND_ASYNC_SCHEDULER_CONTEXT = in_scheduler_context;
		return;
	}

	finally_handlers_context_t *finally_context = ecalloc(1, sizeof(finally_handlers_context_t));
	finally_context->coroutine = coroutine;
	finally_context->scope = coroutine->coroutine.scope;
	finally_context->dtor = finally_context_dtor;
	finally_context->params_count = 1;
	ZVAL_OBJ(&finally_context->params[0], &coroutine->std);

	if (async_call_finally_handlers(finally_handlers, finally_context, 1)) {
		GC_ADDREF(&coroutine->std); // Keep reference to coroutine while handlers are running
	} else {
		efree(finally_context);
		zend_array_destroy(finally_handlers);
	}
}

///////////////////////////////////////////////////////////
/// 7. PHP Methods
///////////////////////////////////////////////////////////

// Context Management Method
METHOD(getContext)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_coroutine_t *coroutine = THIS_COROUTINE;

	if (coroutine->coroutine.context == NULL) {
		async_context_t *context = async_context_new();
		if (UNEXPECTED(context == NULL)) {
			RETURN_THROWS();
		}

		coroutine->coroutine.context = &context->base;
	}

	// Return the context object
	RETURN_OBJ_COPY(&((async_context_t *) coroutine->coroutine.context)->std);
}

// Finally Handler Method
METHOD(finally)
{
	zval *callable;

	ZEND_PARSE_PARAMETERS_START(1, 1)
	Z_PARAM_ZVAL(callable)
	ZEND_PARSE_PARAMETERS_END();

	if (UNEXPECTED(false == zend_is_callable(callable, 0, NULL))) {
		zend_argument_type_error(1, "argument must be callable");
		RETURN_THROWS();
	}

	async_coroutine_t *coroutine = THIS_COROUTINE;

	// Check if coroutine is already finished
	if (ZEND_COROUTINE_IS_FINISHED(&coroutine->coroutine)) {

		// Call the callable immediately
		zval result, param;
		ZVAL_UNDEF(&result);
		ZVAL_OBJ(&param, &coroutine->std);

		if (UNEXPECTED(call_user_function(NULL, NULL, callable, &result, 1, &param) == FAILURE)) {
			zend_throw_error(NULL, "Failed to call finally handler in finished coroutine");
			zval_ptr_dtor(&result);
			RETURN_THROWS();
		}

		return;
	}

	// Lazy initialization of finally_handlers array
	if (coroutine->finally_handlers == NULL) {
		coroutine->finally_handlers = zend_new_array(0);
	}

	if (UNEXPECTED(zend_hash_next_index_insert(coroutine->finally_handlers, callable) == NULL)) {
		async_throw_error("Failed to add finally handler to coroutine");
		RETURN_THROWS();
	}

	Z_TRY_ADDREF_P(callable);
}

// Identity Methods
METHOD(getId)
{
	ZEND_PARSE_PARAMETERS_NONE();

	RETURN_LONG(Z_OBJ_P(ZEND_THIS)->handle);
}

METHOD(asHiPriority)
{
	// TODO: Implement priority handling in scheduler
	// For now, just return the same coroutine
	RETURN_ZVAL(ZEND_THIS, 1, 0);
}

// Result Methods
METHOD(getResult)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_coroutine_t *coroutine = THIS_COROUTINE;

	if (!ZEND_COROUTINE_IS_FINISHED(&coroutine->coroutine)) {
		RETURN_NULL();
	}

	if (Z_TYPE(coroutine->coroutine.result) == IS_UNDEF) {
		RETURN_NULL();
	}

	RETURN_ZVAL(&coroutine->coroutine.result, 1, 0);
}

METHOD(getException)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_coroutine_t *coroutine = THIS_COROUTINE;

	if (false == ZEND_COROUTINE_IS_FINISHED(&coroutine->coroutine)) {
		RETURN_NULL();
	}

	if (coroutine->coroutine.exception == NULL) {
		RETURN_NULL();
	}

	/* Reading the exception observes it: it is not reported as uncaught at shutdown. */
	ZEND_ASYNC_EVENT_SET_EXC_CAUGHT(&coroutine->coroutine.event);
	RETURN_OBJ_COPY(coroutine->coroutine.exception);
}

METHOD(getTrace)
{
	zend_long options = DEBUG_BACKTRACE_PROVIDE_OBJECT;
	zend_long limit = 0;

	ZEND_PARSE_PARAMETERS_START(0, 2)
	Z_PARAM_OPTIONAL
	Z_PARAM_LONG(options)
	Z_PARAM_LONG(limit)
	ZEND_PARSE_PARAMETERS_END();

	async_coroutine_t *coroutine = THIS_COROUTINE;

	// Return null if coroutine is not suspended
	if (!ZEND_COROUTINE_SUSPENDED(&coroutine->coroutine)) {
		RETURN_NULL();
	}

	async_fiber_context_t *fiber_context = coroutine->fiber_context;

	// Additional safety check for fiber context
	if (fiber_context == NULL || !fiber_context->execute_data) {
		RETURN_NULL();
	}

	// Switch to the coroutine's VM stack to generate the backtrace
	zend_vm_stack orig_vm_stack = EG(vm_stack);
	zend_execute_data *orig_execute_data = EG(current_execute_data);

	EG(vm_stack) = fiber_context->vm_stack;
	EG(current_execute_data) = fiber_context->execute_data;

	// Generate the backtrace using Zend's built-in function
	// skip_last = 0 (skip zero frames from the end of the trace)
	zend_fetch_debug_backtrace(return_value, 0, (int) options, (int) limit);

	// Restore original VM stack and execute data
	EG(vm_stack) = orig_vm_stack;
	EG(current_execute_data) = orig_execute_data;
}

// Location Methods
METHOD(getSpawnFileAndLine)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_coroutine_t *coroutine = THIS_COROUTINE;

	array_init(return_value);

	if (coroutine->coroutine.filename) {
		add_next_index_str(return_value, zend_string_copy(coroutine->coroutine.filename));
	} else {
		add_next_index_null(return_value);
	}

	add_next_index_long(return_value, coroutine->coroutine.lineno);
}

METHOD(getSpawnLocation)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_coroutine_t *coroutine = THIS_COROUTINE;

	if (coroutine->coroutine.filename) {
		RETURN_STR(zend_strpprintf(0, "%s:%d", ZSTR_VAL(coroutine->coroutine.filename), coroutine->coroutine.lineno));
	} else {
		RETURN_STRING("unknown");
	}
}

METHOD(getSuspendFileAndLine)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_coroutine_t *coroutine = THIS_COROUTINE;

	array_init(return_value);

	if (coroutine->waker.filename) {
		add_next_index_str(return_value, zend_string_copy(coroutine->waker.filename));
		add_next_index_long(return_value, coroutine->waker.lineno);
	} else {
		add_next_index_null(return_value);
		add_next_index_long(return_value, 0);
	}
}

METHOD(getSuspendLocation)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_coroutine_t *coroutine = THIS_COROUTINE;

	if (coroutine->waker.filename) {
		RETURN_STR(zend_strpprintf(0, "%s:%d", ZSTR_VAL(coroutine->waker.filename), coroutine->waker.lineno));
	} else {
		RETURN_STRING("unknown");
	}
}

// Status Methods
METHOD(isStarted)
{
	ZEND_PARSE_PARAMETERS_NONE();
	RETURN_BOOL(ZEND_COROUTINE_IS_STARTED(&THIS_COROUTINE->coroutine));
}

METHOD(isQueued)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_coroutine_t *coroutine = THIS_COROUTINE;

	if (coroutine->coroutine.waker == NULL) {
		RETURN_FALSE;
	}

	RETURN_BOOL(coroutine->waker.status == ZEND_ASYNC_WAKER_QUEUED);
}

METHOD(isRunning)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_coroutine_t *coroutine = THIS_COROUTINE;

	// Coroutine is running if it's the current one and is started but not finished
	RETURN_BOOL(ZEND_COROUTINE_IS_STARTED(&coroutine->coroutine) &&
				false == ZEND_COROUTINE_IS_FINISHED(&coroutine->coroutine));
}

METHOD(isSuspended)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_coroutine_t *coroutine = THIS_COROUTINE;

	// A finished coroutine is not "suspended" even if its waker is still
	// in WAITING — finished is terminal and mutually exclusive with the
	// transient {running, suspended} states (mirrors the isRunning guard).
	RETURN_BOOL(ZEND_COROUTINE_SUSPENDED(&coroutine->coroutine) &&
				false == ZEND_COROUTINE_IS_FINISHED(&coroutine->coroutine));
}

METHOD(isCancelled)
{
	ZEND_PARSE_PARAMETERS_NONE();

	RETURN_BOOL(ZEND_COROUTINE_IS_CANCELLED(&THIS_COROUTINE->coroutine) &&
				ZEND_COROUTINE_IS_FINISHED(&THIS_COROUTINE->coroutine));
}

METHOD(isCancellationRequested)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_coroutine_t *coroutine = THIS_COROUTINE;

	RETURN_BOOL((ZEND_COROUTINE_IS_CANCELLED(&coroutine->coroutine) &&
				 !ZEND_COROUTINE_IS_FINISHED(&coroutine->coroutine)) ||
				coroutine->deferred_cancellation != NULL);
}

METHOD(isCompleted)
{
	ZEND_PARSE_PARAMETERS_NONE();

	RETURN_BOOL(ZEND_COROUTINE_IS_FINISHED(&THIS_COROUTINE->coroutine));
}

// Advanced Methods
METHOD(getAwaitingInfo)
{
	ZEND_PARSE_PARAMETERS_NONE();

	zend_array *info = ZEND_ASYNC_GET_AWAITING_INFO(&THIS_COROUTINE->coroutine);

	if (info == NULL) {
		array_init(return_value);
	} else {
		RETURN_ARR(info);
	}
}

METHOD(cancel)
{
	zend_object *exception = NULL;

	zend_class_entry *ce_cancellation_exception = ZEND_ASYNC_GET_CE(ZEND_ASYNC_EXCEPTION_CANCELLATION);

	ZEND_PARSE_PARAMETERS_START(0, 1)
	Z_PARAM_OPTIONAL;
	Z_PARAM_OBJ_OF_CLASS_OR_NULL(exception, ce_cancellation_exception)
	ZEND_PARSE_PARAMETERS_END();

	ZEND_ASYNC_CANCEL(&THIS_COROUTINE->coroutine, exception, false);
}
