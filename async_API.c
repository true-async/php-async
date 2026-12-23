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
#include "async_API.h"

#include "context.h"
#include "coroutine.h"
#include "exceptions.h"
#include "thread_channel.h"
#include "future.h"
#include "iterator.h"
#include "php_async.h"
#include "pool.h"
#include "scheduler.h"
#include "scope.h"
#include "task_group.h"
#include "thread.h"
#include "zend_common.h"

/* Returns the Scope object of the provider with a reference for the caller. NULL without an exception means that
 * provideScope() returned null: the coroutine goes into the current scope. */
static zend_object *provide_scope_object(zend_object *scope_provider)
{
	zval retval;

	if (zend_call_method_with_0_params(scope_provider, scope_provider->ce, NULL, "provideScope", &retval) == NULL) {
		return NULL;
	}

	if (UNEXPECTED(EG(exception))) {
		zval_ptr_dtor(&retval);
		return NULL;
	}

	if (UNEXPECTED(Z_ISREF(retval))) {
		zend_unwrap_reference(&retval);
	}

	if (Z_TYPE(retval) == IS_NULL) {
		return NULL;
	}

	if (UNEXPECTED(Z_TYPE(retval) != IS_OBJECT || false == instanceof_function(Z_OBJCE(retval), async_ce_scope))) {
		zval_ptr_dtor(&retval);
		zend_async_throw(ZEND_ASYNC_EXCEPTION_DEFAULT, "Scope provider must return an instance of Async\\Scope");
		return NULL;
	}

	if (UNEXPECTED(((async_scope_object_t *) Z_OBJ(retval))->scope == NULL)) {
		zval_ptr_dtor(&retval);
		async_throw_error("Scope object has been disposed");
		return NULL;
	}

	return Z_OBJ(retval);
}

static bool spawn_prepare_scheduler(void)
{
	if (UNEXPECTED(ZEND_ASYNC_IS_OFF)) {
		async_throw_error("Cannot spawn a coroutine when async is disabled");
		return false;
	}

	return EXPECTED(false == ZEND_ASYNC_IS_READY) || async_scheduler_launch();
}

/* The current scope, or the main one when the code runs outside any scope. */
static zend_async_scope_t *spawn_default_scope(void)
{
	if (EXPECTED(ZEND_ASYNC_CURRENT_SCOPE != NULL)) {
		return ZEND_ASYNC_CURRENT_SCOPE;
	}

	if (UNEXPECTED(ZEND_ASYNC_MAIN_SCOPE == NULL)) {
		ZEND_ASYNC_MAIN_SCOPE = ZEND_ASYNC_NEW_SCOPE(NULL);
	}

	return ZEND_ASYNC_MAIN_SCOPE;
}

/* Creates a coroutine in the scope, not in the queue yet. */
static async_coroutine_t *spawn_create_coroutine(zend_async_scope_t *scope)
{
	if (UNEXPECTED(scope == NULL)) {
		if (EG(exception) == NULL) {
			async_throw_error("Cannot spawn a coroutine without a scope");
		}

		return NULL;
	}

	if (UNEXPECTED(ZEND_ASYNC_SCOPE_IS_CLOSED(scope))) {
		async_throw_error("Cannot spawn a coroutine in a closed scope");
		return NULL;
	}

	if (UNEXPECTED(ZEND_ASYNC_SCHEDULER != NULL && scope == ZEND_ASYNC_SCHEDULER->scope)) {
		async_throw_error("You cannot use the Scheduler scope to create coroutines");
		return NULL;
	}

	async_coroutine_t *coroutine = (async_coroutine_t *) async_new_coroutine(scope);

	if (EXPECTED(coroutine != NULL)) {
		zend_apply_current_filename_and_line(&coroutine->coroutine.filename, &coroutine->coroutine.lineno);
	}

	return coroutine;
}

static bool spawn_enqueue_coroutine(async_coroutine_t *coroutine, const int32_t priority)
{
	zend_async_scope_t *scope = coroutine->coroutine.scope;
	zend_async_waker_t *waker = ZEND_ASYNC_WAKER_NEW(&coroutine->coroutine);
	if (UNEXPECTED(waker == NULL)) {
		coroutine->coroutine.event.dispose(&coroutine->coroutine.event);
		return false;
	}

	waker->status = ZEND_ASYNC_WAKER_QUEUED;

	// Use priority to determine enqueue method
	zend_result enqueue_result;
	if (priority > 0) {
		// High priority: add to front of queue
		enqueue_result = circular_buffer_push_front(&ASYNC_G(coroutine_queue), &coroutine, true);
	} else {
		// Normal or low priority: add to back of queue
		enqueue_result = circular_buffer_push(&ASYNC_G(coroutine_queue), &coroutine, true);
	}

	if (UNEXPECTED(enqueue_result == FAILURE)) {
		coroutine->coroutine.event.dispose(&coroutine->coroutine.event);
		async_throw_error("Failed to enqueue coroutine");
		return false;
	}

	if (UNEXPECTED(zend_hash_index_add_ptr(&ASYNC_G(coroutines), coroutine->std.handle, coroutine) == NULL)) {
		waker->status = ZEND_ASYNC_WAKER_IGNORED;
		async_throw_error("Failed to add coroutine to the list");
		return false;
	}

	ZEND_ASYNC_INCREASE_COROUTINE_COUNT;

	scope->after_coroutine_enqueue(&coroutine->coroutine, scope);
	if (UNEXPECTED(EG(exception))) {
		waker->status = ZEND_ASYNC_WAKER_IGNORED;
		return false;
	}

	return true;
}

/* Returns false when the hook threw. */
static bool spawn_call_strategy_hook(zend_object *strategy,
									 const char *hook,
									 const size_t hook_len,
									 async_coroutine_t *coroutine,
									 zend_object *scope_object)
{
	zval retval, coroutine_zval, scope_zval;
	ZVAL_UNDEF(&retval);
	ZVAL_OBJ(&coroutine_zval, &coroutine->std);
	ZVAL_OBJ(&scope_zval, scope_object);

	zend_call_method(strategy, strategy->ce, NULL, hook, hook_len, &retval, 2, &coroutine_zval, &scope_zval);
	zval_ptr_dtor(&retval);

	return EXPECTED(EG(exception) == NULL);
}

/* For a coroutine whose strategy threw; takes over the reference. One that is not in the queue yet is put there by the
 * cancellation, and ends as any other: whoever holds it or waits for its scope is told. */
static void spawn_refuse_coroutine(async_coroutine_t *coroutine)
{
	zend_object *hook_exception = EG(exception);
	EG(exception) = NULL;

	/* One that is already ending is left alone: a second cancellation would break off its cleanup. */
	if (false == coroutine->cancellation_thrown) {
		ZEND_ASYNC_CANCEL(&coroutine->coroutine, NULL, false);
	}

	/* Throws the exception of the task when it has failed already and nobody else holds it. */
	OBJ_RELEASE(&coroutine->std);

	zend_object *task_exception = EG(exception);

	if (EXPECTED(task_exception == NULL)) {
		EG(exception) = hook_exception;
		return;
	}

	const bool is_hook_first = false == zend_is_unwind_exit(task_exception) &&
			false == zend_is_graceful_exit(hook_exception) &&
			false == instanceof_function(hook_exception->ce, async_ce_cancellation_exception);

	/* Nothing replaces an exit(), and an ordinary exception of the hook is what its caller expects. A cancellation is
	 * never reported, so it must not hide the failure of the task. */
	if (zend_is_unwind_exit(hook_exception) || is_hook_first) {
		zend_exception_set_previous(hook_exception, task_exception);
		EG(exception) = hook_exception;
	} else {
		zend_exception_set_previous(task_exception, hook_exception);
	}
}

async_coroutine_t *async_spawn_with_provider(zend_object *scope_provider, zend_fcall_t *fcall, const int32_t priority)
{
	async_coroutine_t *coroutine = NULL;
	zend_object *scope_object = NULL;

	if (UNEXPECTED(false == spawn_prepare_scheduler())) {
		goto finish;
	}

	scope_object = provide_scope_object(scope_provider);

	if (UNEXPECTED(EG(exception))) {
		goto finish;
	}

	zend_object *strategy = instanceof_function(scope_provider->ce, async_ce_spawn_strategy) ? scope_provider : NULL;
	zend_async_scope_t *scope;

	if (scope_object != NULL) {
		scope = &((async_scope_object_t *) scope_object)->scope->scope;
	} else {
		scope = spawn_default_scope();

		if (strategy != NULL && scope != NULL) {
			if (UNEXPECTED(scope->scope_object == NULL)) {
				async_throw_error("SpawnStrategy::provideScope() must return a Scope here: "
								  "the current scope has no Scope object to pass to the strategy");
				goto finish;
			}

			scope_object = scope->scope_object;
			GC_ADDREF(scope_object);
		}
	}

	coroutine = spawn_create_coroutine(scope);

	if (UNEXPECTED(coroutine == NULL)) {
		goto finish;
	}

	/* A hook may wait, and the coroutine may run and end meanwhile: it needs its function before the hooks,
	 * and the reference it starts with goes to the queue, so the caller gets another one. */
	coroutine->coroutine.fcall = fcall;
	fcall = NULL;
	GC_ADDREF(&coroutine->std);

	bool hook_threw = strategy != NULL && false == spawn_call_strategy_hook(strategy,
																				 ZEND_STRL("beforeCoroutineEnqueue"),
																				 coroutine,
																				 scope_object);

	/* A coroutine that the hook cancelled, itself or with its scope, has been put into the queue by that. */
	if (false == hook_threw && EXPECTED(false == ZEND_COROUTINE_IS_CANCELLED(&coroutine->coroutine)) &&
		UNEXPECTED(false == spawn_enqueue_coroutine(coroutine, priority))) {
		OBJ_RELEASE(&coroutine->std);
		coroutine = NULL;
		goto finish;
	}

	if (strategy != NULL && false == hook_threw) {
		hook_threw = false == spawn_call_strategy_hook(strategy,
															ZEND_STRL("afterCoroutineEnqueue"),
															coroutine,
															scope_object);
	}

	if (UNEXPECTED(hook_threw)) {
		spawn_refuse_coroutine(coroutine);
		coroutine = NULL;
	}

finish:
	if (UNEXPECTED(fcall != NULL)) {
		zend_fcall_release(fcall);
	}

	/* May be the last reference to the object: the scope is then disposed, and its coroutines are cancelled. */
	if (scope_object != NULL) {
		OBJ_RELEASE(scope_object);
	}

	return coroutine;
}

zend_coroutine_t *spawn(zend_async_scope_t *scope, zend_object *scope_provider, int32_t priority)
{
	if (scope == NULL && scope_provider != NULL) {
		/* A hook may wait, and the coroutine would run before the caller has given it its function. */
		if (UNEXPECTED(instanceof_function(scope_provider->ce, async_ce_spawn_strategy))) {
			async_throw_error("A SpawnStrategy can only be used by spawn_with()");
			return NULL;
		}

		async_coroutine_t *coroutine = async_spawn_with_provider(scope_provider, NULL, priority);

		if (UNEXPECTED(coroutine == NULL)) {
			return NULL;
		}

		/* The queue holds the coroutine. */
		OBJ_RELEASE(&coroutine->std);
		return &coroutine->coroutine;
	}

	if (UNEXPECTED(false == spawn_prepare_scheduler())) {
		return NULL;
	}

	async_coroutine_t *coroutine = spawn_create_coroutine(scope != NULL ? scope : spawn_default_scope());

	if (UNEXPECTED(coroutine == NULL || false == spawn_enqueue_coroutine(coroutine, priority))) {
		return NULL;
	}

	return &coroutine->coroutine;
}

static bool engine_shutdown(void)
{
	/* Close channels created on this thread so a worker parked on one whose
	 * owner finished without close() wakes — before REACTOR_SHUTDOWN waits for it. */
	async_thread_channel_close_owned();

	ZEND_ASYNC_REACTOR_SHUTDOWN();

	circular_buffer_dtor(&ASYNC_G(microtasks));
	circular_buffer_dtor(&ASYNC_G(coroutine_queue));
	circular_buffer_dtor(&ASYNC_G(resumed_coroutines));
	zend_hash_destroy(&ASYNC_G(coroutines));
	async_coroutine_unobserved_exceptions_dtor();
	zend_hash_destroy(&ASYNC_G(deadlock_channels));
	zend_hash_destroy(&ASYNC_G(thread_channels));

	// async_host_name_list_dtor();
	return true;
}

zend_array *get_coroutines(void)
{
	return &ASYNC_G(coroutines);
}

bool add_microtask(zend_async_microtask_t *microtask)
{
	if (microtask->is_cancelled) {
		return true;
	}

	if (UNEXPECTED(circular_buffer_push(&ASYNC_G(microtasks), &microtask, true) == FAILURE)) {
		async_throw_error("Failed to enqueue microtask");
		return false;
	}

	microtask->ref_count++;
	return true;
}

zend_array *get_awaiting_info(zend_coroutine_t *coroutine)
{
	/* @todo: implement get_awaiting_info */
	return NULL;
}

static zend_class_entry *async_get_class_ce(zend_async_class type)
{
	switch (type) {
		case ZEND_ASYNC_CLASS_COMPLETABLE:
			return async_ce_completable;
		case ZEND_ASYNC_CLASS_COROUTINE:
			return async_ce_coroutine;
		case ZEND_ASYNC_CLASS_SCOPE:
			return async_ce_scope;
		case ZEND_ASYNC_CLASS_TIMEOUT:
			return async_ce_timeout;
		case ZEND_ASYNC_EXCEPTION_DEFAULT:
			return async_ce_async_exception;
		case ZEND_ASYNC_EXCEPTION_CANCELLATION:
			return async_ce_cancellation_exception;
		case ZEND_ASYNC_EXCEPTION_TIMEOUT:
			return async_ce_timeout_exception;
		case ZEND_ASYNC_EXCEPTION_INPUT_OUTPUT:
			return async_ce_input_output_exception;
		case ZEND_ASYNC_EXCEPTION_POLL:
			return async_ce_poll_exception;
		case ZEND_ASYNC_EXCEPTION_DNS:
			return async_ce_dns_exception;
		case ZEND_ASYNC_EXCEPTION_DEADLOCK:
			return async_ce_deadlock_error;
		case ZEND_ASYNC_EXCEPTION_SERVICE_UNAVAILABLE:
			return async_ce_service_unavailable_exception;
		case ZEND_ASYNC_EXCEPTION_OPERATION_CANCELLED:
			return async_ce_operation_cancelled_exception;
		case ZEND_ASYNC_EXCEPTION_THREAD_TRANSFER:
			return async_ce_thread_transfer_exception;
		case ZEND_ASYNC_EXCEPTION_REMOTE:
			return async_ce_remote_exception;
		default:
			return NULL;
	}
}

////////////////////////////////////////////////////////////////////
/// async_await_futures
////////////////////////////////////////////////////////////////////

#define AWAIT_ALL(await_context) \
	((await_context)->waiting_count == 0 || (await_context)->waiting_count == (await_context)->total)
#define AWAIT_ITERATOR_IS_FINISHED(await_context) \
	((await_context->waiting_count > 0 && \
	  (await_context->ignore_errors ? await_context->success_count : await_context->resolved_count) >= \
			  await_context->waiting_count) || \
	 (await_context->total != 0 && await_context->resolved_count >= await_context->total))

static zend_always_inline zend_async_event_t *zval_to_event(const zval *current)
{
	// An array element can be either an object implementing
	// the Awaitable interface
	// or an internal structure zend_async_event_t.

	if (Z_TYPE_P(current) == IS_OBJECT && instanceof_function(Z_OBJCE_P(current), async_ce_awaitable)) {
		return ZEND_ASYNC_OBJECT_TO_EVENT(Z_OBJ_P(current));
	} else if (Z_TYPE_P(current) == IS_PTR) {
		return (zend_async_event_t *) Z_PTR_P(current);
	} else if (Z_TYPE_P(current) == IS_NULL || Z_TYPE_P(current) == IS_UNDEF) {
		return NULL;
	} else {
		async_throw_error("Expected item to be an Async\\Awaitable object");
		return NULL;
	}
}

/**
 * The function is called to release resources for the callback structure.
 *
 * @param callback
 * @param event
 */
static void async_waiting_callback_dispose(zend_async_event_callback_t *callback, zend_async_event_t *event)
{
	if (callback->ref_count > 1) {
		callback->ref_count--;
		return;
	} else if (UNEXPECTED(callback->ref_count == 0)) {
		return;
	}

	async_await_callback_t *await_callback = (async_await_callback_t *) callback;
	async_await_context_t *await_context = await_callback->await_context;

	await_callback->await_context = NULL;
	callback->ref_count = 0;

	if (!Z_ISUNDEF(await_callback->key)) {
		zval_ptr_dtor(&await_callback->key);
		ZVAL_UNDEF(&await_callback->key);
	}

	if (await_context != NULL) {
		await_context->dtor(await_context);
	}

	if (await_callback->prev_dispose != NULL) {
		callback->ref_count = 1;
		await_callback->prev_dispose(callback, event);
	} else {
		efree(callback);
	}
}

/**
 * This callback is used for awaiting futures.
 * It is called when the future is resolved or rejected.
 * It updates the await context and resumes the coroutine if necessary.
 *
 * @param event
 * @param callback
 * @param result
 * @param exception
 */
static void async_waiting_callback(zend_async_event_t *event,
								   zend_async_event_callback_t *callback,
								   void *result,
								   zend_object *exception)
{
	async_await_callback_t *await_callback = (async_await_callback_t *) callback;
	async_await_context_t *await_context = await_callback->await_context;

	await_context->resolved_count++;

	// remove the callback from the event
	// We remove the callback because we treat all events
	// as FUTURE-type objects, where the trigger can be activated only once.
	ZEND_ASYNC_EVENT_CALLBACK_ADD_REF(callback);
	if (!event->del_callback(event, callback)) {
		// Optimized: ignore del_callback failure in callback context
	}
	ZEND_ASYNC_EVENT_CALLBACK_DEC_REF(callback);

	if (exception != NULL) {
		ZEND_ASYNC_EVENT_SET_EXCEPTION_HANDLED(event);
	}

	if (await_context->errors != NULL && exception != NULL) {
		const zval *success = NULL;
		zval exception_obj;
		ZVAL_OBJ(&exception_obj, exception);

		if (Z_TYPE(await_callback->key) == IS_STRING) {
			success = zend_hash_update(await_context->errors, Z_STR(await_callback->key), &exception_obj);
		} else if (Z_TYPE(await_callback->key) == IS_LONG) {
			success = zend_hash_index_update(await_context->errors, Z_LVAL(await_callback->key), &exception_obj);
		} else if (Z_TYPE(await_callback->key) == IS_NULL || Z_TYPE(await_callback->key) == IS_UNDEF) {
			success = zend_hash_next_index_insert_new(await_context->errors, &exception_obj);
			ZVAL_LONG(&await_callback->key, await_context->errors->nNextFreeElement - 1);
		} else {
			ZEND_ASSERT("Invalid key type: must be string, long or null");
		}

		if (success != NULL) {
			GC_ADDREF(exception);
		}
	}

	if (exception != NULL && false == await_context->ignore_errors) {
		zend_coroutine_t *coroutine = await_callback->callback.coroutine;

		/* An iterated event that had failed already is replayed without a coroutine. */
		if (coroutine == NULL && await_context->await_iterator != NULL) {
			coroutine = await_context->await_iterator->waiting_coroutine;
		}

		if (coroutine != NULL) {
			ZEND_ASYNC_RESUME_WITH_ERROR(coroutine, exception, false);
		}

		callback->dispose(callback, NULL);
		return;
	}

	// If the exception exists, and we are ignoring errors, we do not resume the coroutine.
	if (exception != NULL && await_context->ignore_errors) {
		// But if there's no one left to wait for, stop waiting.
		if (await_context->total != 0 && await_context->resolved_count >= await_context->total) {
			ZEND_ASYNC_RESUME(await_callback->callback.coroutine);
		}

		callback->dispose(callback, NULL);
		return;
	}

	if (exception == NULL && await_context->results != NULL && ZEND_ASYNC_EVENT_WILL_ZVAL_RESULT(event) &&
		result != NULL) {

		const zval *success = NULL;
		await_context->success_count++;

		if (Z_TYPE(await_callback->key) == IS_STRING) {
			success = zend_hash_update(await_context->results, Z_STR(await_callback->key), result);
		} else if (Z_TYPE(await_callback->key) == IS_LONG) {
			success = zend_hash_index_update(await_context->results, Z_LVAL(await_callback->key), result);
		} else if (Z_TYPE(await_callback->key) == IS_NULL || Z_TYPE(await_callback->key) == IS_UNDEF) {
			success = zend_hash_next_index_insert_new(await_context->results, result);
			ZVAL_LONG(&await_callback->key, await_context->results->nNextFreeElement - 1);
		} else {
			ZEND_ASSERT("Invalid key type: must be string, long or null");
		}

		if (success != NULL) {
			Z_TRY_ADDREF_P(result);
		}
	}

	if (UNEXPECTED(AWAIT_ITERATOR_IS_FINISHED(await_context) && await_callback->callback.coroutine != NULL)) {
		ZEND_ASYNC_RESUME(await_callback->callback.coroutine);
	}

	ZEND_ASYNC_EVENT_CALLBACK_RELEASE(callback);
}

/**
 * This callback is used only for awaiting cancelled coroutines.
 * It resumes the target coroutine only after
 * all coroutines awaiting cancellation have fully completed.
 *
 * @param event
 * @param callback
 * @param result
 * @param exception
 */
static void async_waiting_cancellation_callback(zend_async_event_t *event,
												zend_async_event_callback_t *callback,
												void *result,
												zend_object *exception)
{
	async_await_callback_t *await_callback = (async_await_callback_t *) callback;
	async_await_context_t *await_context = await_callback->await_context;

	await_context->resolved_count++;
	ZEND_ASYNC_EVENT_CALLBACK_ADD_REF(callback);
	if (!event->del_callback(event, callback)) {
		// Optimized: ignore del_callback failure in callback context
	}
	ZEND_ASYNC_EVENT_CALLBACK_DEC_REF(callback);

	if (exception != NULL) {
		ZEND_ASYNC_EVENT_SET_EXCEPTION_HANDLED(event);
	}

	if (await_context->errors != NULL && exception != NULL) {
		const zval *success = NULL;
		zval exception_obj;
		ZVAL_OBJ(&exception_obj, exception);

		if (Z_TYPE(await_callback->key) == IS_STRING) {
			success = zend_hash_update(await_context->errors, Z_STR(await_callback->key), &exception_obj);
		} else if (Z_TYPE(await_callback->key) == IS_LONG) {
			success = zend_hash_index_update(await_context->errors, Z_LVAL(await_callback->key), &exception_obj);
		} else if (Z_TYPE(await_callback->key) == IS_NULL || Z_TYPE(await_callback->key) == IS_UNDEF) {
			success = zend_hash_next_index_insert_new(await_context->errors, &exception_obj);
			ZVAL_LONG(&await_callback->key, await_context->errors->nNextFreeElement - 1);
		} else {
			ZEND_ASSERT("Invalid key type: must be string, long or null");
		}

		if (success != NULL) {
			GC_ADDREF(exception);
		}
	}

	if (await_context->total != 0 && await_context->resolved_count >= await_context->total) {
		ZEND_ASYNC_RESUME(await_callback->callback.coroutine);
	}

	callback->dispose(callback, NULL);
}

/**
 * A function that is called to process a single iteration element.
 *
 * @param iterator
 * @param current
 * @param key
 * @return
 */
static zend_result await_iterator_handler(async_iterator_t *iterator, zval *current, zval *key)
{
	async_await_iterator_t *await_iterator = ((async_await_iterator_iterator_t *) iterator)->await_iterator;

	// The await has ended with an error, a cancellation or enough results: nobody collects any more
	if (await_iterator->waiting_coroutine == NULL) {
		return FAILURE;
	}

	// An array element can be either an object implementing
	// the Awaitable interface
	// or an internal structure zend_async_event_t.

	zend_async_event_t *awaitable = zval_to_event(current);

	if (UNEXPECTED(EG(exception))) {
		return FAILURE;
	}

	if (awaitable == NULL || zend_async_waker_is_event_exists(await_iterator->waiting_coroutine, awaitable)) {
		return SUCCESS;
	}

	if (Z_TYPE_P(key) != IS_STRING && Z_TYPE_P(key) != IS_LONG && Z_TYPE_P(key) != IS_NULL &&
		Z_TYPE_P(key) != IS_UNDEF) {
		async_throw_error("Invalid key type: must be string, long or null");
		return FAILURE;
	}

	ZEND_ASYNC_EVENT_SET_RESULT_USED(awaitable);

	// The exception of a pending one is caught when it comes: the wait may have ended by then
	if (ZEND_ASYNC_EVENT_IS_CLOSED(awaitable)) {
		ZEND_ASYNC_EVENT_SET_EXC_CAUGHT(awaitable);
	}

	/* Without a coroutine, unlike zend_async_coroutine_callback_new(): an event that is over is replayed here,
	 * and this handler decides itself whether that wakes the waiting coroutine. */
	async_await_callback_t *callback = ecalloc(1, sizeof(async_await_callback_t));
	callback->callback.base.callback = async_waiting_callback;
	async_await_context_t *await_context = await_iterator->await_context;
	callback->await_context = await_context;
	await_context->ref_count++;

	ZVAL_COPY(&callback->key, key);

	// If the futures array is defined, we collect all new objects into it.
	if (await_iterator->futures != NULL) {
		if (Z_TYPE_P(key) == IS_STRING) {
			zend_hash_update(await_iterator->futures, Z_STR_P(key), current);
		} else if (Z_TYPE_P(key) == IS_LONG) {
			zend_hash_index_update(await_iterator->futures, Z_LVAL_P(key), current);
		} else if (Z_TYPE_P(key) == IS_NULL || Z_TYPE_P(key) == IS_UNDEF) {
			// If the key is NULL, we use the next index
			if (zend_hash_next_index_insert_new(await_iterator->futures, current) != NULL) {
				ZVAL_LONG(&callback->key, await_iterator->futures->nNextFreeElement - 1);
			}
		}
	}

	// Add the empty element to the results array if all elements are awaited
	if (await_context->results != NULL && await_context->fill_missing_with_null) {
		if (Z_TYPE(callback->key) == IS_STRING) {
			zend_hash_add_empty_element(await_context->results, Z_STR_P(key));
		} else if (Z_TYPE(callback->key) == IS_LONG) {
			zend_hash_index_add_empty_element(await_context->results, Z_LVAL_P(key));
		}
	} else if (await_context->results != NULL && await_context->preserve_key_order) {
		zval undef_val;
		// The PRT NULL type is used to fill the array with empty elements that will later be removed.
		ZVAL_PTR(&undef_val, NULL);
		if (Z_TYPE(callback->key) == IS_STRING) {
			zend_hash_add(await_context->results, Z_STR_P(key), &undef_val);
		} else if (Z_TYPE(callback->key) == IS_LONG) {
			zend_hash_index_add(await_context->results, Z_LVAL_P(key), &undef_val);
		}
	}

	if (ZEND_ASYNC_EVENT_IS_CLOSED(awaitable)) {
		//
		// The event is already closed.
		// But if it supports the replay method, we can retrieve the resulting value again.
		//
		if (false == awaitable->replay) {
			async_waiting_callback_dispose(&callback->callback.base, NULL);
			return SUCCESS;
		}

		callback->callback.base.dispose = async_waiting_callback_dispose;
		await_context->accepted_count++;
		awaitable->replay(awaitable, &callback->callback.base, NULL, NULL);

		if (UNEXPECTED(EG(exception) || await_iterator->waiting_coroutine == NULL
					   || await_iterator->waiting_coroutine->waker->error != NULL)) {
			return FAILURE;
		}

		// Enough results: what follows is not asked for, and must not change the outcome
		if (AWAIT_ITERATOR_IS_FINISHED(await_context)) {
			if (false == ZEND_ASYNC_WAKER_IN_QUEUE(await_iterator->waiting_coroutine->waker)) {
				ZEND_ASYNC_RESUME(await_iterator->waiting_coroutine);
			}

			return FAILURE;
		}

		return SUCCESS;
	}

	zend_async_resume_when(await_iterator->waiting_coroutine, awaitable, false, NULL, &callback->callback);

	if (UNEXPECTED(EG(exception))) {
		async_waiting_callback_dispose(&callback->callback.base, NULL);
		return FAILURE;
	}

	callback->prev_dispose = callback->callback.base.dispose;
	callback->callback.base.dispose = async_waiting_callback_dispose;

	await_context->accepted_count++;

	// The waiting coroutine sleeps already: ZEND_ASYNC_SUSPEND() has started the events it had then, a timer among them
	awaitable->start(awaitable);

	return EG(exception) ? FAILURE : SUCCESS;
}

/**
 * This function is called when the await_iterator is disposed.
 * It cleans up the internal state and releases resources.
 *
 * @param iterator
 * @param concurrent_iterator
 */
static void await_iterator_dispose(async_await_iterator_t *iterator, async_iterator_t *concurrent_iterator)
{
	async_await_context_t *await_context = iterator->await_context;
	zend_coroutine_t *waiting_coroutine = iterator->waiting_coroutine;
	zend_object_iterator *zend_iterator = iterator->zend_iterator;
	zend_object *exception = NULL;

	if (concurrent_iterator != NULL) {
		exception = concurrent_iterator->exception;
		concurrent_iterator->exception = NULL;

		// A cancellation ends this coroutine only, see async_apply_exception(). But when it has cut the source off,
		// a timeout() of its own for example, the items so far must not pass for all of them.
		if (exception == NULL && waiting_coroutine != NULL && EG(exception) != NULL &&
			instanceof_function(EG(exception)->ce, async_ce_cancellation_exception)) {
			exception = EG(exception);
			GC_ADDREF(exception);
		}
	}

	// The generator may wait below, in a finally block: from here on nobody can reach the iterator.
	await_context->await_iterator = NULL;
	efree(iterator);

	// If the iterator was completed with an exception,
	// pass that exception to the coroutine that is waiting.
	if (exception != NULL && waiting_coroutine != NULL) {
		ZEND_ASYNC_RESUME_WITH_ERROR(waiting_coroutine, exception, true);
		exception = NULL;
	}

	// When the iterator has finished, it’s now possible to specify the exact number of elements since it’s known.
	await_context->total = await_context->accepted_count;

	// Scenario: the iterator has already finished, and there’s nothing left to await.
	// In that case, the coroutine needs to be terminated.
	if ((AWAIT_ITERATOR_IS_FINISHED(await_context) || await_context->total == 0) && waiting_coroutine != NULL &&
		false == ZEND_ASYNC_WAKER_IN_QUEUE(waiting_coroutine->waker)) {
		ZEND_ASYNC_RESUME(waiting_coroutine);
	}

	await_context->dtor(await_context);

	if (zend_iterator->funcs->invalidate_current) {
		zend_iterator->funcs->invalidate_current(zend_iterator);
	}
	zend_iterator_dtor(zend_iterator);

	// The wait has ended before: the exception ends this coroutine, and goes to its scope.
	if (exception != NULL) {
		zend_coroutine_t *coroutine = ZEND_ASYNC_CURRENT_COROUTINE;

		// async_iterator_apply_exception() has cancelled this coroutine too, because of this very exception
		if (coroutine != NULL && coroutine->exception != NULL) {
			OBJ_RELEASE(coroutine->exception);
			coroutine->exception = NULL;
		}

		async_rethrow_exception(exception);
	}
}

/**
 * The awaiting coroutine leaves: what still runs must not touch it, nor the result arrays, which belong to it.
 */
static void await_context_leave(async_await_context_t *await_context)
{
	await_context->results = NULL;
	await_context->errors = NULL;

	if (await_context->await_iterator != NULL) {
		await_context->await_iterator->waiting_coroutine = NULL;
	}

	await_context->dtor(await_context);
}

/**
 * This function is called by the last coroutine of the internal concurrent iterator.
 * It disposes of the await_iterator and cleans up the internal state.
 *
 * @param internal_iterator
 */
static void await_iterator_finish_callback(zend_async_iterator_t *internal_iterator)
{
	async_await_iterator_iterator_t *iterator = (async_await_iterator_iterator_t *) internal_iterator;

	async_await_iterator_t *await_iterator = iterator->await_iterator;
	iterator->await_iterator = NULL;

	await_iterator_dispose(await_iterator, &iterator->iterator);
}

/**
 * This function is called when the iterator coroutine is first entered.
 * It initializes the await_iterator and starts the iteration process.
 *
 * @return void
 */
static void iterator_coroutine_first_entry(void)
{
	zend_coroutine_t *coroutine = ZEND_ASYNC_CURRENT_COROUTINE;

	if (UNEXPECTED(coroutine == NULL)) {
		async_throw_error("Cannot run iterator coroutine");
		return;
	}

	async_await_iterator_t *await_iterator = coroutine->extended_data;
	coroutine->extended_data = NULL;

	ZEND_ASSERT(await_iterator != NULL && "The async_await_iterator_t should not be NULL");
	if (UNEXPECTED(await_iterator == NULL)) {
		async_throw_error("Cannot run concurrent iterator coroutine");
		return;
	}

	async_await_context_t *await_context = await_iterator->await_context;

	if (UNEXPECTED(await_context == NULL)) {
		await_iterator_dispose(await_iterator, NULL);
		return;
	}

	async_await_iterator_iterator_t *iterator =
			(async_await_iterator_iterator_t *) async_iterator_new(NULL,
																   await_iterator->zend_iterator,
																   NULL,
																   await_iterator_handler,
																   ZEND_ASYNC_CURRENT_SCOPE,
																   await_context->concurrency,
																   ZEND_COROUTINE_NORMAL,
																   sizeof(async_await_iterator_iterator_t));

	if (UNEXPECTED(iterator == NULL)) {
		await_iterator_dispose(await_iterator, NULL);
		return;
	}

	iterator->await_iterator = await_iterator;
	iterator->iterator.last_coroutine_dtor = await_iterator_finish_callback;
	iterator->iterator.active_coroutines++;

	async_iterator_run(&iterator->iterator);
	async_iterator_release_coroutine(&iterator->iterator);
	iterator->iterator.microtask.dtor(&iterator->iterator.microtask);
}

/**
 * This callback is triggered when the main iteration coroutine finishes.
 * It’s needed in case the coroutine gets cancelled.
 * In that scenario, extended_data will contain the async_await_iterator_t structure.
 *
 * @param event
 * @param callback
 * @param result
 * @param exception
 */
static void iterator_coroutine_finish_callback(zend_async_event_t *event,
											   zend_async_event_callback_t *callback,
											   void *result,
											   zend_object *exception)
{
	async_await_iterator_t *iterator = (async_await_iterator_t *) ((zend_coroutine_t *) event)->extended_data;

	if (iterator == NULL) {
		return;
	}

	if (exception != NULL) {
		// Resume the waiting coroutine with the exception
		ZEND_ASYNC_RESUME_WITH_ERROR(iterator->waiting_coroutine, exception, false);
	} else if (AWAIT_ITERATOR_IS_FINISHED(iterator->await_context)) {
		// If iteration is finished, resume the waiting coroutine
		ZEND_ASYNC_RESUME(iterator->waiting_coroutine);
	}
}

static void async_await_iterator_coroutine_dispose(zend_coroutine_t *coroutine)
{
	if (coroutine == NULL || coroutine->extended_data == NULL) {
		return;
	}

	async_await_iterator_t *await_iterator = (async_await_iterator_t *) coroutine->extended_data;
	coroutine->extended_data = NULL;

	await_iterator_dispose(await_iterator, NULL);
}

static void await_context_dtor(async_await_context_t *context)
{
	if (context == NULL) {
		return;
	}

	if (context->ref_count > 1) {
		context->ref_count--;
		return;
	}

	efree(context);
}

static void async_cancel_awaited_futures(async_await_context_t *await_context, HashTable *futures)
{
	zend_coroutine_t *this_coroutine = ZEND_ASYNC_CURRENT_COROUTINE;

	if (UNEXPECTED(ZEND_ASYNC_WAKER_NEW(this_coroutine) == NULL)) {
		return;
	}

	if (futures == NULL) {
		// TODO: Write code to await the coroutine Scope.
		return;
	}

	zend_ulong index;
	zend_string *key;
	zval *current;

	bool not_need_wait = true;

	ZEND_HASH_FOREACH_KEY_VAL(futures, index, key, current)
	{

		// Handle only the Coroutine objects
		if (Z_TYPE_P(current) != IS_OBJECT || false == instanceof_function(Z_OBJCE_P(current), async_ce_coroutine)) {
			continue;
		}

		zend_async_event_t *awaitable = zval_to_event(current);

		if (UNEXPECTED(EG(exception))) {
			return;
		}

		if (awaitable == NULL || ZEND_ASYNC_EVENT_IS_CLOSED(awaitable)) {
			continue;
		}

		async_await_callback_t *callback = (async_await_callback_t *)
			zend_async_coroutine_callback_new(this_coroutine,
				async_waiting_cancellation_callback, sizeof(async_await_callback_t));
		callback->await_context = await_context;

		ZEND_ASYNC_EVENT_SET_RESULT_USED(awaitable);
		ZEND_ASYNC_EVENT_SET_EXC_CAUGHT(awaitable);

		if (key != NULL) {
			ZVAL_STR(&callback->key, key);
			zval_add_ref(&callback->key);
		} else {
			ZVAL_LONG(&callback->key, index);
		}

		zend_async_resume_when(this_coroutine, awaitable, false, NULL, &callback->callback);

		if (UNEXPECTED(EG(exception))) {
			return;
		}

		not_need_wait = false;

		callback->prev_dispose = callback->callback.base.dispose;
		callback->callback.base.dispose = async_waiting_callback_dispose;
		await_context->ref_count++;
	}
	ZEND_HASH_FOREACH_END();

	if (not_need_wait) {
		return;
	}

	ZEND_ASYNC_SUSPEND();
	zend_async_waker_clean(ZEND_ASYNC_CURRENT_COROUTINE);
}

/**
 * This function is used to await multiple futures concurrently.
 * It takes an iterable of futures, a count of futures to wait for,
 * and various options for handling results and errors.
 *
 * @param iterable The iterable containing futures (array or Traversable object).
 * @param count The number of futures to wait for (0 means all).
 * @param ignore_errors Whether to ignore errors in the futures.
 * @param cancellation Optional cancellation event.
 * @param timeout Timeout for awaiting futures.
 * @param concurrency Maximum number of concurrent futures to await.
 * @param results HashTable to store results.
 * @param errors HashTable to store errors.
 * @param fill_missing_with_null Whether to fill missing results with null.
 * @param preserve_key_order Whether to preserve the order of keys in results.
 * @param cancel_on_exit Whether to cancel awaiting on exit.
 */
void async_await_futures(zval *iterable,
						 int count,
						 bool ignore_errors,
						 zend_async_event_t *cancellation,
						 zend_ulong timeout,
						 unsigned int concurrency,
						 HashTable *results,
						 HashTable *errors,
						 bool fill_missing_with_null,
						 bool preserve_key_order,
						 bool cancel_on_exit)
{
	HashTable *futures = NULL;
	zend_object_iterator *zend_iterator = NULL;
	HashTable *tmp_results = NULL;

	if (Z_TYPE_P(iterable) == IS_ARRAY) {
		futures = Z_ARR_P(iterable);
	} else if (Z_TYPE_P(iterable) == IS_OBJECT && Z_OBJCE_P(iterable)->get_iterator) {
		zend_iterator = Z_OBJCE_P(iterable)->get_iterator(Z_OBJCE_P(iterable), iterable, 0);

		if (EG(exception) == NULL && zend_iterator == NULL) {
			async_throw_error("Failed to create iterator");
		}

	} else {
		async_throw_error("Expected parameter 'iterable' to be an array or an object implementing Traversable");
	}

	if (UNEXPECTED(EG(exception))) {
		return;
	}

	zend_ulong index;
	zend_string *key;
	zval *current;

	async_await_context_t *await_context = NULL;

	if (UNEXPECTED(futures != NULL && zend_hash_num_elements(futures) == 0)) {
		return;
	}

	zend_coroutine_t *coroutine = ZEND_ASYNC_CURRENT_COROUTINE;

	if (UNEXPECTED(coroutine == NULL)) {
		if (zend_iterator != NULL) {
			zend_iterator_dtor(zend_iterator);
		}
		async_throw_error("Cannot await futures outside of a coroutine");
		return;
	}

	if (UNEXPECTED(zend_async_waker_new_with_timeout(coroutine, timeout, cancellation) == NULL)) {
		if (zend_iterator != NULL) {
			zend_iterator_dtor(zend_iterator);
		}
		return;
	}

	if (concurrency == 0) {
		concurrency = ASYNC_G(default_concurrency);
	}

	await_context = ecalloc(1, sizeof(async_await_context_t));
	await_context->total = futures != NULL ? (int) zend_hash_num_elements(futures) : 0;
	await_context->accepted_count = 0;
	await_context->waiting_count = count > 0 ? count : await_context->total;
	await_context->resolved_count = 0;
	await_context->success_count = 0;
	await_context->ignore_errors = ignore_errors;
	await_context->concurrency = concurrency;
	await_context->fill_missing_with_null = fill_missing_with_null;
	await_context->preserve_key_order = preserve_key_order;
	await_context->cancel_on_exit = cancel_on_exit;

	if (preserve_key_order && false == fill_missing_with_null) {
		tmp_results = zend_new_array(await_context->total);
		await_context->results = tmp_results;
	} else {
		await_context->results = results;
	}

	await_context->errors = errors;
	await_context->dtor = await_context_dtor;
	await_context->ref_count = 1;

	if (futures != NULL) {
		zval undef_val;
		// The PRT NULL type is used to fill the array with empty elements that will later be removed.
		ZVAL_PTR(&undef_val, NULL);

		ZEND_HASH_FOREACH_KEY_VAL(futures, index, key, current)
		{

			// An array element can be either an object implementing
			// the Awaitable interface
			// or an internal structure zend_async_event_t.

			zend_async_event_t *awaitable = zval_to_event(current);

			if (UNEXPECTED(EG(exception))) {
				goto leave;
			}

			if (awaitable == NULL) {
				continue;
			}

			async_await_callback_t *callback = (async_await_callback_t *)
				zend_async_coroutine_callback_new(coroutine, async_waiting_callback,
					sizeof(async_await_callback_t));
			callback->await_context = await_context;

			ZEND_ASYNC_EVENT_SET_RESULT_USED(awaitable);
			ZEND_ASYNC_EVENT_SET_EXC_CAUGHT(awaitable);

			if (key != NULL) {
				ZVAL_STR(&callback->key, key);
				zval_add_ref(&callback->key);

				if (await_context->results != NULL && fill_missing_with_null) {
					zend_hash_add_empty_element(await_context->results, key);
				} else if (await_context->results != NULL && preserve_key_order) {
					zend_hash_add(await_context->results, key, &undef_val);
				}

			} else {
				ZVAL_LONG(&callback->key, index);

				if (await_context->results != NULL && fill_missing_with_null) {
					zend_hash_index_add_empty_element(await_context->results, index);
				} else if (await_context->results != NULL && preserve_key_order) {
					zend_hash_index_add_new(await_context->results, index, &undef_val);
				}
			}

			/* If the awaitable already completed, replay its stored result/exception
			 * through the normal callback path so counters update correctly.
			 * Without this, resolved_count never reaches total → deadlock. */
			if (ZEND_ASYNC_EVENT_IS_CLOSED(awaitable)) {
				callback->callback.base.dispose = async_waiting_callback_dispose;
				await_context->ref_count++;

				bool *in_scheduler_context = &ZEND_ASYNC_SCHEDULER_CONTEXT;
				const bool prev_in_scheduler_context = *in_scheduler_context;
				*in_scheduler_context = true;
				ZEND_ASYNC_EVENT_REPLAY(awaitable, &callback->callback.base);
				*in_scheduler_context = prev_in_scheduler_context;

				if (AWAIT_ITERATOR_IS_FINISHED(await_context)) {
					break;
				}

				continue;
			}

			zend_async_resume_when(coroutine, awaitable, false, NULL, &callback->callback);

			if (UNEXPECTED(EG(exception))) {
				goto leave;
			}

			callback->prev_dispose = callback->callback.base.dispose;
			callback->callback.base.dispose = async_waiting_callback_dispose;
			await_context->ref_count++;
		}
		ZEND_HASH_FOREACH_END();
	} else {

		// To launch the concurrent iterator,
		// we need a separate coroutine because we're needed to suspend the current one.

		// Coroutines associated with concurrent iteration are created in a child Scope,
		// which ensures that all child tasks are stopped if the main task is cancelled.
		zend_async_scope_t *scope = ZEND_ASYNC_NEW_SCOPE(ZEND_ASYNC_CURRENT_SCOPE);

		if (UNEXPECTED(scope == NULL)) {
			zend_iterator_dtor(zend_iterator);
			goto leave;
		}

		zend_coroutine_t *iterator_coroutine = ZEND_ASYNC_SPAWN_WITH_SCOPE_EX(scope, ZEND_COROUTINE_NORMAL);

		if (UNEXPECTED(iterator_coroutine == NULL)) {
			zend_iterator_dtor(zend_iterator);
			scope->try_to_dispose(scope);
			goto leave;
		}

		await_context->scope = scope;
		iterator_coroutine->internal_entry = iterator_coroutine_first_entry;

		async_await_iterator_t *iterator = ecalloc(1, sizeof(async_await_iterator_t));
		iterator->zend_iterator = zend_iterator;
		iterator->waiting_coroutine = coroutine;
		iterator->iterator_coroutine = iterator_coroutine;
		iterator->await_context = await_context;
		await_context->await_iterator = iterator;
		await_context->ref_count++;

		iterator_coroutine->extended_data = iterator;
		iterator_coroutine->extended_dispose = async_await_iterator_coroutine_dispose;

		zend_async_resume_when(coroutine, &iterator_coroutine->event, false, iterator_coroutine_finish_callback, NULL);

		if (UNEXPECTED(EG(exception))) {
			// At this point, we don’t free the iterator
			// because it now belongs to the coroutine and must be destroyed there.
			goto leave;
		}
	}

	/* Drain any error queued by a synchronous-REPLAY short-path resume
	 * (in_scheduler_context branch in async_coroutine_resume) so the
	 * exception is not silently dropped by zend_async_waker_clean. Mirrors
	 * the scheduler's "resuming:" rethrow at scheduler.c. */
	if (coroutine->waker->error != NULL) {
		zend_object *error = coroutine->waker->error;
		coroutine->waker->error = NULL;
		async_rethrow_exception(error);
	}

	if (coroutine->waker->events.nNumOfElements > 0) {
		/* Fix #103: when REPLAY synchronously fired a callback for an already
		 * closed event during iteration (e.g. Future #2 of [F1, F2] is already
		 * completed), the await condition can be satisfied before we get here.
		 * Suspending in that case would block forever — there is no listener
		 * left that would wake us up, only stale callbacks on the unresolved
		 * triggers. Skip SUSPEND but still clean the waker so those stale
		 * callbacks are removed and reference counts decremented. */
		if (!AWAIT_ITERATOR_IS_FINISHED(await_context)) {
			ZEND_ASYNC_SUSPEND();
		}
		zend_async_waker_clean(ZEND_ASYNC_CURRENT_COROUTINE);
	}

	// If the await on futures has completed and
	// the automatic cancellation mode for pending coroutines is active.
	// !Note! that at this point we are finally awaiting the completion of all cancelled Futures.
	if (await_context->cancel_on_exit) {
		async_cancel_awaited_futures(await_context, futures);
	}

	// Remove all undefined buckets from the results array.
	if (tmp_results != NULL) {

		// foreach results as key => value
		// if value is PTR then continue
		ZEND_HASH_FOREACH_KEY_VAL(tmp_results, index, key, current)
		{
			if (Z_TYPE_P(current) == IS_PTR && Z_PTR_P(current) == NULL) {
				continue;
			}

			if (key != NULL) {
				if (EXPECTED(zend_hash_update(results, key, current) != NULL)) {
					zval_add_ref(current);
				}
			} else {
				if (EXPECTED(zend_hash_index_update(results, index, current) != NULL)) {
					zval_add_ref(current);
				}
			}
		}
		ZEND_HASH_FOREACH_END();

	}

leave:
	// Nothing that still runs may resume this coroutine, or write into the results it takes with it
	zend_async_waker_clean(coroutine);
	await_context_leave(await_context);

	if (tmp_results != NULL) {
		zend_array_release(tmp_results);
	}
}

static zend_async_channel_t *
async_new_channel_stub(size_t buffer_size, bool resizable, bool thread_safe, size_t extra_size)
{
	return NULL;
}

static zend_object *async_new_channel_obj_stub(zend_async_channel_t *channel)
{
	return NULL;
}

///////////////////////////////////////////////////////////////////////////////
// Pool API wrappers
///////////////////////////////////////////////////////////////////////////////

static zend_async_pool_t *async_new_pool(zend_async_pool_factory_fn factory,
										 zend_async_pool_destructor_fn destructor,
										 zend_async_pool_healthcheck_fn healthcheck,
										 zend_async_pool_before_acquire_fn before_acquire,
										 zend_async_pool_before_release_fn before_release,
										 uint32_t min_size,
										 uint32_t max_size,
										 uint32_t healthcheck_interval_ms,
										 size_t extra_size)
{
	async_pool_t *pool = zend_async_pool_create_internal(factory,
														 destructor,
														 healthcheck,
														 before_acquire,
														 before_release,
														 min_size,
														 max_size,
														 healthcheck_interval_ms);
	return pool ? &pool->base : NULL;
}

static zend_object *async_new_pool_obj(zend_async_pool_t *pool)
{
	return async_pool_create_object_for_pool((async_pool_t *) pool);
}

static bool async_pool_acquire_wrapper(zend_async_pool_t *pool, zval *result, zend_long timeout_ms)
{
	return zend_async_pool_acquire((async_pool_t *) pool, result, timeout_ms);
}

static bool async_pool_try_acquire_wrapper(zend_async_pool_t *pool, zval *result)
{
	return zend_async_pool_try_acquire((async_pool_t *) pool, result);
}

static void async_pool_release_wrapper(zend_async_pool_t *pool, zval *resource)
{
	zend_async_pool_release((async_pool_t *) pool, resource);
}

static void async_pool_close_wrapper(zend_async_pool_t *pool)
{
	zend_async_pool_close((async_pool_t *) pool);
}

void async_pool_api_register(void)
{
	zend_async_pool_api_register(PHP_ASYNC_NAME_VERSION,
								 false,
								 async_new_pool,
								 async_new_pool_obj,
								 async_pool_acquire_wrapper,
								 async_pool_try_acquire_wrapper,
								 async_pool_release_wrapper,
								 async_pool_close_wrapper);
}

/* Resolves a fired cancellation token into an appropriate exception.
 * For Future tokens: marks as used + exception-caught to suppress warnings.
 * Exception logic:
 *   - Closed with CancellationException → rethrow it directly
 *   - Closed with other exception       → throw AsyncCancellation with original as $previous
 *   - Closed without exception          → throw generic AsyncCancellation
 * Returns false if the token has not yet fired. */
bool async_resolve_cancel_token(zend_object *token)
{
	zend_async_event_t *event = ZEND_ASYNC_OBJECT_TO_EVENT(token);

	if (instanceof_function(token->ce, async_ce_future)) {
		ZEND_ASYNC_EVENT_SET_RESULT_USED(event);
		ZEND_ASYNC_EVENT_SET_EXC_CAUGHT(event);
	}

	if (!ZEND_ASYNC_EVENT_IS_CLOSED(event)) {
		return false;
	}

	zend_object *exception = NULL;
	ZEND_ASYNC_EVENT_EXTRACT_RESULT_OR_ERROR(event, NULL, &exception);

	/* Always wrap in OperationCanceledException so the caller can distinguish
	 * a cancellation-token exception from an exception thrown by the awaitable itself. */
	zend_object *cancel_exc = async_new_exception(ZEND_ASYNC_GET_CE(ZEND_ASYNC_EXCEPTION_OPERATION_CANCELLED),
												  "Operation has been cancelled");

	if (exception != NULL) {
		zend_exception_set_previous(cancel_exc, exception);
	}

	async_rethrow_exception(cancel_exc);

	return true;
}

static zend_execute_data *async_coroutine_get_execute_data(zend_coroutine_t *coroutine)
{
	async_coroutine_t *async_coroutine = (async_coroutine_t *) coroutine;
	if (async_coroutine->fiber_context != NULL) {
		return async_coroutine->fiber_context->execute_data;
	}
	return NULL;
}

void async_api_register(void)
{
	zend_async_coroutine_get_execute_data_fn = async_coroutine_get_execute_data;

	zend_async_scheduler_register(PHP_ASYNC_NAME_VERSION,
								  false,
								  async_scheduler_launch,
								  async_new_coroutine,
								  async_new_scope,
								  (zend_async_new_context_t) async_context_new,
								  spawn,
								  async_coroutine_suspend,
								  async_scheduler_coroutine_enqueue,
								  async_coroutine_resume,
								  async_coroutine_cancel,
								  async_scope_drain_after_cancellation,
								  async_spawn_and_throw,
								  start_graceful_shutdown,
								  async_waker_new,
								  async_waker_destroy,
								  get_coroutines,
								  add_microtask,
								  get_awaiting_info,
								  async_get_class_ce,
								  (zend_async_new_iterator_t) async_iterator_new,
								  async_new_future,
								  async_new_channel_stub,
								  async_new_future_obj,
								  async_new_channel_obj_stub,
								  async_new_group,
								  engine_shutdown,
								  async_thread_snapshot_create_api,
								  async_thread_snapshot_destroy_api,
								  async_thread_run,
								  async_thread_load_result);
}