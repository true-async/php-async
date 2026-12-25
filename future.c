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

#include "future.h"
#include "php_async.h"
#include "exceptions.h"
#include "async_API.h"
#include "future_arginfo.h"
#include "zend_exceptions.h"
#include "zend_closures.h"
#include "zend_common.h"
#include "scheduler.h"
#include "iterator.h"
#include "scope.h"
#include "release.h"
#include "zend_smart_str.h"
#include "thread.h"

///////////////////////////////////////////////////////////
/// Architecture Overview
///////////////////////////////////////////////////////////
/*
 * Future Module Architecture
 * ==========================
 *
 * This module implements Future pattern on top of the core zend_future_t event.
 *
 * Core Layer (Zend/zend_async_API.h):
 * ------------------------------------
 * zend_future_t - Low-level event container
 *   - Stores result/exception
 *   - Manages event lifecycle (start/stop)
 *   - Maintains callback list
 *   - NO business logic, only event mechanics
 *
 * Module Layer (ext/async/):
 * --------------------------
 * FutureState (async_future_state_t) - Mutable container
 *   - PHP object wrapper around zend_future_t
 *   - Provides complete() and error() methods
 *   - Owns the underlying zend_future_t
 *
 * Future (async_future_t) - Readonly container with transformation chain
 *   - PHP object wrapper around the SAME zend_future_t
 *   - Provides map(), catch(), finally(), await() methods
 *   - Stores child_futures created by transformations
 *   - Stores mapper callable (if this Future is a child)
 *   - Subscribes to zend_future_t via callback mechanism
 *
 * Object Ownership Scheme:
 * ------------------------
 *
 *   FutureState (PHP object)
 *       │
 *       │ owns (ref_count)
 *       ▼
 *   zend_future_t (core event)  ◄────┐
 *       │                            │ references (callback subscription)
 *       │ has callbacks              │
 *       │                            │
 *       ├─► callback 1               │
 *       ├─► callback 2               │
 *       └─► Future callback ─────────┘
 *               │
 *               │ when triggered
 *               ▼
 *           Future (PHP object)
 *               │
 *               │ owns
 *               ▼
 *           child_futures[] ──► [Future2, Future3, ...]
 *
 * Event Flow:
 * -----------
 * 1. FutureState->complete() called
 *    └─► zend_future_t->stop() triggered (core)
 *        └─► ZEND_ASYNC_CALLBACKS_NOTIFY() (core - simple iteration)
 *            └─► Future callback handler invoked (module)
 *                └─► async_iterator_run_in_coroutine() (module)
 *                    └─► Process each child future in SEPARATE coroutine
 *                        └─► Call mapper callable
 *                            └─► Resolve child future
 *
 * Key Design Principles:
 * ----------------------
 * - Core (zend_future_t) has NO knowledge of Future/FutureState
 * - Core only manages event lifecycle and callback notification
 * - Module implements business logic via callback subscription
 * - Child futures are processed in separate coroutine (NOT synchronously!)
 * - Iterator ensures proper async execution without blocking
 */

#define FUTURE_METHOD(name) PHP_METHOD(Async_Future, name)
#define FUTURE_STATE_METHOD(name) PHP_METHOD(Async_FutureState, name)

#define SCHEDULER_LAUNCH \
	if (UNEXPECTED(ZEND_ASYNC_CURRENT_COROUTINE == NULL)) { \
		async_scheduler_launch(); \
		if (UNEXPECTED(EG(exception) != NULL)) { \
			RETURN_THROWS(); \
		} \
	}


zend_class_entry *async_ce_future_state = NULL;
zend_class_entry *async_ce_future = NULL;

static zend_object_handlers async_future_state_handlers;
static zend_object_handlers async_future_handlers;

///////////////////////////////////////////////////////////
/// Future callback structure
///////////////////////////////////////////////////////////

/**
 * Callback structure for Future object.
 * When parent future completes, this callback processes child futures.
 */
typedef struct
{
	zend_async_event_callback_t base;
	async_future_t *future_obj;
	async_scope_weak_t *scope;   /* Scope captured at map()/catch()/finally() call time, NULL before the scheduler has started */
} async_future_callback_t;

/**
 * Context structure for processing a single mapper in a coroutine.
 * Used when source future is already completed.
 */
typedef struct
{
	async_future_t *child_future_obj;
	zend_future_t *parent_future;
} future_mapper_context_t;

///////////////////////////////////////////////////////////
/// Future Iterator (zend_object_iterator)
///////////////////////////////////////////////////////////

/**
 * Custom zend_object_iterator for efficient future chain traversal.
 * Instead of creating a new async_iterator for each future level,
 * this iterator maintains a queue of futures and iterates through
 * their children in a flat manner.
 *
 * Flow:
 * 1. Parent future resolves, adds itself to future_queue
 * 2. Iterator picks parent from queue, iterates its child_futures
 * 3. When child resolves and has its own children, child is added to queue
 * 4. Single iterator processes entire future tree
 */
typedef struct
{
	zend_object_iterator it;

	/* Queue of futures to process (FIFO) */
	zend_array *future_queue;
	uint32_t queue_hash_iter;
	HashPosition queue_pos;

	/* Current parent future being processed */
	async_future_t *current_parent;

	/* Position in current_parent->child_futures */
	uint32_t child_hash_iter;
	HashPosition child_pos;

	/* Where in current_parent->child_futures the child given to the handler is */
	HashPosition served_pos;

	/* Current child for get_current_data() */
	zval current_child;
} future_iterator_t;

static void
process_future_mapper(zend_future_t *parent_future, async_future_t *child_future_obj, const async_iterator_t *async_iter);

/* Forward declarations for future_iterator functions */
static void future_iterator_dtor(zend_object_iterator *iter);
static zend_result future_iterator_valid(zend_object_iterator *iter);
static zval *future_iterator_get_current_data(zend_object_iterator *iter);
static void future_iterator_get_current_key(zend_object_iterator *iter, zval *key);
static void future_iterator_move_forward(zend_object_iterator *iter);
static void future_iterator_rewind(zend_object_iterator *iter);

static const zend_object_iterator_funcs future_iterator_funcs = {
	.dtor = future_iterator_dtor,
	.valid = future_iterator_valid,
	.get_current_data = future_iterator_get_current_data,
	.get_current_key = future_iterator_get_current_key,
	.move_forward = future_iterator_move_forward,
	.rewind = future_iterator_rewind,
	.invalidate_current = NULL,
	.get_gc = NULL,
};

/**
 * Create a new future_iterator_t.
 */
static future_iterator_t *future_iterator_create(async_future_t *first_future)
{
	future_iterator_t *iterator = ecalloc(1, sizeof(future_iterator_t));

	zend_iterator_init(&iterator->it);
	iterator->it.funcs = &future_iterator_funcs;

	/* Create queue and add first future */
	iterator->future_queue = zend_new_array(4);
	iterator->queue_hash_iter = (uint32_t) -1;

	zval first;
	ZVAL_OBJ(&first, &first_future->std);
	Z_ADDREF(first);
	zend_hash_next_index_insert(iterator->future_queue, &first);

	iterator->current_parent = NULL;
	iterator->child_hash_iter = (uint32_t) -1;
	ZVAL_UNDEF(&iterator->current_child);

	return iterator;
}

/**
 * Destructor for future_iterator_t.
 */
static void future_iterator_dtor(zend_object_iterator *iter)
{
	future_iterator_t *iterator = (future_iterator_t *) iter;

	if (iterator->queue_hash_iter != (uint32_t) -1) {
		zend_hash_iterator_del(iterator->queue_hash_iter);
		iterator->queue_hash_iter = (uint32_t) -1;
	}

	if (iterator->child_hash_iter != (uint32_t) -1) {
		zend_hash_iterator_del(iterator->child_hash_iter);
		iterator->child_hash_iter = (uint32_t) -1;
	}

	if (iterator->future_queue != NULL) {
		zend_array_destroy(iterator->future_queue);
		iterator->future_queue = NULL;
	}

	zval_ptr_dtor(&iterator->current_child);
	ZVAL_UNDEF(&iterator->current_child);

	iterator->current_parent = NULL;

	// Note: don't efree here - zend_objects_store handles the memory
}

/**
 * Settles a child whose callback will not be called any more, because the coroutine for it was cancelled
 * or could not be started: whoever awaits the child would wait forever. A cancellation does not hide the
 * failure of the source from a map() child, whose callback was not to be called.
 *
 * @param reason What to reject it with, NULL for a cancellation
 */
static void future_child_reject_left(
		zend_future_t *source, async_future_t *child, zend_object *reason, future_iterator_t *iterator)
{
	zend_future_t *child_future = (zend_future_t *) child->event;

	if (EXPECTED(child_future == NULL || ZEND_FUTURE_IS_COMPLETED(child_future)) || UNEXPECTED(CG(unclean_shutdown))) {
		return;
	}

	async_exception_stash_t stash;
	async_exception_stash(&stash);

	/* A failure goes on, somebody behind may take it. A value does not: callbacks of a cancelled scope would work on. */
	if (reason == NULL && source->exception != NULL && child->mapper_type == ASYNC_FUTURE_MAPPER_SUCCESS) {
		process_future_mapper(source, child, NULL);
		async_exception_unstash(&stash);
		return;
	}

	if (reason != NULL) {
		GC_ADDREF(reason);
	} else {
		reason = async_new_exception(async_ce_cancellation_exception,
									 "The coroutine of the Future callback was cancelled before the callback was called");
	}

	ZEND_FUTURE_REJECT_WITH_ITERATOR(child_future, reason, iterator);
	OBJ_RELEASE(reason);
	async_exception_unstash(&stash);
}

/**
 * Does it for every child of the iterator that was not taken out yet.
 *
 * @param refusal NULL when the coroutine was cancelled: the Futures made from a child are told by an iterator
 * of their own then, and their catch() and finally() callbacks run. After a refusal to start a coroutine no
 * other would start either, so that they join the queue and are rejected here.
 */
static void future_iterator_reject_left(future_iterator_t *iterator, zend_object *refusal)
{
	if (iterator->future_queue == NULL) {
		return;
	}

	zval *parent;

	for (zend_ulong i = 0; (parent = zend_hash_index_find(iterator->future_queue, i)) != NULL; i++) {
		const async_future_t *source = ASYNC_FUTURE_FROM_OBJ(Z_OBJ_P(parent));
		HashTable *children = source->child_futures;
		zval *child;

		if (children == NULL) {
			continue;
		}

		ZEND_HASH_FOREACH_VAL(children, child)
		{
			future_child_reject_left((zend_future_t *) source->event,
									 ASYNC_FUTURE_FROM_OBJ(Z_OBJ_P(child)),
									 refusal,
									 refusal != NULL ? iterator : NULL);
		}
		ZEND_HASH_FOREACH_END();
	}
}

/**
 * Extended destructor for async_iterator_t.
 * Called from iterator_dtor to properly clean up the zend_iterator.
 */
static void future_async_iterator_dtor(zend_async_iterator_t *async_iter)
{
	async_iterator_t *iterator = (async_iterator_t *) async_iter;

	if (iterator->extended_data != NULL) {
		future_iterator_reject_left(iterator->extended_data, NULL);
	}

	// Clear extended_data since zend_iterator_dtor will free the memory
	iterator->extended_data = NULL;

	if (iterator->zend_iterator != NULL) {
		zend_object_iterator *zend_iter = iterator->zend_iterator;
		iterator->zend_iterator = NULL;
		zend_iterator_dtor(zend_iter);
	}
}

/**
 * Move to next parent from the queue.
 * Returns true if a new parent was found, false if queue is empty.
 */
static bool future_iterator_next_parent(future_iterator_t *iterator)
{
	if (iterator->child_hash_iter != (uint32_t) -1) {
		zend_hash_iterator_del(iterator->child_hash_iter);
		iterator->child_hash_iter = (uint32_t) -1;
	}

	iterator->current_parent = NULL;

	if (iterator->future_queue == NULL || zend_hash_num_elements(iterator->future_queue) == 0) {
		return false;
	}

	/* Get next future from queue */
	if (iterator->queue_hash_iter == (uint32_t) -1) {
		zend_hash_internal_pointer_reset_ex(iterator->future_queue, &iterator->queue_pos);
		iterator->queue_hash_iter = zend_hash_iterator_add(iterator->future_queue, iterator->queue_pos);
	} else {
		iterator->queue_pos = zend_hash_iterator_pos(iterator->queue_hash_iter, iterator->future_queue);
		zend_hash_move_forward_ex(iterator->future_queue, &iterator->queue_pos);
		EG(ht_iterators)[iterator->queue_hash_iter].pos = iterator->queue_pos;
	}

	zval *next_future_zval = zend_hash_get_current_data_ex(iterator->future_queue, &iterator->queue_pos);
	if (next_future_zval == NULL) {
		return false;
	}

	iterator->current_parent = ASYNC_FUTURE_FROM_OBJ(Z_OBJ_P(next_future_zval));

	/* Initialize child iteration if parent has children */
	if (iterator->current_parent->child_futures != NULL &&
		zend_hash_num_elements(iterator->current_parent->child_futures) > 0) {

		zend_hash_internal_pointer_reset_ex(iterator->current_parent->child_futures, &iterator->child_pos);
		iterator->child_hash_iter =
				zend_hash_iterator_add(iterator->current_parent->child_futures, iterator->child_pos);

		return true;
	}

	/* Parent has no children, try next parent */
	return future_iterator_next_parent(iterator);
}

/**
 * Check if iteration is valid.
 * If current parent has no more children, switches to next parent from queue.
 */
static zend_result future_iterator_valid(zend_object_iterator *iter)
{
	future_iterator_t *iterator = (future_iterator_t *) iter;

	while (true) {
		if (iterator->current_parent == NULL) {
			/* Try to get next parent from queue */
			if (!future_iterator_next_parent(iterator)) {
				return FAILURE;
			}
			continue;
		}

		if (iterator->current_parent->child_futures == NULL) {
			/* Parent has no children, try next */
			if (!future_iterator_next_parent(iterator)) {
				return FAILURE;
			}
			continue;
		}

		zval *current = zend_hash_get_current_data_ex(iterator->current_parent->child_futures, &iterator->child_pos);

		if (current != NULL) {
			return SUCCESS;
		}

		/* No more children, try next parent */
		if (!future_iterator_next_parent(iterator)) {
			return FAILURE;
		}
	}
}

/**
 * Get current child future.
 */
static zval *future_iterator_get_current_data(zend_object_iterator *iter)
{
	future_iterator_t *iterator = (future_iterator_t *) iter;

	if (iterator->current_parent == NULL || iterator->current_parent->child_futures == NULL) {
		return NULL;
	}

	zval *current = zend_hash_get_current_data_ex(iterator->current_parent->child_futures, &iterator->child_pos);

	if (current != NULL) {
		zval_ptr_dtor(&iterator->current_child);
		ZVAL_COPY(&iterator->current_child, current);
		return &iterator->current_child;
	}

	return NULL;
}

/**
 * Get current key (numeric index).
 */
static void future_iterator_get_current_key(zend_object_iterator *iter, zval *key)
{
	ZVAL_LONG(key, iter->index);
}

/**
 * Move to next child or next parent.
 *
 * IMPORTANT: move_forward is called BEFORE the handler in PHP's iterate() loop.
 * We must NOT reset current_parent here because the handler still needs it
 * to process the current element. Instead, we just move the position forward.
 * The actual parent switch happens in valid() when we detect no more children.
 */
static void future_iterator_move_forward(zend_object_iterator *iter)
{
	future_iterator_t *iterator = (future_iterator_t *) iter;

	iter->index++;

	if (iterator->current_parent == NULL || iterator->current_parent->child_futures == NULL) {
		/* Will be handled by valid() */
		return;
	}

	iterator->served_pos = iterator->child_pos;

	/* Move to next child */
	zend_hash_move_forward_ex(iterator->current_parent->child_futures, &iterator->child_pos);

	if (iterator->child_hash_iter != (uint32_t) -1) {
		EG(ht_iterators)[iterator->child_hash_iter].pos = iterator->child_pos;
	}

	/* Don't call future_iterator_next_parent here!
	 * valid() will detect there are no more children and switch parent. */
}

/**
 * Rewind to start.
 */
static void future_iterator_rewind(zend_object_iterator *iter)
{
	future_iterator_t *iterator = (future_iterator_t *) iter;

	iter->index = 0;

	/* Reset queue position */
	if (iterator->queue_hash_iter != (uint32_t) -1) {
		zend_hash_iterator_del(iterator->queue_hash_iter);
		iterator->queue_hash_iter = (uint32_t) -1;
	}

	if (iterator->child_hash_iter != (uint32_t) -1) {
		zend_hash_iterator_del(iterator->child_hash_iter);
		iterator->child_hash_iter = (uint32_t) -1;
	}

	iterator->current_parent = NULL;

	/* Start from first parent in queue */
	future_iterator_next_parent(iterator);
}

/* Forward declarations */
static void shared_state_deliver(zend_future_shared_state_t *state);
static void shared_state_await_load(const zend_future_shared_state_t *state);
static bool future_failure_is_untaken(const zend_future_t *future);
static void future_failure_throw(const zend_future_t *future, zend_object *exception);
static zend_result future_mappers_handler(async_iterator_t *iterator, zval *current, zval *key);
static void async_future_callback_handler(zend_async_event_t *event,
										  zend_async_event_callback_t *callback,
										  void *result,
										  zend_object *exception);
static void async_future_callback_dispose(zend_async_event_callback_t *callback, zend_async_event_t *event);
static void async_future_create_mapper(INTERNAL_FUNCTION_PARAMETERS, async_future_mapper_type_t mapper_type);
async_future_t *async_future_obj_create(void);
static void future_mapper_coroutine_entry(void);
static void future_mapper_context_dispose(zend_coroutine_t *coroutine);

///////////////////////////////////////////////////////////
/// zend_future_t event handlers
///////////////////////////////////////////////////////////

static bool zend_future_event_start(zend_async_event_t *event)
{
	/* Nothing to start for zend_future_t */
	return true;
}

/**
 * The method that is called to resolve the Future (complete or reject).
 * This method must be triggered only once.
 * This is the proper method for completing futures, NOT stop().
 *
 * @param event The future event
 * @param iterator If not NULL, the future_iterator_t to add children to
 */
static bool zend_future_resolve(zend_async_event_t *event, void *iterator)
{
	if (ZEND_ASYNC_EVENT_IS_CLOSED(event)) {
		return true;
	}

	ZEND_ASYNC_EVENT_SET_CLOSED(event);

	zend_future_t *future = (zend_future_t *) event;

	/* An awaiter that it resumes may hold the last reference. */
	ZEND_ASYNC_EVENT_ADD_REF(event);

	/* Record where the Future was completed */
	zend_apply_current_filename_and_line(&future->completed_filename, &future->completed_lineno);

	/* An await() that ended early has marked the exception as caught, and is not there to take it. A cancellation
	 * is no failure: a Future is often cancelled right after such an await(). Nor is the one of a Future that an
	 * await function did not need, having its results. */
	if (UNEXPECTED(future->exception != NULL && event->callbacks.length == 0
				   && 0 == (event->flags & ASYNC_FUTURE_F_NOT_NEEDED)
				   && false == instanceof_function(future->exception->ce, async_ce_cancellation_exception))) {
		ZEND_ASYNC_EVENT_CLR_EXC_CAUGHT(event);
	}

	// Notify regular callbacks (awaiters) with result/exception
	ZEND_ASYNC_CALLBACKS_NOTIFY(event, &future->result, future->exception);

	// Notify resolve_callbacks (map/catch/finally chains) with iterator
	zend_async_callbacks_vector_notify(&future->resolve_callbacks, event, iterator);

	// The chain has been handed to the mapper iterator (which now holds its own ref on each source),
	// so dispose the subscriptions now instead of at future teardown. Their dispose drops the strong
	// ref on the source Future, breaking the source <-> event cycle that the GC cannot see -- without
	// this a temporary source would be kept alive to end of request. A completed future takes no new
	// resolve_callbacks (map/catch/finally then spawn immediately), so freeing here loses nothing.
	zend_async_callbacks_vector_free(&future->resolve_callbacks, event);

	if (ZEND_ASYNC_EVENT_IS_EXCEPTION_HANDLED(event)) {
		ZEND_FUTURE_SET_EXCEPTION_CAUGHT(future);
	}

	if (future_failure_is_untaken(future)) {
		async_track_unobserved_exception(event);
	}

	ZEND_ASYNC_EVENT_RELEASE(event);

	return true;
}

/**
 * Standard event stop method.
 * For futures, this does nothing - all completion logic is in resolve().
 */
static bool zend_future_event_stop(zend_async_event_t *event)
{
	return true;
}

static bool zend_future_add_callback(zend_async_event_t *event, zend_async_event_callback_t *callback)
{
	zend_future_t *future = (zend_future_t *) event;

	/* Late subscribe on a completed future: notify already fired, fire inline. */
	if (ZEND_FUTURE_IS_COMPLETED(future)) {
		callback->callback(event, callback, &future->result, future->exception);
		return EG(exception) == NULL;
	}

	event->flags &= ~ASYNC_FUTURE_F_NOT_NEEDED;

	return zend_async_callbacks_push(event, callback);
}

static bool zend_future_del_callback(zend_async_event_t *event, zend_async_event_callback_t *callback)
{
	return zend_async_callbacks_remove(event, callback);
}

static bool zend_future_replay(zend_async_event_t *event,
							   zend_async_event_callback_t *callback,
							   zval *result,
							   zend_object **exception)
{
	zend_future_t *future = (zend_future_t *) event;

	if (!ZEND_FUTURE_IS_COMPLETED(future)) {
		return false;
	}

	if (callback != NULL) {
		callback->callback(event, callback, &future->result, future->exception);
		return EG(exception) == NULL;
	}

	if (result != NULL && future->exception == NULL) {
		ZVAL_COPY(result, &future->result);
	}

	if (future->exception != NULL) {
		if (exception != NULL) {
			*exception = future->exception;
			GC_ADDREF(future->exception);
		} else {
			GC_ADDREF(future->exception);
			async_rethrow_exception(future->exception);
		}
	}

	return EG(exception) == NULL;
}

static zend_string *zend_future_info(zend_async_event_t *event)
{
	const zend_future_t *future = (zend_future_t *) event;

	return zend_strpprintf(0, "FutureState(%s)", ZEND_FUTURE_IS_COMPLETED(future) ? "completed" : "pending");
}

/**
 * Where a Future was made: a slot in the memory of its event, which `extra_offset` tells. NULL for a remote future,
 * whose failure nobody has to take.
 */
static async_scope_weak_t **future_scope(const zend_future_t *future)
{
	return future->event.extra_offset != 0
			? (async_scope_weak_t **) ((char *) future + future->event.extra_offset)
			: NULL;
}

static void future_scope_capture(zend_async_event_t *event, const size_t offset)
{
	event->extra_offset = (uint32_t) offset;
	*future_scope((zend_future_t *) event) =
			ZEND_ASYNC_CURRENT_SCOPE != NULL ? async_scope_weak_get(ZEND_ASYNC_CURRENT_SCOPE) : NULL;
}

/** Whether the Future has failed and nobody has taken the exception. A cancellation is no failure. */
static bool future_failure_is_untaken(const zend_future_t *future)
{
	return future->exception != NULL && false == ZEND_FUTURE_IS_EXCEPTION_CAUGHT(future)
			&& false == ZEND_FUTURE_IS_IGNORED(future) && future_scope(future) != NULL
			&& false == instanceof_function(future->exception->ce, async_ce_cancellation_exception);
}

/**
 * Reports an exception after a fatal error or an uncaught exception, when no PHP code is to run any more. Not as an
 * E_WARNING, which a user error handler gets, and not with the __toString() of the script. Takes the reference.
 */
static void future_failure_print(zend_object *exception)
{
	const zend_class_entry *base = zend_get_exception_base(exception);
	zval text, rv;
	ZVAL_UNDEF(&text);

	/* The unwinding after the memory limit, for one. */
	async_exception_stash_t stash;
	async_exception_stash(&stash);

	/* No function can be called then, and the trace stays out. */
	if (EXPECTED(false == ZEND_HAS_OOM())) {
		zend_call_known_instance_method_with_0_params(base->__tostring, exception, &text);
	}

	if (UNEXPECTED(EG(exception) != NULL)) {
		zend_clear_exception();
	}

	zend_string *file = zval_get_string(zend_read_property_ex(base, exception, ZSTR_KNOWN(ZEND_STR_FILE), 1, &rv));
	const zend_long line = zval_get_long(zend_read_property_ex(base, exception, ZSTR_KNOWN(ZEND_STR_LINE), 1, &rv));

	if (EXPECTED(Z_TYPE(text) == IS_STRING)) {
		zend_error_at(E_CORE_WARNING, file, line, "Uncaught %pS\n  thrown", Z_STR(text));
	} else {
		zend_string *message = async_exception_get_message(exception);
		zend_error_at(E_CORE_WARNING, file, line, "Uncaught %s: %s", ZSTR_VAL(exception->ce->name), ZSTR_VAL(message));
		zend_string_release(message);
	}

	zend_string_release(file);
	zval_ptr_dtor(&text);
	OBJ_RELEASE(exception);
	async_exception_unstash(&stash);
}

/* A script may outlive a fatal error: the HTTP server answers a request over the memory limit with 500 and goes on. */
static bool future_failure_is_after_fatal_error(void)
{
	return CG(unclean_shutdown)
			|| (ASYNC_G(fatal_error) && ((EG(flags) & EG_FLAGS_IN_SHUTDOWN) || ZEND_ASYNC_GRACEFUL_SHUTDOWN));
}

/** What the coroutine of a failure throws: the exception, or that of the Future if nobody has taken it by then. */
typedef struct
{
	zend_object *exception;
	zend_future_t *future;
	/* How many failures caused one another: a handler that was called for one may drop another Future that failed. */
	uint32_t depth;
} future_failure_t;

/* The handlers of a script that ends are called for so many. */
#define FUTURE_FAILURE_MAX_DEPTH 2

/* The exception with a reference, or NULL. */
static zend_object *future_failure_take(future_failure_t *failure)
{
	zend_object *exception = failure->exception;
	zend_future_t *future = failure->future;

	failure->exception = NULL;
	failure->future = NULL;

	if (future != NULL) {
		if (future_failure_is_untaken(future)) {
			exception = future->exception;
			GC_ADDREF(exception);
			ZEND_FUTURE_SET_EXCEPTION_CAUGHT(future);
			ZEND_FUTURE_SET_USED(future);
		}

		ZEND_ASYNC_EVENT_RELEASE(&future->event);
	}

	if (exception != NULL && UNEXPECTED(false == async_can_report_exception())) {
		OBJ_RELEASE(exception);
		return NULL;
	}

	/* A TaskGroup gives no message, and the report of an uncaught exception does not look inside. */
	if (exception != NULL && UNEXPECTED(instanceof_function(exception->ce, async_ce_composite_exception))) {
		zend_string *message = async_exception_get_message(exception);
		zval property;
		ZVAL_STR(&property, message);
		zend_update_property_ex(async_ce_composite_exception, exception, ZSTR_KNOWN(ZEND_STR_MESSAGE), &property);
		zend_string_release(message);
	}

	if (exception != NULL && UNEXPECTED(future_failure_is_after_fatal_error())) {
		future_failure_print(exception);
		return NULL;
	}

	return exception;
}

/* set_exception_handler() gets the exception itself, and one that it throws is fatal, as outside of a coroutine: Zend
 * drops it when a function called the handler. */
static void future_failure_report(zend_object *exception, const bool use_handler)
{
	zend_execute_data *execute_data = EG(current_execute_data);

	EG(current_execute_data) = NULL;
	async_report_unobserved_exception(exception, use_handler);
	EG(current_execute_data) = execute_data;
}

static void future_failure_coroutine_entry(void)
{
	zend_coroutine_t *coroutine = ZEND_ASYNC_CURRENT_COROUTINE;
	future_failure_t *failure = coroutine->extended_data;
	zend_object *exception = future_failure_take(failure);

	if (exception == NULL) {
		return;
	}

	const bool is_script_over = (EG(flags) & EG_FLAGS_IN_SHUTDOWN) || ZEND_ASYNC_GRACEFUL_SHUTDOWN;

	if (UNEXPECTED(failure->depth > FUTURE_FAILURE_MAX_DEPTH && is_script_over)) {
		future_failure_report(exception, false);
		return;
	}

	if (Z_TYPE(EG(user_exception_handler)) == IS_UNDEF) {
		async_rethrow_exception(exception);
		return;
	}

	if (ZEND_ASYNC_SCOPE_CATCH(coroutine->scope,
							   coroutine,
							   NULL,
							   exception,
							   false,
							   ZEND_ASYNC_SCOPE_IS_DISPOSE_SAFELY(coroutine->scope))) {
		OBJ_RELEASE(exception);
		return;
	}

	/* What a handler of the scope has thrown takes its place. */
	exception = zend_exception_merge(exception, true, true);

	if (is_script_over) {
		future_failure_report(exception, true);
		return;
	}

	/* An uncaught exception ends the script. Its handler has had it, and does not get the cancellation that ends the
	 * main coroutine. */
	zval handler;
	ZVAL_COPY(&handler, &EG(user_exception_handler));
	future_failure_report(exception, true);

	if (Z_TYPE(EG(user_exception_handler)) != IS_UNDEF && zend_is_identical(&handler, &EG(user_exception_handler))) {
		zend_stack_push(&EG(user_exception_handlers), &EG(user_exception_handler));
		ZVAL_UNDEF(&EG(user_exception_handler));
	}

	zval_ptr_dtor(&handler);
	ZEND_ASYNC_SHUTDOWN();
}

static void future_failure_coroutine_dispose(zend_coroutine_t *coroutine)
{
	future_failure_t *failure = coroutine->extended_data;

	if (failure != NULL) {
		coroutine->extended_data = future_failure_take(failure);
		efree(failure);
		async_exception_coroutine_dispose(coroutine);
	}
}

/* The depth of a failure that happens in this coroutine. */
static uint32_t future_failure_depth(void)
{
	const zend_coroutine_t *coroutine = ZEND_ASYNC_CURRENT_COROUTINE;

	return coroutine != NULL && coroutine->internal_entry == future_failure_coroutine_entry
					&& coroutine->extended_data != NULL
			? ((const future_failure_t *) coroutine->extended_data)->depth + 1
			: 0;
}

/* Not from here: any code may run now, and the garbage collector may have been started by another request. */
static void future_failure_spawn(const zend_future_t *future, future_failure_t failure)
{
	if (UNEXPECTED(false == async_can_report_exception())) {
		return;
	}

	if (failure.exception != NULL) {
		GC_ADDREF(failure.exception);
	} else {
		ZEND_ASYNC_EVENT_ADD_REF(&failure.future->event);
	}

	async_exception_stash_t stash;
	async_exception_stash(&stash);

	/* No coroutine starts any more. The output handlers may still run after the end of the coroutines. */
	zend_coroutine_t *coroutine = NULL;

	if (EXPECTED(false == future_failure_is_after_fatal_error() && false == ZEND_ASYNC_IS_OFF)) {
		coroutine = async_spawn_exception_coroutine(
				async_scope_weak_resolve(*future_scope(future)), ZEND_COROUTINE_NORMAL);
	}

	if (EXPECTED(coroutine != NULL)) {
		future_failure_t *data = emalloc(sizeof(future_failure_t));
		*data = failure;
		data->depth = future_failure_depth();

		coroutine->internal_entry = future_failure_coroutine_entry;
		coroutine->extended_data = data;
		coroutine->extended_dispose = future_failure_coroutine_dispose;
		/* An exit() that comes before it starts does not cancel it. */
		((async_coroutine_t *) coroutine)->runs_finally_handlers = true;
	} else {
		if (EG(exception) != NULL) {
			zend_clear_exception();
		}

		zend_object *exception = future_failure_take(&failure);

		if (exception != NULL) {
			async_report_unobserved_exception(exception, true);
		}
	}

	async_exception_unstash(&stash);
}

/** Throws an exception that nobody can take any more into the scope of the Future. */
static void future_failure_throw(const zend_future_t *future, zend_object *exception)
{
	future_failure_spawn(future, (future_failure_t) { .exception = exception });
}

/**
 * Keeps the exception from the garbage collector, which is about to destroy the Future, until it is thrown. Another
 * destructor may still take it. At the end of the request the list of unobserved exceptions does this.
 */
static void future_failure_save(zend_future_t *future)
{
	if (0 == (EG(flags) & EG_FLAGS_IN_SHUTDOWN)) {
		async_future_deliver_failure(future);
	}
}

void async_future_deliver_failure(zend_future_t *future)
{
	if (future_failure_is_untaken(future)) {
		future_failure_spawn(future, (future_failure_t) { .future = future });
	}
}

static bool zend_future_dispose(zend_async_event_t *event)
{
	zend_future_t *future = (zend_future_t *) event;

	const bool is_failure_untaken = future_failure_is_untaken(future);

	// Check for unused future (strict mode). An exception says more: there is one report.
	if (!is_failure_untaken && !ZEND_FUTURE_IS_IGNORED(future) && !ZEND_FUTURE_IS_USED(future)) {
		if (future->filename != NULL) {
			async_warning("Future was never used; "
						  "call await(), map(), catch(), finally() or ignore() to suppress this warning. "
						  "Created at %s:%d",
						  ZSTR_VAL(future->filename),
						  future->lineno);
		} else {
			async_warning("Future was never used; "
						  "call await(), map(), catch(), finally() or ignore() to suppress this warning");
		}
	}

	if (future->exception != NULL) {
		async_untrack_unobserved_exception(event);
	}

	if (is_failure_untaken) {
		future_failure_throw(future, future->exception);
	}

	async_scope_weak_release(*future_scope(future));

	zval_ptr_dtor(&future->result);

	if (future->exception != NULL) {
		OBJ_RELEASE(future->exception);
		future->exception = NULL;
	}

	if (future->filename != NULL) {
		zend_string_release(future->filename);
		future->filename = NULL;
	}

	if (future->completed_filename != NULL) {
		zend_string_release(future->completed_filename);
		future->completed_filename = NULL;
	}

	zend_async_callbacks_free(event);
	zend_async_callbacks_vector_free(&future->resolve_callbacks, event);

	efree(future);

	return true;
}

static zend_always_inline void init_zend_future(zend_async_event_t *event)
{
	zend_future_t *future = (zend_future_t *) event;

	event->start = zend_future_event_start;
	event->stop = zend_future_event_stop;
	event->add_callback = zend_future_add_callback;
	event->del_callback = zend_future_del_callback;
	event->replay = zend_future_replay;
	event->info = zend_future_info;
	event->dispose = zend_future_dispose;
	event->ref_count = 1;

	/* Set the resolve method for completing the future */
	future->resolve = zend_future_resolve;

	/* Initialize resolve_callbacks vector (for map/catch/finally chains) */
	future->resolve_callbacks.data = NULL;
	future->resolve_callbacks.length = 0;
	future->resolve_callbacks.capacity = 0;

	/* Initialize file/line tracking fields */
	future->filename = NULL;
	future->lineno = 0;
	future->completed_filename = NULL;
	future->completed_lineno = 0;
}

///////////////////////////////////////////////////////////
/// FutureState object lifecycle
///////////////////////////////////////////////////////////

/** The event of a FutureState, which another thread may complete. */
typedef struct
{
	zend_future_t future;
	/* Set while the trigger of a transferred FutureState can still fire, not a reference. */
	zend_future_shared_state_t *shared_state;
	/* See future_scope() */
	async_scope_weak_t *scope;
} future_state_event_t;

/* The trigger keeps the script alive only while somebody waits for the result of the other thread. */
static bool future_state_event_start(zend_async_event_t *event)
{
	const zend_future_shared_state_t *shared_state = ((future_state_event_t *) event)->shared_state;

	return shared_state == NULL || shared_state->trigger == NULL || shared_state->is_delivering
			|| shared_state->trigger->base.start(&shared_state->trigger->base);
}

/* Whether it is settled. Takes a result that another thread has left already: with nobody waiting, the event loop
 * may not run and deliver it. Waits while a coroutine loads the value, and throws when it is cancelled meanwhile; the
 * load goes on for the others. */
static bool future_state_event_is_settled(zend_async_event_t *event)
{
	if (ZEND_FUTURE_IS_COMPLETED((zend_future_t *) event)) {
		return true;
	}

	/* Only the event of a FutureState has the field. */
	if (event->start != future_state_event_start) {
		return false;
	}

	zend_future_shared_state_t *shared_state = ((future_state_event_t *) event)->shared_state;

	if (shared_state == NULL || shared_state->trigger == NULL
		|| 0 == zend_atomic_int_load(&shared_state->completed)) {
		return false;
	}

	/* The flag is set before the result is written, both under the mutex. */
	ASYNC_MUTEX_LOCK(shared_state->mutex);
	ASYNC_MUTEX_UNLOCK(shared_state->mutex);

	shared_state_deliver(shared_state);

	/* Whoever asks may drop the last reference while he waits. */
	ZEND_ASYNC_EVENT_ADD_REF(event);
	shared_state_await_load(shared_state);

	const bool is_settled = ZEND_FUTURE_IS_COMPLETED((zend_future_t *) event);
	ZEND_ASYNC_EVENT_RELEASE(event);

	return is_settled;
}

static bool future_state_event_stop(zend_async_event_t *event)
{
	const zend_future_shared_state_t *shared_state = ((future_state_event_t *) event)->shared_state;

	/* An await function may stop what it has not started. The callbacks of map() still wait for the trigger. */
	if (shared_state != NULL && shared_state->trigger != NULL && shared_state->trigger->base.loop_ref_count == 1
		&& ((zend_future_t *) event)->resolve_callbacks.length > 0) {
		return true;
	}

	return shared_state == NULL || shared_state->trigger == NULL
			|| shared_state->trigger->base.stop(&shared_state->trigger->base);
}

static zend_object *async_future_state_object_create(zend_class_entry *ce)
{
	async_future_state_t *state = zend_object_alloc(sizeof(async_future_state_t), ce);

	// Internal future object
	zend_future_t *future = ecalloc(1, sizeof(future_state_event_t));
	zend_async_event_t *event = &future->event;
	ZVAL_UNDEF(&future->result);

	/* Set event handlers */
	init_zend_future(event);
	event->start = future_state_event_start;
	event->stop = future_state_event_stop;
	future_scope_capture(event, offsetof(future_state_event_t, scope));

	/* Record where the Future was created */
	zend_apply_current_filename_and_line(&future->filename, &future->lineno);

	ZEND_ASYNC_EVENT_REF_SET(state, offsetof(async_future_state_t, std), event);
	ZEND_ASYNC_EVENT_SET_ZVAL_RESULT(state->event);
	state->shared_state = NULL;
	state->futures = 0;

	zend_object_std_init(&state->std, ce);
	object_properties_init(&state->std, ce);

	return &state->std;
}

static void async_future_state_object_free(zend_object *object)
{
	async_future_state_t *state = ASYNC_FUTURE_STATE_FROM_OBJ(object);

	if (state->shared_state != NULL) {
		/* Owner tears down the cross-thread trigger on its own thread. */
		if (ASYNC_FUTURE_STATE_IS_OWNER(state)) {
			zend_async_trigger_event_t *trigger_to_dispose = NULL;
			((future_state_event_t *) state->event)->shared_state = NULL;

			ASYNC_MUTEX_LOCK(state->shared_state->mutex);
			if (state->shared_state->trigger != NULL) {
				trigger_to_dispose = state->shared_state->trigger;
				state->shared_state->trigger = NULL;
				zend_atomic_int_store(&state->shared_state->completed, 1);
			}

			state->shared_state->target_future = NULL;
			ASYNC_MUTEX_UNLOCK(state->shared_state->mutex);

			if (trigger_to_dispose != NULL) {
				trigger_to_dispose->base.dispose(&trigger_to_dispose->base);
			}
		} else {
			async_future_shared_state_abandon(state->shared_state);
		}

		async_future_shared_state_delref(state->shared_state);
		state->shared_state = NULL;
	}

	zend_future_t *future = (zend_future_t *) state->event;
	state->event = NULL;

	if (future != NULL) {
		ZEND_ASYNC_EVENT_RELEASE(&future->event);
	}

	zend_object_std_dtor(&state->std);
}

/**
 * @brief Transfer handler for FutureState — transfers write ownership to another thread.
 *
 * ZEND_OBJECT_TRANSFER (source thread):
 *   Creates shared_state, binds trigger to original future, marks ownership transferred.
 *
 * ZEND_OBJECT_LOAD (destination thread):
 *   Creates new FutureState with shared_state — complete()/error() write through it.
 */
/* Direct offset — safe for pemalloc objects where handlers may be invalid */
#define FUTURE_STATE_FROM_OBJ(obj) \
	((async_future_state_t *)((char *)(obj) - offsetof(async_future_state_t, std)))

static zend_object *async_future_state_transfer_obj(
	zend_object *object, zend_async_thread_transfer_ctx_t *ctx,
	zend_object_transfer_kind_t kind, zend_object_transfer_default_fn default_fn)
{
	if (kind == ZEND_OBJECT_TRANSFER_RELEASE) {
		/* The reference of the shell in transit; LOAD has taken it when the shell arrived. */
		async_future_state_t *shell = FUTURE_STATE_FROM_OBJ(object);

		if (shell->shared_state != NULL) {
			async_future_shared_state_abandon(shell->shared_state);
			async_future_shared_state_delref(shell->shared_state);
			shell->shared_state = NULL;
		}

		return NULL;
	}

	if (kind == ZEND_OBJECT_TRANSFER) {
		/* Source thread: create shared_state, bind to original future */
		async_future_state_t *src = FUTURE_STATE_FROM_OBJ(object);

		if (src->shared_state != NULL) {
			zend_throw_exception(NULL,
				"FutureState cannot be transferred to multiple threads", 0);
			return NULL;
		}

		zend_future_shared_state_t *shared = async_future_shared_state_create();

		if (UNEXPECTED(false == async_future_shared_state_bind(shared, (zend_future_t *) src->event))) {
			async_future_shared_state_destroy(shared);
			return NULL;
		}

		((future_state_event_t *) src->event)->shared_state = shared;

		/* Those who wait already have started the event before there was a trigger. */
		const zend_future_t *future = (zend_future_t *) src->event;

		for (uint32_t i = future->event.callbacks.length + future->resolve_callbacks.length; i > 0; i--) {
			future_state_event_start(src->event);
		}

		/* Mark original future as used — it will be completed via trigger */
		ZEND_FUTURE_SET_USED((zend_future_t *) src->event);

		/* Source FutureState holds +1 ref (ownership transferred flag) */
		async_future_shared_state_addref(shared);
		src->shared_state = shared;

		/* Deep copy to persistent memory — carries pointer for LOAD phase.
		 * Persistent copy holds its own +1 ref while in transit (sitting in
		 * a channel between SEND and worker LOAD). Without this, main thread
		 * may drop its src Future after send (local variable goes out of
		 * scope) while the task is still queued, freeing shared_state and
		 * causing UAF when worker's LOAD does addref. LOAD transfers this
		 * ref to dst by setting persistent->shared_state = NULL. */
		async_future_shared_state_addref(shared);
		zend_object *dst = default_fn(object, ctx, sizeof(async_future_state_t));
		async_future_state_t *dst_state = FUTURE_STATE_FROM_OBJ(dst);
		dst_state->shared_state = shared;
		/* Destination invariant: event is NULL. See ASYNC_FUTURE_STATE_IS_OWNER. */
		dst_state->event = NULL;

		return dst;
	} else {
		/* Destination thread: create emalloc FutureState with shared_state.
		 * Takes the initial ref (ref=1) from create — no extra addref. */
		zend_object *dst = default_fn(object, ctx, 0);
		async_future_state_t *dst_state = FUTURE_STATE_FROM_OBJ(dst);

		async_future_state_t *src_state = FUTURE_STATE_FROM_OBJ(object);
		dst_state->shared_state = src_state->shared_state;
		/* Transfer ref from persistent copy to dst — no addref. Detach the
		 * persistent copy so its later release doesn't delref. */
		src_state->shared_state = NULL;

		/* default_fn called create_object which allocated a local future —
		 * release it so destination invariant (event == NULL) holds. */
		if (dst_state->event != NULL) {
			ZEND_FUTURE_SET_IGNORED((zend_future_t *) dst_state->event);
			ZEND_ASYNC_EVENT_RELEASE(dst_state->event);
			dst_state->event = NULL;
		}

		return dst;
	}
}

///////////////////////////////////////////////////////////
/// Future object lifecycle
///////////////////////////////////////////////////////////

static zend_object *async_future_object_create(zend_class_entry *ce)
{
	async_future_t *future = zend_object_alloc(sizeof(async_future_t), ce);

	ZEND_ASYNC_EVENT_REF_SET(future, offsetof(async_future_t, std), NULL);

	future->state = NULL;
	future->child_futures = NULL;
	ZVAL_UNDEF(&future->mapper);
	future->mapper_type = ASYNC_FUTURE_MAPPER_SUCCESS;

	zend_object_std_init(&future->std, ce);
	object_properties_init(&future->std, ce);

	return &future->std;
}

/**
 * Reports what the event refers to. The collector does not see the event itself, so exactly one object
 * may do this, and only while no reference to the event comes from elsewhere: anything else would let it
 * free a value that is still in use. For an event with a FutureState that object is the FutureState,
 * which every Future of it holds.
 *
 * @param object The object that reports
 */
static void future_event_add_gc(
		const zend_object *object, const zend_future_t *future, zend_get_gc_buffer *gc_buffer, const bool with_subscriptions)
{
	/* The destructor has seen to an untaken failure. One that came after it is not to be destroyed before it is thrown:
	 * the event throws it when it goes, or the end of the request does. */
	if (future->exception != NULL
		&& (0 == (OBJ_FLAGS(object) & IS_OBJ_DESTRUCTOR_CALLED) || false == future_failure_is_untaken(future)
			|| false == async_can_report_exception())) {
		zend_get_gc_buffer_add_obj(gc_buffer, future->exception);
	}

	if (Z_TYPE(future->result) != IS_UNDEF) {
		zend_get_gc_buffer_add_zval(gc_buffer, (zval *) &future->result);
	}

	if (false == with_subscriptions) {
		return;
	}

	for (uint32_t i = 0; i < future->resolve_callbacks.length; i++) {
		zend_async_event_callback_t *callback = future->resolve_callbacks.data[i];

		if (callback->callback == async_future_callback_handler) {
			zend_get_gc_buffer_add_obj(gc_buffer, &((async_future_callback_t *) callback)->future_obj->std);
		}
	}
}

/* Only the garbage collector and the end of the request destroy an object that still has references. */
static void async_future_state_object_dtor(zend_object *object)
{
	const async_future_state_t *state = ASYNC_FUTURE_STATE_FROM_OBJ(object);

	if (GC_REFCOUNT(object) > 1 && state->event != NULL
		&& ZEND_ASYNC_EVENT_REFCOUNT(state->event) == state->futures + 1) {
		future_failure_save((zend_future_t *) state->event);
	}
}

static void async_future_object_dtor(zend_object *object)
{
	const async_future_t *future = ASYNC_FUTURE_FROM_OBJ(object);

	if (GC_REFCOUNT(object) > 1 && future->state == NULL && future->event != NULL
		&& ZEND_ASYNC_EVENT_REFCOUNT(future->event) == 1) {
		future_failure_save((zend_future_t *) future->event);
	}
}

static HashTable *async_future_state_get_gc(zend_object *object, zval **table, int *n)
{
	const async_future_state_t *state = ASYNC_FUTURE_STATE_FROM_OBJ(object);
	zend_get_gc_buffer *gc_buffer = zend_get_gc_buffer_create();

	if (state->event != NULL && ZEND_ASYNC_EVENT_REFCOUNT(state->event) == state->futures + 1) {
		/* Another thread that holds the shared state may still complete it: the chain has to stay. */
		future_event_add_gc(object, (zend_future_t *) state->event, gc_buffer, state->shared_state == NULL);
	}

	zend_get_gc_buffer_use(gc_buffer, table, n);

	return NULL;
}

static HashTable *async_future_get_gc(zend_object *object, zval **table, int *n)
{
	async_future_t *future = ASYNC_FUTURE_FROM_OBJ(object);
	zend_get_gc_buffer *gc_buffer = zend_get_gc_buffer_create();

	if (future->state != NULL) {
		zend_get_gc_buffer_add_obj(gc_buffer, future->state);
	} else if (future->event != NULL && ZEND_ASYNC_EVENT_REFCOUNT(future->event) == 1) {
		/* The producer of a Future that is no child, a channel for one, may know its event without a
		 * reference: the subscriptions have to stay for the value to come. */
		future_event_add_gc(object, (zend_future_t *) future->event, gc_buffer, Z_TYPE(future->mapper) != IS_UNDEF);
	}

	if (Z_TYPE(future->mapper) != IS_UNDEF) {
		zend_get_gc_buffer_add_zval(gc_buffer, &future->mapper);
	}

	if (future->child_futures != NULL) {
		zend_get_gc_buffer_add_ht(gc_buffer, future->child_futures);
	}

	zend_get_gc_buffer_use(gc_buffer, table, n);

	return NULL;
}

static void async_future_object_free(zend_object *object)
{
	async_future_t *future = ASYNC_FUTURE_FROM_OBJ(object);

	if (future->child_futures != NULL) {
		zend_array_destroy(future->child_futures);
		future->child_futures = NULL;
	}

	zval_ptr_dtor(&future->mapper);

	zend_future_t *zend_future = (zend_future_t *) future->event;
	future->event = NULL;

	zend_object *state = future->state;
	future->state = NULL;

	if (state != NULL) {
		ASYNC_FUTURE_STATE_FROM_OBJ(state)->futures--;
	}

	if (zend_future != NULL) {
		ZEND_ASYNC_EVENT_RELEASE(&zend_future->event);
	}

	if (state != NULL) {
		OBJ_RELEASE(state);
	}

	zend_object_std_dtor(&future->std);
}

///////////////////////////////////////////////////////////
/// FutureState methods
///////////////////////////////////////////////////////////

#define THIS_FUTURE_STATE ((async_future_state_t *) ASYNC_FUTURE_STATE_FROM_OBJ(Z_OBJ_P(ZEND_THIS)))

FUTURE_STATE_METHOD(__construct)
{
	ZEND_PARSE_PARAMETERS_NONE();
}

FUTURE_STATE_METHOD(complete)
{
	zval *result;

	ZEND_PARSE_PARAMETERS_START(1, 1)
	Z_PARAM_ZVAL(result)
	ZEND_PARSE_PARAMETERS_END();

	const async_future_state_t *state = THIS_FUTURE_STATE;

	/* Ownership was transferred to another thread */
	if (state->shared_state != NULL && state->event != NULL) {
		async_throw_error("FutureState ownership was transferred to another thread");
		RETURN_THROWS();
	}

	/* Remote path: complete via shared state (cross-thread) */
	if (state->shared_state != NULL) {
		if (zend_atomic_int_load(&state->shared_state->completed)) {
			async_throw_error("FutureState is already completed");
			RETURN_THROWS();
		}
		async_future_shared_state_complete(state->shared_state, result);
		return;
	}

	/* Local path */
	if (state->event == NULL) {
		async_throw_error("FutureState is already destroyed");
		RETURN_THROWS();
	}

	zend_future_t *future = (zend_future_t *) state->event;

	if (ZEND_FUTURE_IS_COMPLETED(future)) {
		if (future->completed_filename != NULL) {
			async_throw_error("FutureState is already completed at %s:%d",
							  ZSTR_VAL(future->completed_filename),
							  future->completed_lineno);
		} else {
			async_throw_error("FutureState is already completed at Unknown:0");
		}

		RETURN_THROWS();
	}

	ZEND_FUTURE_COMPLETE(future, result);
}

FUTURE_STATE_METHOD(error)
{
	zval *throwable;

	ZEND_PARSE_PARAMETERS_START(1, 1)
	Z_PARAM_OBJECT_OF_CLASS(throwable, zend_ce_throwable)
	ZEND_PARSE_PARAMETERS_END();

	const async_future_state_t *state = THIS_FUTURE_STATE;

	/* Ownership was transferred to another thread */
	if (state->shared_state != NULL && state->event != NULL) {
		async_throw_error("FutureState ownership was transferred to another thread");
		RETURN_THROWS();
	}

	/* Remote path: reject via shared state (cross-thread) */
	if (state->shared_state != NULL) {
		if (zend_atomic_int_load(&state->shared_state->completed)) {
			async_throw_error("FutureState is already completed");
			RETURN_THROWS();
		}
		async_future_shared_state_reject(state->shared_state, Z_OBJ_P(throwable));
		return;
	}

	/* Local path */
	if (state->event == NULL) {
		async_throw_error("FutureState is already destroyed");
		RETURN_THROWS();
	}

	zend_future_t *future = (zend_future_t *) state->event;

	if (ZEND_FUTURE_IS_COMPLETED(future)) {
		if (future->completed_filename != NULL) {
			async_throw_error("FutureState is already completed at %s:%d",
							  ZSTR_VAL(future->completed_filename),
							  future->completed_lineno);
		} else {
			async_throw_error("FutureState is already completed at Unknown:0");
		}

		RETURN_THROWS();
	}

	ZEND_FUTURE_REJECT(future, Z_OBJ_P(throwable));
}

FUTURE_STATE_METHOD(isCompleted)
{
	ZEND_PARSE_PARAMETERS_NONE();

	const async_future_state_t *state = THIS_FUTURE_STATE;

	/* Remote path: check shared state atomic flag */
	if (state->shared_state != NULL && state->event == NULL) {
		RETURN_BOOL(zend_atomic_int_load(&state->shared_state->completed));
	}

	if (UNEXPECTED(state->event == NULL)) {
		RETURN_TRUE;
	}

	RETURN_BOOL(future_state_event_is_settled(state->event));
}

FUTURE_STATE_METHOD(ignore)
{
	ZEND_PARSE_PARAMETERS_NONE();

	const async_future_state_t *state = THIS_FUTURE_STATE;
	zend_future_t *future = (zend_future_t *) state->event;

	if (UNEXPECTED(future == NULL)) {
		async_throw_error("FutureState is already destroyed");
		RETURN_THROWS();
	}

	ZEND_FUTURE_SET_IGNORED(future);
}

FUTURE_STATE_METHOD(getAwaitingInfo)
{
	ZEND_PARSE_PARAMETERS_NONE();

	const async_future_state_t *state = THIS_FUTURE_STATE;
	zend_future_t *future = (zend_future_t *) state->event;

	if (UNEXPECTED(future == NULL)) {
		RETURN_EMPTY_ARRAY();
	}

	zend_string *state_info = future->event.info(&future->event);
	zval z_state_info;
	ZVAL_STR(&z_state_info, state_info);
	// new array zend array
	zend_array *info = zend_new_array(0);
	zend_hash_index_add_new(info, 0, &z_state_info);

	RETURN_ARR(info);
}

FUTURE_STATE_METHOD(getCreatedFileAndLine)
{
	ZEND_PARSE_PARAMETERS_NONE();

	const async_future_state_t *state = THIS_FUTURE_STATE;
	zend_future_t *future = (zend_future_t *) state->event;

	array_init(return_value);

	if (future != NULL && future->filename != NULL) {
		add_next_index_str(return_value, zend_string_copy(future->filename));
	} else {
		add_next_index_null(return_value);
	}

	add_next_index_long(return_value, future != NULL ? future->lineno : 0);
}

FUTURE_STATE_METHOD(getCreatedLocation)
{
	ZEND_PARSE_PARAMETERS_NONE();

	const async_future_state_t *state = THIS_FUTURE_STATE;
	zend_future_t *future = (zend_future_t *) state->event;

	if (future != NULL && future->filename != NULL) {
		RETURN_STR(zend_strpprintf(0, "%s:%d", ZSTR_VAL(future->filename), future->lineno));
	} else {
		RETURN_STRING("unknown");
	}
}

FUTURE_STATE_METHOD(getCompletedFileAndLine)
{
	ZEND_PARSE_PARAMETERS_NONE();

	const async_future_state_t *state = THIS_FUTURE_STATE;
	zend_future_t *future = (zend_future_t *) state->event;

	array_init(return_value);

	if (future != NULL && future->completed_filename != NULL) {
		add_next_index_str(return_value, zend_string_copy(future->completed_filename));
	} else {
		add_next_index_null(return_value);
	}

	add_next_index_long(return_value, future != NULL ? future->completed_lineno : 0);
}

FUTURE_STATE_METHOD(getCompletedLocation)
{
	ZEND_PARSE_PARAMETERS_NONE();

	const async_future_state_t *state = THIS_FUTURE_STATE;
	zend_future_t *future = (zend_future_t *) state->event;

	if (future != NULL && future->completed_filename != NULL) {
		RETURN_STR(zend_strpprintf(0, "%s:%d", ZSTR_VAL(future->completed_filename), future->completed_lineno));
	} else {
		RETURN_STRING("unknown");
	}
}

///////////////////////////////////////////////////////////
/// Future methods
///////////////////////////////////////////////////////////

#define THIS_FUTURE ((async_future_t *) ASYNC_FUTURE_FROM_OBJ(Z_OBJ_P(ZEND_THIS)))

FUTURE_METHOD(__construct)
{
	zval *state_obj;

	ZEND_PARSE_PARAMETERS_START(1, 1)
	Z_PARAM_OBJECT_OF_CLASS(state_obj, async_ce_future_state)
	ZEND_PARSE_PARAMETERS_END();

	async_future_t *future = THIS_FUTURE;
	async_future_state_t *state = ASYNC_FUTURE_STATE_FROM_OBJ(Z_OBJ_P(state_obj));

	if (UNEXPECTED(future->event != NULL)) {
		async_throw_error("Future is already constructed");
		RETURN_THROWS();
	}

	if (UNEXPECTED(state->event == NULL)) {
		async_throw_error("FutureState is already destroyed");
		RETURN_THROWS();
	}

	future->event = state->event;
	ZEND_ASYNC_EVENT_ADD_REF(state->event);
	future->state = &state->std;
	GC_ADDREF(future->state);
	state->futures++;

	ZEND_ASYNC_EVENT_REF_SET(future, offsetof(async_future_t, std), state->event);
}

FUTURE_METHOD(completed)
{
	zval *value = NULL;

	ZEND_PARSE_PARAMETERS_START(0, 1)
	Z_PARAM_OPTIONAL
	Z_PARAM_ZVAL(value)
	ZEND_PARSE_PARAMETERS_END();

	// Create FutureState
	async_future_state_t *state = async_future_state_create();

	if (state == NULL) {
		RETURN_THROWS();
	}

	zend_future_t *future = (zend_future_t *) state->event;

	// Complete it immediately
	if (value != NULL) {
		ZEND_FUTURE_COMPLETE(future, value);
	} else {
		zval null_val = {0};
		ZVAL_NULL(&null_val);
		ZEND_FUTURE_COMPLETE(future, &null_val);
	}

	object_init_ex(return_value, async_ce_future);

	zval args[1];
	ZVAL_OBJ(&args[0], &state->std);

	zend_call_method_with_1_params(Z_OBJ_P(return_value), async_ce_future, NULL, "__construct", NULL, &args[0]);

	OBJ_RELEASE(&state->std);
}

FUTURE_METHOD(failed)
{
	zval *throwable;

	ZEND_PARSE_PARAMETERS_START(1, 1)
	Z_PARAM_OBJECT_OF_CLASS(throwable, zend_ce_throwable)
	ZEND_PARSE_PARAMETERS_END();

	// Create FutureState
	async_future_state_t *state = async_future_state_create();

	if (state == NULL) {
		RETURN_THROWS();
	}

	zend_future_t *future = (zend_future_t *) state->event;

	// Reject it immediately
	ZEND_FUTURE_REJECT(future, Z_OBJ_P(throwable));

	object_init_ex(return_value, async_ce_future);

	zval args[1];
	ZVAL_OBJ(&args[0], &state->std);

	zend_call_method_with_1_params(Z_OBJ_P(return_value), async_ce_future, NULL, "__construct", NULL, &args[0]);

	OBJ_RELEASE(&state->std);
}

FUTURE_METHOD(isCompleted)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_future_t *future = THIS_FUTURE;

	if (future->event == NULL) {
		RETURN_FALSE;
	}

	RETURN_BOOL(future_state_event_is_settled(future->event));
}

FUTURE_METHOD(isCancelled)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_future_t *future = THIS_FUTURE;

	if (future->event == NULL) {
		RETURN_FALSE;
	}

	zend_future_t *state = (zend_future_t *) future->event;

	RETURN_BOOL(future_state_event_is_settled(&state->event) && state->exception != NULL &&
				instanceof_function(state->exception->ce, async_ce_cancellation_exception));
}

FUTURE_METHOD(cancel)
{
	zend_object *cancellation = NULL;

	ZEND_PARSE_PARAMETERS_START(0, 1)
	Z_PARAM_OPTIONAL
	Z_PARAM_OBJ_OF_CLASS_OR_NULL(cancellation, async_ce_cancellation_exception)
	ZEND_PARSE_PARAMETERS_END();

	async_future_t *future = THIS_FUTURE;

	if (future->event == NULL) {
		async_throw_error("Future has no state");
		RETURN_THROWS();
	}

	zend_future_t *state = (zend_future_t *) future->event;

	if (ZEND_FUTURE_IS_COMPLETED(state)) {
		return;
	}

	if (cancellation == NULL) {
		cancellation = async_new_exception(async_ce_cancellation_exception, "Future has been cancelled");
	} else {
		GC_ADDREF(cancellation);
	}

	ZEND_FUTURE_REJECT(state, cancellation);
	OBJ_RELEASE(cancellation);
}

FUTURE_METHOD(ignore)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_future_t *future = THIS_FUTURE;

	if (future->event != NULL) {
		zend_future_t *state = (zend_future_t *) future->event;
		ZEND_FUTURE_SET_IGNORED(state);
	}

	RETURN_ZVAL(ZEND_THIS, 1, 0);
}

FUTURE_METHOD(await)
{
	zend_object *cancellation = NULL;

	ZEND_PARSE_PARAMETERS_START(0, 1)
	Z_PARAM_OPTIONAL
	Z_PARAM_OBJ_OF_CLASS_OR_NULL(cancellation, async_ce_completable)
	ZEND_PARSE_PARAMETERS_END();
	cancellation = async_armed_cancel_token(cancellation);

	SCHEDULER_LAUNCH;

	zend_coroutine_t *coroutine = ZEND_ASYNC_CURRENT_COROUTINE;

	if (UNEXPECTED(coroutine == NULL)) {
		RETURN_NULL();
	}

	const async_future_t *future = THIS_FUTURE;

	if (future->event == NULL) {
		async_throw_error("Future has no state");
		RETURN_THROWS();
	}

	zend_future_t *state = (zend_future_t *) future->event;
	ZEND_FUTURE_SET_USED(state);

	zend_async_event_t *event = future->event;

	if (ZEND_ASYNC_EVENT_IS_CLOSED(event)) {
		zend_object *exception = NULL;

		if (ZEND_ASYNC_EVENT_EXTRACT_RESULT_OR_ERROR(event, return_value, &exception)) {
			if (exception != NULL) {
				ZEND_FUTURE_SET_EXCEPTION_CAUGHT(state);
				async_rethrow_exception(exception);
				RETURN_THROWS();
			}
			return;
		}

		RETURN_NULL();
	}

	zend_async_event_t *cancellation_event = cancellation != NULL ? ZEND_ASYNC_OBJECT_TO_EVENT(cancellation) : NULL;

	if (cancellation != NULL && UNEXPECTED(async_resolve_cancel_token(cancellation))) {
		RETURN_THROWS();
	}

	ZEND_ASYNC_WAKER_NEW(coroutine);

	if (UNEXPECTED(EG(exception) != NULL)) {
		RETURN_THROWS();
	}

	zend_async_resume_when(coroutine, event, false, zend_async_waker_callback_resolve, NULL);

	if (UNEXPECTED(EG(exception) != NULL)) {
		RETURN_THROWS();
	}

	if (cancellation_event != NULL) {
		zend_async_resume_when(coroutine, cancellation_event, false, zend_async_waker_callback_cancel, NULL);

		if (UNEXPECTED(EG(exception) != NULL)) {
			RETURN_THROWS();
		}
	}

	ZEND_ASYNC_SUSPEND();

	if (UNEXPECTED(EG(exception) != NULL)) {
		ZEND_ASYNC_WAKER_DESTROY(coroutine);
		RETURN_THROWS();
	}

	ZEND_ASSERT(coroutine->waker != NULL && "coroutine->waker must not be NULL");

	if (Z_TYPE(coroutine->waker->result) == IS_UNDEF) {
		ZVAL_NULL(return_value);
	} else {
		ZVAL_COPY(return_value, &coroutine->waker->result);
	}

	ZEND_ASYNC_WAKER_DESTROY(coroutine);
}

///////////////////////////////////////////////////////////
/// Mapper implementation
///////////////////////////////////////////////////////////

/**
 * Common function to process a single mapper.
 * Calls the mapper callback and completes the child future with the result.
 *
 * A failure settles the child and goes nowhere else: it is thrown into the scope of the child when the child is
 * released and nobody has taken it. After an exit() the child stays unsettled and EG(exception) stays set.
 *
 * @param parent_future The parent future that has completed
 * @param child_future_obj The child future object to be completed
 * @param async_iter The iterator that runs the callbacks, NULL for a callback in a coroutine of its own
 */
static void
process_future_mapper(zend_future_t *parent_future, async_future_t *child_future_obj, const async_iterator_t *async_iter)
{
	zend_future_t *child_future = (zend_future_t *) child_future_obj->event;

	if (UNEXPECTED(child_future == NULL || ZEND_FUTURE_IS_COMPLETED(child_future))) {
		return;
	}

	zend_object *fallback_exception = NULL;
	zval args[1];
	ZVAL_NULL(&args[0]);
	bool should_call = true;

	if (EXPECTED(parent_future->exception == NULL)) {
		if (!Z_ISUNDEF(parent_future->result)) {
			ZVAL_COPY(&args[0], &parent_future->result);
		}
	} else {
		fallback_exception = parent_future->exception;
		GC_ADDREF(fallback_exception);
	}

	switch (child_future_obj->mapper_type) {
		case ASYNC_FUTURE_MAPPER_SUCCESS:
			if (UNEXPECTED(parent_future->exception != NULL)) {
				// Called only on success, when there are no exceptions.
				should_call = false;
			}
			break;

		case ASYNC_FUTURE_MAPPER_CATCH:
			if (fallback_exception != NULL) {
				// fallback_exception is passed as a function parameter.
				ZVAL_OBJ(&args[0], fallback_exception);
				fallback_exception = NULL;
				// Mark that exception was caught by catch handler
				ZEND_FUTURE_SET_EXCEPTION_CAUGHT(parent_future);
				ZEND_ASYNC_EVENT_SET_EXCEPTION_HANDLED(&parent_future->event);
			} else {
				// Not called in case of success.
				should_call = false;
			}
			break;

		case ASYNC_FUTURE_MAPPER_FINALLY:
			// Always call
			if (fallback_exception != NULL) {
				// fallback_exception is passed as a function parameter.
				ZVAL_OBJ(&args[0], fallback_exception);
				GC_ADDREF(fallback_exception);
				// The finally method, unlike catch, does not swallow the exception,
				// and it continues further down the chain.
				// So fallback_exception != NULL
			}

			break;
	}

	zval retval;
	ZVAL_UNDEF(&retval);

	if (should_call) {
		call_user_function(NULL, NULL, &child_future_obj->mapper, &retval, 1, args);
	}

	zval_ptr_dtor(&args[0]);

	// For finally, the result of the parent future is passed to the child unchanged.
	if (child_future_obj->mapper_type == ASYNC_FUTURE_MAPPER_FINALLY) {
		zval_ptr_dtor(&retval);
		ZVAL_UNDEF(&retval);

		if (!Z_ISUNDEF(parent_future->result)) {
			ZVAL_COPY(&retval, &parent_future->result);
		}
	}

	if (UNEXPECTED(EG(exception) != NULL)) {

		if (UNEXPECTED(zend_is_unwind_exit(EG(exception)) || zend_is_graceful_exit(EG(exception)))) {
			zval_ptr_dtor(&retval);

			if (fallback_exception != NULL) {
				OBJ_RELEASE(fallback_exception);
			}

			return;
		}

		if (fallback_exception) {
			zend_exception_set_previous(EG(exception), fallback_exception);
		}

		fallback_exception = EG(exception);
		GC_ADDREF(fallback_exception);
		zend_clear_exception();
	}

	/* While the callback waited, another coroutine may have found the queue empty and ended the iterator. And a
	 * cancelled coroutine calls no more callbacks: those behind this one get an iterator of their own. */
	future_iterator_t *iterator = async_iter != NULL && async_iter->state != ASYNC_ITERATOR_FINISHED
					&& false == async_coroutine_is_told_to_end(ZEND_ASYNC_CURRENT_COROUTINE)
			? async_iter->extended_data
			: NULL;

	if (UNEXPECTED(ZEND_FUTURE_IS_COMPLETED(child_future))) {
		/* Cancelled while its callback ran: a new failure has nowhere to go, the one of the source stays there. */
		if (fallback_exception != NULL && fallback_exception != parent_future->exception
			&& false == ZEND_FUTURE_IS_IGNORED(child_future)
			&& false == instanceof_function(fallback_exception->ce, async_ce_cancellation_exception)) {
			future_failure_throw(child_future, fallback_exception);
		}

		if (fallback_exception != NULL) {
			OBJ_RELEASE(fallback_exception);
		}

		zval_ptr_dtor(&retval);
		return;
	}

	if (fallback_exception != NULL) {
		/* Passed on unchanged from a source whose failure nobody has to care for. */
		if (fallback_exception == parent_future->exception && ZEND_FUTURE_IS_IGNORED(parent_future)) {
			ZEND_FUTURE_SET_IGNORED(child_future);
		}

		/* The child carries the error of its source from here on, and reports it if nobody takes it. */
		if (parent_future->exception != NULL && false == ZEND_FUTURE_IS_IGNORED(child_future)) {
			ZEND_FUTURE_SET_EXCEPTION_CAUGHT(parent_future);
		}

		ZEND_FUTURE_REJECT_WITH_ITERATOR(child_future, fallback_exception, iterator);
		OBJ_RELEASE(fallback_exception);
	} else {

		if (Z_TYPE(retval) == IS_UNDEF) {
			// Callback was not called - pass through parent result
			if (!Z_ISUNDEF(parent_future->result)) {
				ZVAL_COPY(&retval, &parent_future->result);
			} else {
				ZVAL_NULL(&retval);
			}
		}

		ZEND_FUTURE_COMPLETE_WITH_ITERATOR(child_future, &retval, iterator);
	}

	zval_ptr_dtor(&retval);

	// Propagate flags from child to parent
	if (ZEND_FUTURE_IS_EXCEPTION_CAUGHT(child_future)) {
		ZEND_FUTURE_SET_EXCEPTION_CAUGHT(parent_future);
	}
}

/**
 * Iterator handler that processes child futures when parent resolves.
 * Called once for each child future (from map/catch/finally).
 */
static zend_result future_mappers_handler(async_iterator_t *async_iter, zval *current, zval *key)
{
	future_iterator_t *iterator = (future_iterator_t *) async_iter->extended_data;

	if (UNEXPECTED(iterator == NULL || iterator->current_parent == NULL)) {
		return FAILURE;
	}

	/* No callback starts in a cancelled coroutine: future_async_iterator_dtor() settles what is left. */
	if (UNEXPECTED(async_coroutine_is_told_to_end(ZEND_ASYNC_CURRENT_COROUTINE))) {
		return FAILURE;
	}

	async_future_t *child_future_obj = ASYNC_FUTURE_FROM_OBJ(Z_OBJ_P(current));

	// Get parent future from the iterator's current_parent
	zend_future_t *parent_future = (zend_future_t *) iterator->current_parent->event;

	/* The source may live on for long: the child goes when the script drops it, and reports its failure then. */
	zend_hash_index_del(iterator->current_parent->child_futures, iterator->served_pos);
	zval_ptr_dtor(&iterator->current_child);
	ZVAL_UNDEF(&iterator->current_child);

	process_future_mapper(parent_future, child_future_obj, async_iter);

	if (UNEXPECTED(EG(exception) != NULL)) {
		return SUCCESS;
	}

	ZVAL_UNDEF(current);
	OBJ_RELEASE(&child_future_obj->std);

	/* Thrown by a destructor, it is nobody's Future: the scope reports it, and the other callbacks still run. */
	if (UNEXPECTED(EG(exception) != NULL)) {
		if (zend_is_unwind_exit(EG(exception)) || zend_is_graceful_exit(EG(exception))) {
			return SUCCESS;
		}

		zend_object *exception = async_extract_exception();
		async_spawn_and_throw(exception, NULL, 0);
		OBJ_RELEASE(exception);
	}

	return SUCCESS;
}

///////////////////////////////////////////////////////////
/// Future callback implementation
///////////////////////////////////////////////////////////

bool async_future_children_are_over(const zend_future_t *future)
{
	for (uint32_t i = 0; i < future->resolve_callbacks.length; i++) {
		const zend_async_event_callback_t *callback = future->resolve_callbacks.data[i];

		if (callback->callback != async_future_callback_handler) {
			return false;
		}

		const HashTable *children = ((const async_future_callback_t *) callback)->future_obj->child_futures;
		zval *child;

		if (children == NULL) {
			continue;
		}

		ZEND_HASH_FOREACH_VAL(children, child)
		{
			const zend_future_t *child_future = (zend_future_t *) ASYNC_FUTURE_FROM_OBJ(Z_OBJ_P(child))->event;

			if (child_future != NULL && false == ZEND_FUTURE_IS_COMPLETED(child_future)) {
				return false;
			}
		}
		ZEND_HASH_FOREACH_END();
	}

	return future->resolve_callbacks.length > 0;
}

bool async_future_is_abandoned(const zend_future_t *future)
{
	if (future->event.callbacks.length > 0) {
		return false;
	}

	if (future->resolve_callbacks.length == 0) {
		return ZEND_FUTURE_IS_EXCEPTION_CAUGHT(future);
	}

	for (uint32_t i = 0; i < future->resolve_callbacks.length; i++) {
		const zend_async_event_callback_t *callback = future->resolve_callbacks.data[i];

		if (callback->callback != async_future_callback_handler) {
			return false;
		}

		const HashTable *children = ((const async_future_callback_t *) callback)->future_obj->child_futures;
		zval *child;

		if (children == NULL) {
			continue;
		}

		ZEND_HASH_FOREACH_VAL(children, child)
		{
			const async_future_t *child_future = ASYNC_FUTURE_FROM_OBJ(Z_OBJ_P(child));

			/* A cancelled child takes nothing from its source. */
			if (child_future->event != NULL && ZEND_FUTURE_IS_COMPLETED((zend_future_t *) child_future->event)) {
				continue;
			}

			if (child_future->event == NULL || false == async_future_is_abandoned((zend_future_t *) child_future->event)) {
				return false;
			}
		}
		ZEND_HASH_FOREACH_END();
	}

	return true;
}

/**
 * Callback handler invoked when parent future completes.
 *
 * If result (iterator) is not NULL, we add this future to the existing
 * iterator's queue. Otherwise, we create a new future_iterator_t and
 * start processing.
 */
static void async_future_callback_handler(zend_async_event_t *event,
										  zend_async_event_callback_t *callback,
										  void *result,
										  zend_object *exception)
{
	async_future_callback_t *future_callback = (async_future_callback_t *) callback;
	async_future_t *future_obj = future_callback->future_obj;

	if (future_obj->child_futures == NULL || zend_hash_num_elements(future_obj->child_futures) == 0) {
		return;
	}

	const future_iterator_t *existing_iterator = (future_iterator_t *) result;

	if (existing_iterator != NULL) {
		// Iterator already exists - add this future to its queue
		zval self;
		ZVAL_OBJ(&self, &future_obj->std);
		Z_ADDREF(self);
		zend_hash_next_index_insert(existing_iterator->future_queue, &self);
		return;
	}

	// First level - create new future_iterator_t
	future_iterator_t *new_iterator = future_iterator_create(future_obj);

	if (UNEXPECTED(new_iterator == NULL)) {
		return;
	}

	// Create async_iterator with our zend_object_iterator
	// Use the scope captured at map()/catch()/finally() time, not the current scope.
	// This is critical for remote futures: the trigger callback fires in the
	// scheduler context, but the mapper coroutine must run in the subscriber's scope.
	async_iterator_t *async_iter = async_iterator_new(NULL,
													  &new_iterator->it,
													  NULL,
													  future_mappers_handler,
													  async_scope_weak_resolve(future_callback->scope),
													  0,                     /* concurrency: default */
													  ZEND_COROUTINE_NORMAL, /* priority: default */
													  0                      /* iterator size: default */
	);

	if (UNEXPECTED(async_iter == NULL)) {
		zend_iterator_dtor(&new_iterator->it);
		return;
	}

	// Store iterator in extended_data so handler can access it
	async_iter->extended_data = new_iterator;
	async_iter->extended_dtor = future_async_iterator_dtor;
	/* In the last coroutine and not when the scheduler drops the iterator: destructors of what the chain held may wait. */
	async_iter->last_coroutine_dtor = future_async_iterator_dtor;

	/* The source may settle while an exception unwinds the stack. It is not a refusal to spawn. */
	async_exception_stash_t stash;
	async_exception_stash(&stash);
	async_iterator_run_in_coroutine(async_iter, 0, true);

	if (UNEXPECTED(EG(exception) != NULL)) {
		zend_object *refusal = async_extract_exception();
		future_iterator_reject_left(new_iterator, refusal);
		OBJ_RELEASE(refusal);
		async_iter->microtask.dtor(&async_iter->microtask);
	}

	async_exception_unstash(&stash);
}

/**
 * Cleanup callback when it's removed from event.
 */
static void async_future_callback_dispose(zend_async_event_callback_t *callback, zend_async_event_t *event)
{
	async_future_callback_t *future_callback = (async_future_callback_t *) callback;

	if (future_callback->future_obj != NULL) {
		// Release the strong ref taken in async_future_create_mapper().
		OBJ_RELEASE(&future_callback->future_obj->std);
		future_callback->future_obj = NULL;
	}

	async_scope_weak_release(future_callback->scope);
	efree(future_callback);
}

///////////////////////////////////////////////////////////
/// Single mapper coroutine (for already completed futures)
///////////////////////////////////////////////////////////

/**
 * Dispose function for mapper context.
 */
static void future_mapper_context_dispose(zend_coroutine_t *coroutine)
{
	if (coroutine->extended_data == NULL) {
		return;
	}

	future_mapper_context_t *context = coroutine->extended_data;
	coroutine->extended_data = NULL;

	if (context->child_future_obj != NULL) {
		future_child_reject_left(context->parent_future, context->child_future_obj, NULL, NULL);
		OBJ_RELEASE(&context->child_future_obj->std);
		context->child_future_obj = NULL;
	}

	if (context->parent_future != NULL) {
		ZEND_ASYNC_EVENT_RELEASE(&context->parent_future->event);
		context->parent_future = NULL;
	}

	efree(context);
}

/**
 * Coroutine entry point for processing a single mapper.
 * This runs when source future is already completed.
 */
static void future_mapper_coroutine_entry(void)
{
	if (UNEXPECTED(ZEND_ASYNC_CURRENT_COROUTINE == NULL || ZEND_ASYNC_CURRENT_COROUTINE->extended_data == NULL)) {
		async_throw_error("Invalid coroutine context for future mapper");
		return;
	}

	future_mapper_context_t *context = ZEND_ASYNC_CURRENT_COROUTINE->extended_data;
	process_future_mapper(context->parent_future, context->child_future_obj, NULL);
	future_mapper_context_dispose(ZEND_ASYNC_CURRENT_COROUTINE);
}

static void async_future_create_mapper(INTERNAL_FUNCTION_PARAMETERS, async_future_mapper_type_t mapper_type)
{
	zval *callable;

	ZEND_PARSE_PARAMETERS_START(1, 1)
	Z_PARAM_ZVAL(callable)
	ZEND_PARSE_PARAMETERS_END();

	if (UNEXPECTED(!zend_is_callable(callable, 0, NULL))) {
		zend_argument_type_error(1, "must be of type callable, %s given", zend_zval_type_name(callable));
		RETURN_THROWS();
	}

	async_future_t *source = (async_future_t *) THIS_FUTURE;

	if (UNEXPECTED(source->event == NULL)) {
		async_throw_error("Future has no state");
		RETURN_THROWS();
	}

	async_future_t *target_future_obj = async_future_obj_create();
	if (UNEXPECTED(target_future_obj == NULL)) {
		RETURN_THROWS();
	}

	ZVAL_COPY(&target_future_obj->mapper, callable);
	target_future_obj->mapper_type = mapper_type;

	// If source future is already completed, process mapper immediately in a new coroutine
	zend_future_t *source_future = (zend_future_t *) source->event;

	// Mark source future as used (someone subscribed via map/catch/finally)
	ZEND_FUTURE_SET_USED(source_future);
	if (ZEND_FUTURE_IS_COMPLETED(source_future)) {

		// Spawn coroutine to process the mapper
		zend_coroutine_t *coroutine = ZEND_ASYNC_SPAWN();
		if (UNEXPECTED(coroutine == NULL)) {
			OBJ_RELEASE(&target_future_obj->std);
			RETURN_THROWS();
		}

		// Create context for the mapper coroutine
		future_mapper_context_t *context = emalloc(sizeof(future_mapper_context_t));
		context->child_future_obj = target_future_obj;
		context->parent_future = source_future;

		// Add refs so they don't get freed while coroutine is running
		ZEND_ASYNC_EVENT_ADD_REF(&source_future->event);

		coroutine->extended_data = context;
		coroutine->internal_entry = future_mapper_coroutine_entry;
		coroutine->extended_dispose = future_mapper_context_dispose;

		// Return the child future immediately
		ZVAL_OBJ(return_value, &target_future_obj->std);
		GC_ADDREF(&target_future_obj->std);
		return;
	}

	if (source->child_futures == NULL) {
		source->child_futures = zend_new_array(0);
		if (UNEXPECTED(source->child_futures == NULL)) {
			OBJ_RELEASE(&target_future_obj->std);
			async_throw_error("Failed to create child futures array");
			RETURN_THROWS();
		}

		async_future_callback_t *callback = ecalloc(1, sizeof(async_future_callback_t));
		callback->base.ref_count = 1;
		callback->base.callback = async_future_callback_handler;
		callback->base.dispose = async_future_callback_dispose;
		callback->future_obj = source;
		// The scope may be over by the time the source settles: at the end of the script, for one.
		callback->scope = ZEND_ASYNC_CURRENT_SCOPE != NULL ? async_scope_weak_get(ZEND_ASYNC_CURRENT_SCOPE) : NULL;
		// Strong ref: the child futures live in source->child_futures, so source must outlive the
		// subscription. Without it a temporary source (e.g. (new Future($s))->map(...)) is freed
		// right after the call, its child table is destroyed, and the chain is silently lost.
		// Released in async_future_callback_dispose().
		GC_ADDREF(&source->std);

		// Add to resolve_callbacks (not regular callbacks) for chain processing
		if (UNEXPECTED(!zend_async_callbacks_vector_push(&source_future->resolve_callbacks, &callback->base))) {
			ZEND_ASYNC_EVENT_CALLBACK_RELEASE(&callback->base);
			OBJ_RELEASE(&target_future_obj->std);
			async_throw_error("Failed to subscribe to source future");
			RETURN_THROWS();
		}
	}

	zval child_zval;
	ZVAL_OBJ(&child_zval, &target_future_obj->std);

	if (UNEXPECTED(zend_hash_next_index_insert(source->child_futures, &child_zval) == NULL)) {
		OBJ_RELEASE(&target_future_obj->std);
		async_throw_error("Failed to add child future to array");
		RETURN_THROWS();
	}

	// Tells the producer that somebody waits, as the waker of an awaiting coroutine does.
	source_future->event.start(&source_future->event);

	ZVAL_OBJ(return_value, &target_future_obj->std);
	GC_ADDREF(&target_future_obj->std);
}

///////////////////////////////////////////////////////////
/// Future transformation methods
///////////////////////////////////////////////////////////

FUTURE_METHOD(map)
{
	async_future_create_mapper(INTERNAL_FUNCTION_PARAM_PASSTHRU, ASYNC_FUTURE_MAPPER_SUCCESS);
}

FUTURE_METHOD(catch)
{
	async_future_create_mapper(INTERNAL_FUNCTION_PARAM_PASSTHRU, ASYNC_FUTURE_MAPPER_CATCH);
}

FUTURE_METHOD(finally)
{
	async_future_create_mapper(INTERNAL_FUNCTION_PARAM_PASSTHRU, ASYNC_FUTURE_MAPPER_FINALLY);
}

FUTURE_METHOD(getAwaitingInfo)
{
	ZEND_PARSE_PARAMETERS_NONE();

	const async_future_t *future = THIS_FUTURE;

	if (future->event == NULL) {
		RETURN_EMPTY_ARRAY();
	}

	zend_future_t *state = (zend_future_t *) future->event;
	zend_string *state_info = state->event.info(&state->event);
	zval z_state_info;
	ZVAL_STR(&z_state_info, state_info);

	zend_array *info = zend_new_array(0);
	zend_hash_index_add_new(info, 0, &z_state_info);

	RETURN_ARR(info);
}

FUTURE_METHOD(getCreatedFileAndLine)
{
	ZEND_PARSE_PARAMETERS_NONE();

	const async_future_t *future_obj = THIS_FUTURE;
	zend_future_t *future = (zend_future_t *) future_obj->event;

	array_init(return_value);

	if (future != NULL && future->filename != NULL) {
		add_next_index_str(return_value, zend_string_copy(future->filename));
	} else {
		add_next_index_null(return_value);
	}

	add_next_index_long(return_value, future != NULL ? future->lineno : 0);
}

FUTURE_METHOD(getCreatedLocation)
{
	ZEND_PARSE_PARAMETERS_NONE();

	const async_future_t *future_obj = THIS_FUTURE;
	zend_future_t *future = (zend_future_t *) future_obj->event;

	if (future != NULL && future->filename != NULL) {
		RETURN_STR(zend_strpprintf(0, "%s:%d", ZSTR_VAL(future->filename), future->lineno));
	} else {
		RETURN_STRING("unknown");
	}
}

FUTURE_METHOD(getCompletedFileAndLine)
{
	ZEND_PARSE_PARAMETERS_NONE();

	const async_future_t *future_obj = THIS_FUTURE;
	zend_future_t *future = (zend_future_t *) future_obj->event;

	array_init(return_value);

	if (future != NULL && future->completed_filename != NULL) {
		add_next_index_str(return_value, zend_string_copy(future->completed_filename));
	} else {
		add_next_index_null(return_value);
	}

	add_next_index_long(return_value, future != NULL ? future->completed_lineno : 0);
}

FUTURE_METHOD(getCompletedLocation)
{
	ZEND_PARSE_PARAMETERS_NONE();

	const async_future_t *future_obj = THIS_FUTURE;
	zend_future_t *future = (zend_future_t *) future_obj->event;

	if (future != NULL && future->completed_filename != NULL) {
		RETURN_STR(zend_strpprintf(0, "%s:%d", ZSTR_VAL(future->completed_filename), future->completed_lineno));
	} else {
		RETURN_STRING("unknown");
	}
}

///////////////////////////////////////////////////////////
/// Helper functions
///////////////////////////////////////////////////////////

async_future_state_t *async_future_state_create(void)
{
	zend_object *obj = async_future_state_object_create(async_ce_future_state);
	return ASYNC_FUTURE_STATE_FROM_OBJ(obj);
}

/**
 * Create a Future object directly without FutureState wrapper.
 * More memory efficient for internal use (map/catch/finally).
 */
async_future_t *async_future_obj_create(void)
{
	zend_future_t *future = async_new_future(false, 0);
	zend_object *obj = async_new_future_obj(future);
	return ASYNC_FUTURE_FROM_OBJ(obj);
}

///////////////////////////////////////////////////////////
/// API function implementations
///////////////////////////////////////////////////////////

/**
 * Create a new zend_future_t event.
 * This is the low-level API for creating futures without a PHP object wrapper.
 * Used by ZEND_ASYNC_NEW_FUTURE macro.
 */
zend_future_t *async_new_future(bool thread_safe, size_t extra_size)
{
	const size_t scope_offset = ZEND_MM_ALIGNED_SIZE(sizeof(zend_future_t) + extra_size);
	zend_future_t *future = ecalloc(1, scope_offset + sizeof(async_scope_weak_t *));
	zend_async_event_t *event = &future->event;

	ZVAL_UNDEF(&future->result);

	init_zend_future(event);
	future_scope_capture(event, scope_offset);

	/* Record where the Future was created */
	zend_apply_current_filename_and_line(&future->filename, &future->lineno);

	ZEND_ASYNC_EVENT_SET_ZVAL_RESULT(event);

	return future;
}

/**
 * Create a PHP Future object wrapping an existing zend_future_t.
 * Used by ZEND_ASYNC_NEW_FUTURE_OBJ macro.
 */
zend_object *async_new_future_obj(zend_future_t *future)
{
	if (future == NULL) {
		return NULL;
	}

	async_future_t *future_obj = (async_future_t *) zend_object_alloc(sizeof(async_future_t), async_ce_future);

	ZEND_ASYNC_EVENT_REF_SET(future_obj, offsetof(async_future_t, std), &future->event);

	future_obj->state = NULL;
	future_obj->child_futures = NULL;
	ZVAL_UNDEF(&future_obj->mapper);
	future_obj->mapper_type = ASYNC_FUTURE_MAPPER_SUCCESS;

	zend_object_std_init(&future_obj->std, async_ce_future);
	object_properties_init(&future_obj->std, async_ce_future);

	return &future_obj->std;
}

///////////////////////////////////////////////////////////
/// Shared future state — cross-thread future bridge
///////////////////////////////////////////////////////////

/**
 * @brief Extended callback that carries a pointer to the shared state.
 *
 * Used for both the trigger callback (destination thread) and the source
 * callback (source thread). The @c base field must be first so the struct
 * can be cast from @c zend_async_event_callback_t*.
 */
typedef struct {
	zend_async_event_callback_t base;
	zend_future_shared_state_t *state;
} shared_state_cb_t;

/** @see async_future_shared_state_delref — called when ref_count reaches 0. */
void async_future_shared_state_destroy(zend_future_shared_state_t *state)
{
	if (!Z_ISUNDEF(state->transferred_result)) {
		async_thread_release_transferred_zval(&state->transferred_result);
	}

	if (!Z_ISUNDEF(state->transferred_exception)) {
		async_thread_release_transferred_zval(&state->transferred_exception);
	}

	if (state->trigger != NULL) {
		state->trigger->base.dispose(&state->trigger->base);
		state->trigger = NULL;
	}

	/* Borrowed, so it is not disposed here. A state reaching destruction with
	 * one still bound means a producer left without unbinding. */
	ZEND_ASSERT(state->cancel_trigger == NULL);

	ASYNC_MUTEX_DESTROY(state->mutex);
	pefree(state, 1);
}

/**
 * @brief Trigger callback — runs in the destination thread when the source
 *        thread completes the shared state.
 *
 * Loads the transferred result or exception from persistent memory into
 * the destination thread's emalloc heap, then resolves the target future.
 */
static void shared_state_trigger_cb(zend_async_event_t *event,
	zend_async_event_callback_t *callback, void *result, zend_object *error)
{
	shared_state_deliver(((const shared_state_cb_t *) callback)->state);
}

/* What the other thread has left in the shared state, on its way to the target future. */
typedef struct
{
	/* References to both */
	zend_future_shared_state_t *state;
	zend_future_t *future;
} shared_state_delivery_t;

static void shared_state_settle(void *target)
{
	const shared_state_delivery_t *const delivery = target;
	zend_future_shared_state_t *const state = delivery->state;
	zend_future_t *const future = delivery->future;

	/* An exit() of the autoloader ends the script, but whoever waits for the Future is told first. */
	zend_object *exit_token = NULL;
	zend_object *error = NULL;
	zval loaded;
	ZVAL_UNDEF(&loaded);

	if (!Z_ISUNDEF(state->transferred_exception)) {
		error = async_thread_load_exception(&state->transferred_exception, &exit_token);
		async_thread_release_transferred_zval(&state->transferred_exception);
		ZVAL_UNDEF(&state->transferred_exception);
	} else if (state->abandoned) {
		error = async_new_exception(
				async_ce_async_exception, "The FutureState given to another thread was dropped without being completed");
	} else {
		async_thread_load_zval(&loaded, &state->transferred_result);
		async_thread_release_transferred_zval(&state->transferred_result);
		ZVAL_UNDEF(&state->transferred_result);

		/* Left pending, it would shut the whole program down */
		error = async_thread_take_load_error("Failed to load the result of another thread", &exit_token);
	}

	state->load_coroutine = NULL;

	/* A Future that was cancelled meanwhile stays as it is. */
	const bool was_in_scheduler_context = async_scheduler_notify_begin();

	if (UNEXPECTED(error != NULL)) {
		ZEND_FUTURE_REJECT(future, error);
	} else {
		ZEND_FUTURE_COMPLETE(future, &loaded);
	}

	async_scheduler_notify_end(was_in_scheduler_context);

	if (UNEXPECTED(error != NULL)) {
		OBJ_RELEASE(error);
	}

	zval_ptr_dtor(&loaded);

	if (UNEXPECTED(exit_token != NULL)) {
		async_rethrow_exception(exit_token);
	}
}

static void shared_state_delivery_release(void *target)
{
	shared_state_delivery_t *const delivery = target;

	delivery->state->load_coroutine = NULL;
	ZEND_ASYNC_EVENT_RELEASE(&delivery->future->event);
	async_future_shared_state_delref(delivery->state);
	efree(delivery);
}

/**
 * Settles the target future with what the other thread has left: at once, or in a coroutine when an autoloader may be
 * called for it, since that may wait. Does nothing the second time.
 */
static void shared_state_deliver(zend_future_shared_state_t *state)
{
	/* The trigger may fire after isCompleted() has taken the value. */
	if (UNEXPECTED(state->is_delivering)) {
		return;
	}

	state->is_delivering = true;

	/* The event loop has done its part: left armed, the trigger would keep it waiting when the autoloader waits for
	 * this very Future. A map() has started it for good. */
	if (state->trigger != NULL) {
		if (state->trigger->base.loop_ref_count > 1) {
			state->trigger->base.loop_ref_count = 1;
		}

		state->trigger->base.stop(&state->trigger->base);
	}

	/* Cancelled */
	if (UNEXPECTED(ZEND_FUTURE_IS_COMPLETED(state->target_future))) {
		return;
	}

	/* An autoloader can drop the Future and its FutureState, and so can those who wait for the Future as soon as it is
	 * settled. */
	shared_state_delivery_t *const delivery = emalloc(sizeof(shared_state_delivery_t));
	*delivery = (shared_state_delivery_t) { .state = state, .future = state->target_future };
	async_future_shared_state_addref(state);
	ZEND_ASYNC_EVENT_ADD_REF(&delivery->future->event);

	if (async_thread_load_may_run_code(&state->transferred_exception)
		|| async_thread_load_may_run_code(&state->transferred_result)) {
		state->load_coroutine =
				async_thread_spawn_load(shared_state_settle, shared_state_delivery_release, delivery);

		if (EXPECTED(state->load_coroutine != NULL)) {
			return;
		}
	}

	shared_state_settle(delivery);
	shared_state_delivery_release(delivery);
}

/* Suspends the running coroutine until the value is loaded. Returns at once when nobody loads it, when waiting is not
 * possible here, and in the autoloader that is called for the value. */
static void shared_state_await_load(const zend_future_shared_state_t *state)
{
	zend_coroutine_t *const load_coroutine = state->load_coroutine;

	if (EXPECTED(load_coroutine == NULL) || load_coroutine == ZEND_ASYNC_CURRENT_COROUTINE || EG(exception) != NULL
		|| false == async_can_wait()) {
		return;
	}

	if (ZEND_ASYNC_CURRENT_COROUTINE == NULL && false == async_scheduler_launch()) {
		return;
	}

	zend_coroutine_t *const coroutine = ZEND_ASYNC_CURRENT_COROUTINE;
	ZEND_ASYNC_WAKER_NEW(coroutine);

	if (EXPECTED(EG(exception) == NULL)
		&& EXPECTED(zend_async_resume_when(
				coroutine, &load_coroutine->event, false, zend_async_waker_callback_resolve, NULL))) {
		ZEND_ASYNC_SUSPEND();
	}

	ZEND_ASYNC_WAKER_DESTROY(coroutine);
}

/**
 * @brief Dispose handler for the trigger callback.
 *
 * Does NOT delref shared_state — trigger is owned by shared_state directly,
 * so shared_state outlives the trigger. No circular reference.
 */
static void shared_state_trigger_cb_dispose(zend_async_event_callback_t *callback, zend_async_event_t *event)
{
	pefree(callback, 1);
}

/**
 * @brief Source callback — runs in the source thread when the source future
 *        completes.
 *
 * Transfers the source future's result or exception into the shared state
 * (persistent memory) and fires the trigger to wake the destination thread.
 */
static void shared_state_source_cb(zend_async_event_t *event,
	zend_async_event_callback_t *callback, void *result, zend_object *exception)
{
	const shared_state_cb_t *cb = (const shared_state_cb_t *) callback;
	zend_future_shared_state_t *state = cb->state;
	zend_future_t *source = (zend_future_t *) event;

	if (source->exception != NULL) {
		async_future_shared_state_reject(state, source->exception);
	} else {
		async_future_shared_state_complete(state, &source->result);
	}
}

/**
 * @brief Dispose handler for the source callback.
 *
 * Releases the shared state reference and frees the callback (emalloc —
 * source callback lives in the source thread's heap).
 */
static void shared_state_source_cb_dispose(zend_async_event_callback_t *callback, zend_async_event_t *event)
{
	shared_state_cb_t *cb = (shared_state_cb_t *) callback;
	async_future_shared_state_delref(cb->state);
	efree(cb);
}

/** @copydoc async_future_shared_state_create */
zend_future_shared_state_t *async_future_shared_state_create(void)
{
	zend_future_shared_state_t *state = pecalloc(1, sizeof(zend_future_shared_state_t), 1);

	ZVAL_UNDEF(&state->transferred_result);
	ZVAL_UNDEF(&state->transferred_exception);
	ZEND_ATOMIC_INT_INIT(&state->completed, 0);
	ZEND_ATOMIC_INT_INIT(&state->ref_count, 0);
	ASYNC_MUTEX_INIT(state->mutex);
	ZEND_ATOMIC_INT_INIT(&state->cancel_requested, 0);
	state->abandoned = false;
	state->trigger = NULL;
	state->target_future = NULL;
	state->cancel_trigger = NULL;

	return state;
}

/** @copydoc async_future_shared_state_bind */
bool async_future_shared_state_bind(zend_future_shared_state_t *state, zend_future_t *target_future)
{
	state->target_future = target_future;

	/* Create trigger on current thread's event loop */
	state->trigger = ZEND_ASYNC_NEW_TRIGGER_EVENT();
	if (UNEXPECTED(state->trigger == NULL)) {
		return false;
	}

	/* Subscribe trigger callback — does NOT hold ref to shared state
	 * (trigger is owned by shared_state, no circular reference) */
	shared_state_cb_t *trigger_cb = pecalloc(1, sizeof(shared_state_cb_t), 1);
	trigger_cb->base.callback = shared_state_trigger_cb;
	trigger_cb->base.dispose = shared_state_trigger_cb_dispose;
	trigger_cb->base.ref_count = 1;
	trigger_cb->state = state;

	state->trigger->base.add_callback(&state->trigger->base, &trigger_cb->base);

	return true;
}

/** @copydoc async_future_shared_state_complete */
void async_future_shared_state_complete(zend_future_shared_state_t *state, zval *result)
{
	/* Fast path: already completed */
	if (zend_atomic_int_load(&state->completed)) {
		return;
	}

	ASYNC_MUTEX_LOCK(state->mutex);

	if (zend_atomic_int_load(&state->completed)) {
		ASYNC_MUTEX_UNLOCK(state->mutex);
		return;
	}

	zend_atomic_int_store(&state->completed, 1);
	async_thread_transfer_zval(&state->transferred_result, result);

	/* A result that cannot be transferred is the awaiter's error, not a null */
	if (UNEXPECTED(Z_ISUNDEF(state->transferred_result) && !Z_ISUNDEF_P(result) && EG(exception) != NULL)) {
		zend_object *exception = EG(exception);
		GC_ADDREF(exception);
		zend_clear_exception();
		async_thread_transfer_exception(&state->transferred_exception, exception);
		OBJ_RELEASE(exception);
	}

	/* Owner may have already torn down the trigger — nobody to notify. */
	if (state->trigger != NULL) {
		state->trigger->trigger(state->trigger);
	}

	ASYNC_MUTEX_UNLOCK(state->mutex);
}

/** @copydoc async_future_shared_state_abandon */
void async_future_shared_state_abandon(zend_future_shared_state_t *state)
{
	if (zend_atomic_int_load(&state->completed)) {
		return;
	}

	ASYNC_MUTEX_LOCK(state->mutex);

	if (false == zend_atomic_int_load(&state->completed)) {
		zend_atomic_int_store(&state->completed, 1);
		state->abandoned = true;

		if (state->trigger != NULL) {
			state->trigger->trigger(state->trigger);
		}
	}

	ASYNC_MUTEX_UNLOCK(state->mutex);
}

/** @copydoc async_future_shared_state_reject */
void async_future_shared_state_reject(zend_future_shared_state_t *state, zend_object *exception)
{
	/* Fast path: already completed */
	if (zend_atomic_int_load(&state->completed)) {
		return;
	}

	ASYNC_MUTEX_LOCK(state->mutex);

	if (zend_atomic_int_load(&state->completed)) {
		ASYNC_MUTEX_UNLOCK(state->mutex);
		return;
	}

	zend_atomic_int_store(&state->completed, 1);

	async_thread_transfer_exception(&state->transferred_exception, exception);

	/* Owner may have already torn down the trigger — nobody to notify. */
	if (state->trigger != NULL) {
		state->trigger->trigger(state->trigger);
	}

	ASYNC_MUTEX_UNLOCK(state->mutex);
}

/** @copydoc async_future_shared_state_request_cancel */
void async_future_shared_state_request_cancel(zend_future_shared_state_t *state)
{
	if (zend_atomic_int_load(&state->completed)) {
		return;
	}

	ASYNC_MUTEX_LOCK(state->mutex);

	if (zend_atomic_int_load(&state->completed)) {
		ASYNC_MUTEX_UNLOCK(state->mutex);
		return;
	}

	zend_atomic_int_store(&state->cancel_requested, 1);

	/* Fired under the mutex, as results are in the other direction: holding it
	 * with a non-NULL trigger excludes a concurrent unbind, and with it the
	 * dispose that follows one. */
	if (state->cancel_trigger != NULL) {
		state->cancel_trigger->trigger(state->cancel_trigger);
	}

	ASYNC_MUTEX_UNLOCK(state->mutex);
}

/** @copydoc async_future_shared_state_bind_cancel */
bool async_future_shared_state_bind_cancel(
	zend_future_shared_state_t *state, zend_async_trigger_event_t *trigger)
{
	ASYNC_MUTEX_LOCK(state->mutex);

	const bool bound = zend_atomic_int_load(&state->cancel_requested) == 0;

	if (bound) {
		state->cancel_trigger = trigger;
	}

	ASYNC_MUTEX_UNLOCK(state->mutex);

	return bound;
}

/** @copydoc async_future_shared_state_unbind_cancel */
void async_future_shared_state_unbind_cancel(zend_future_shared_state_t *state)
{
	ASYNC_MUTEX_LOCK(state->mutex);
	state->cancel_trigger = NULL;
	ASYNC_MUTEX_UNLOCK(state->mutex);
}

/** @copydoc async_future_shared_state_source_cb */

zend_async_event_callback_t *async_future_shared_state_source_cb(zend_future_shared_state_t *state)
{
	async_future_shared_state_addref(state);

	shared_state_cb_t *cb = ecalloc(1, sizeof(shared_state_cb_t));
	cb->base.callback = shared_state_source_cb;
	cb->base.dispose = shared_state_source_cb_dispose;
	cb->base.ref_count = 1;
	cb->state = state;

	return &cb->base;
}

///////////////////////////////////////////////////////////
/// Remote future — local future bound to a shared state
///////////////////////////////////////////////////////////

/**
 * @brief Start handler for remote future.
 *
 * Proxies to the trigger's start to activate the uv_async handle
 * in the event loop, so it keeps the loop alive while awaiting.
 */
static bool remote_future_start(zend_async_event_t *event)
{
	zend_future_remote_t *remote = (zend_future_remote_t *) event;

	if (remote->state->trigger != NULL && false == remote->state->is_delivering) {
		return remote->state->trigger->base.start(&remote->state->trigger->base);
	}

	return true;
}

/**
 * @brief Stop handler for remote future.
 *
 * Proxies to the trigger's stop to deactivate the uv_async handle.
 */
static bool remote_future_stop(zend_async_event_t *event)
{
	zend_future_remote_t *remote = (zend_future_remote_t *) event;

	if (remote->state->trigger != NULL) {
		return remote->state->trigger->base.stop(&remote->state->trigger->base);
	}

	return true;
}

/**
 * @brief Dispose handler for remote future.
 *
 * Disposes the trigger, releases the shared state reference,
 * cleans up the base future, and frees the remote future.
 */
/* Anything subscribing marks the future watched: from here on its death means
 * an awaiter went away, not that nobody ever wanted the result. */
static bool remote_future_add_callback(zend_async_event_t *event, zend_async_event_callback_t *callback)
{
	/* Marked only once the subscription took: a callback that failed to attach
	 * leaves nobody watching, and cancelling on its behalf would stop work that
	 * nobody was waiting for. */
	if (false == zend_future_add_callback(event, callback)) {
		return false;
	}

	((zend_future_remote_t *) event)->observed = true;

	return true;
}

/* Rejecting this side with a cancellation is a request to the producer: the
 * local future settles either way, and the work it stands for stops too. */
static bool remote_future_resolve(zend_async_event_t *event, void *iterator)
{
	zend_future_remote_t *remote = (zend_future_remote_t *) event;
	const zend_future_t *future = &remote->future;

	if (remote->state != NULL && future->exception != NULL
		&& instanceof_function(future->exception->ce, async_ce_cancellation_exception)) {
		async_future_shared_state_request_cancel(remote->state);
	}

	return zend_future_resolve(event, iterator);
}

static bool remote_future_dispose(zend_async_event_t *event)
{
	zend_future_remote_t *remote = (zend_future_remote_t *) event;
	zend_future_t *future = &remote->future;

	/* An awaiter that went away without a result takes the work with it: a
	 * cancelled scope or an expired timeout unwinds the waiting coroutine and
	 * drops this future, and nothing else would ever tell the producer. A
	 * future nobody subscribed to is the opposite case — fire-and-forget, which
	 * submit() supports on purpose — and ignore() opts out explicitly. The
	 * chained form subscribes past add_callback, so it is read from the vector. */
	if (remote->state != NULL && !ZEND_FUTURE_IS_IGNORED(future)
		&& (remote->observed || future->resolve_callbacks.length > 0)) {
		async_future_shared_state_request_cancel(remote->state);
	}

	if (remote->state != NULL) {
		/* Sever the producer under the mutex before closing the trigger, so a
		 * concurrent complete() becomes a no-op (mirrors state_object_free). */
		zend_async_trigger_event_t *trigger_to_dispose = NULL;

		ASYNC_MUTEX_LOCK(remote->state->mutex);
		if (remote->state->trigger != NULL) {
			trigger_to_dispose = remote->state->trigger;
			remote->state->trigger = NULL;
			zend_atomic_int_store(&remote->state->completed, 1);
		}
		remote->state->target_future = NULL;
		ASYNC_MUTEX_UNLOCK(remote->state->mutex);

		if (trigger_to_dispose != NULL) {
			trigger_to_dispose->base.dispose(&trigger_to_dispose->base);
		}

		async_future_shared_state_delref(remote->state);
		remote->state = NULL;
	}

	zval_ptr_dtor(&future->result);

	if (future->exception != NULL) {
		OBJ_RELEASE(future->exception);
		future->exception = NULL;
	}

	if (future->filename != NULL) {
		zend_string_release(future->filename);
		future->filename = NULL;
	}

	if (future->completed_filename != NULL) {
		zend_string_release(future->completed_filename);
		future->completed_filename = NULL;
	}

	zend_async_callbacks_free(event);
	zend_async_callbacks_vector_free(&future->resolve_callbacks, event);

	efree(remote);

	return true;
}

/** @copydoc async_new_remote_future */
zend_future_remote_t *async_new_remote_future(zend_future_shared_state_t *state)
{
	zend_future_remote_t *remote = ecalloc(1, sizeof(zend_future_remote_t));
	zend_future_t *future = &remote->future;
	zend_async_event_t *event = &future->event;

	ZVAL_UNDEF(&future->result);

	/* Standard future handlers */
	event->add_callback = remote_future_add_callback;
	event->del_callback = zend_future_del_callback;
	event->replay = zend_future_replay;
	event->info = zend_future_info;
	event->ref_count = 1;

	/* Override start/stop/dispose to proxy through trigger */
	event->start = remote_future_start;
	event->stop = remote_future_stop;
	event->dispose = remote_future_dispose;

	ZEND_ASYNC_EVENT_SET_ZVAL_RESULT(event);

	future->resolve = remote_future_resolve;
	future->resolve_callbacks.data = NULL;
	future->resolve_callbacks.length = 0;
	future->resolve_callbacks.capacity = 0;
	future->filename = NULL;
	future->lineno = 0;
	future->completed_filename = NULL;
	future->completed_lineno = 0;

	/* Bind to shared state */
	remote->observed = false;
	remote->state = state;
	async_future_shared_state_addref(state);

	/* Bind trigger + target on current thread */
	if (EXPECTED(async_future_shared_state_bind(state, future))) {
		/* Activate trigger immediately — we're expecting a result from another thread,
		 * so the event loop must stay alive until the trigger fires. */
		state->trigger->base.start(&state->trigger->base);
	}

	return remote;
}

///////////////////////////////////////////////////////////
/// Class registration
///////////////////////////////////////////////////////////

void async_register_future_ce(void)
{
	/* Register FutureState class using generated registration */
	async_ce_future_state = register_class_Async_FutureState();
	async_ce_future_state->create_object = async_future_state_object_create;

	memcpy(&async_future_state_handlers, &std_object_handlers, sizeof(zend_object_handlers));
	async_future_state_handlers.offset = offsetof(async_future_state_t, std);
	async_future_state_handlers.dtor_obj = async_future_state_object_dtor;
	async_future_state_handlers.free_obj = async_future_state_object_free;
	async_future_state_handlers.clone_obj = NULL;
	async_future_state_handlers.get_gc = async_future_state_get_gc;
	async_future_state_handlers.transfer_obj = async_future_state_transfer_obj;
	async_ce_future_state->default_object_handlers = &async_future_state_handlers;

	/* Register Future class using generated registration */
	async_ce_future = register_class_Async_Future(async_ce_completable);
	async_ce_future->create_object = async_future_object_create;

	memcpy(&async_future_handlers, &std_object_handlers, sizeof(zend_object_handlers));
	async_future_handlers.offset = offsetof(async_future_t, std);
	async_future_handlers.dtor_obj = async_future_object_dtor;
	async_future_handlers.free_obj = async_future_object_free;
	async_future_handlers.clone_obj = NULL;
	async_future_handlers.get_gc = async_future_get_gc;
	async_ce_future->default_object_handlers = &async_future_handlers;
}