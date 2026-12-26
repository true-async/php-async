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

#include "task_group.h"
#include "release.h"
#include "task_group_arginfo.h"
#include "task_set_arginfo.h"
#include "exceptions.h"
#include "future.h"
#include "zend_exceptions.h"
#include "zend_interfaces.h"

/* Task entry states — stored as IS_PTR in unified tasks HashTable */
typedef enum
{
	TASK_STATE_PENDING, /* callable waiting in queue (owns zend_fcall_t) */
	TASK_STATE_RUNNING, /* coroutine executing */
	TASK_STATE_ERROR    /* coroutine finished with exception */
} task_state_t;

typedef struct
{
	task_state_t state;
	bool error_handled; /* nothing to report: given to the script, suppressed by it, or the task was cancelled */

	union
	{
		zend_fcall_t *fcall;    /* TASK_STATE_PENDING (owned, freed on transition or cancel) */
		zend_object *coroutine; /* TASK_STATE_RUNNING (ref-counted) */
		zend_object *exception; /* TASK_STATE_ERROR (ref-counted) */
	};
} task_entry_t;

/* Waiter types determine notification and lifetime semantics */
typedef enum
{
	WAITER_TYPE_RACE,              /* resolve future on any completion (success or error) */
	WAITER_TYPE_ANY,               /* resolve future on first success, reject when all failed */
	WAITER_TYPE_ALL,               /* resolve future when all settled, reject on errors */
	WAITER_TYPE_ALL_IGNORE_ERRORS, /* resolve future when all settled, ignore errors */
	WAITER_TYPE_ITERATOR           /* notify via callbacks on any completion (no future) */
} task_group_waiter_type_t;

/* Waiter event — union of event (for iterator) and future (for race/any/all).
 * zend_future_t has zend_async_event_t as first member, so cast to event always works.
 * For RACE/ANY/ALL: created via ZEND_ASYNC_NEW_FUTURE_EX, resolved by group, returned as Future.
 * For ITERATOR: uses event part only, notified via ZEND_ASYNC_CALLBACKS_NOTIFY. */
struct _task_group_waiter_event_s
{
	union
	{
		zend_async_event_t event; /* ITERATOR: lightweight event */
		zend_future_t future;     /* RACE/ANY/ALL: full future */
	};

	async_task_group_t *group;
	task_group_waiter_type_t type;
	zend_async_event_dispose_t original_dispose;
	zend_async_event_add_callback_t original_add_callback;
};

/* Forward declarations */
static void task_group_waiter_event_remove(task_group_waiter_event_t *waiter);
static bool task_set_has_settled_for(const async_task_group_t *group, const task_group_waiter_event_t *waiter);
static bool task_set_is_done(const async_task_group_t *group);
static void task_set_settle_waiter(async_task_group_t *group, task_group_waiter_event_t *waiter);
static zend_always_inline bool task_group_waiter_is_left(const task_group_waiter_event_t *waiter);

///////////////////////////////////////////////////////////
/// Waiter event vtable (ITERATOR only — lightweight event)
///////////////////////////////////////////////////////////

static bool waiter_event_add_callback(zend_async_event_t *event, zend_async_event_callback_t *callback)
{
	return zend_async_callbacks_push(event, callback);
}

static bool waiter_event_del_callback(zend_async_event_t *event, zend_async_event_callback_t *callback)
{
	return zend_async_callbacks_remove(event, callback);
}

static bool waiter_event_start(zend_async_event_t *event)
{
	return true;
}

static bool waiter_event_stop(zend_async_event_t *event)
{
	return true;
}

static bool waiter_iterator_dispose(zend_async_event_t *event)
{
	task_group_waiter_event_t *waiter = (task_group_waiter_event_t *) event;

	task_group_waiter_event_remove(waiter);
	zend_async_callbacks_free(event);
	efree(waiter);
	return true;
}

///////////////////////////////////////////////////////////
/// Waiter future dispose (RACE/ANY/ALL — extends zend_future_t)
///////////////////////////////////////////////////////////

static bool waiter_future_dispose(zend_async_event_t *event)
{
	task_group_waiter_event_t *waiter = (task_group_waiter_event_t *) event;

	task_group_waiter_event_remove(waiter);

	/* Call original zend_future_t dispose (frees callbacks, result, etc.) */
	return waiter->original_dispose(event);
}

typedef struct
{
	zend_async_microtask_t microtask;
	task_group_waiter_event_t *waiter;
} waiter_catch_up_t;

static void waiter_catch_up_run(zend_async_microtask_t *microtask)
{
	task_group_waiter_event_t *waiter = ((waiter_catch_up_t *) microtask)->waiter;

	/* The awaiter may be gone again. */
	if (waiter->group != NULL && false == task_group_waiter_is_left(waiter)) {
		task_set_settle_waiter(waiter->group, waiter);
	}
}

static void waiter_catch_up_dtor(zend_async_microtask_t *microtask)
{
	ZEND_ASYNC_EVENT_RELEASE(&((waiter_catch_up_t *) microtask)->waiter->event);
	efree(microtask);
}

/* The Future is awaited again: a task that ended while nobody awaited it stayed in the TaskSet, and is given to it as
 * soon as the scheduler runs, when the new awaiter is in place. So is the news that no task is left. */
static void task_set_waiter_catch_up(task_group_waiter_event_t *waiter)
{
	if (EXPECTED(waiter->group == NULL
			|| (false == task_set_has_settled_for(waiter->group, waiter) && false == task_set_is_done(waiter->group)))) {
		return;
	}

	waiter_catch_up_t *catch_up = ecalloc(1, sizeof(waiter_catch_up_t));
	catch_up->microtask.handler = waiter_catch_up_run;
	catch_up->microtask.dtor = waiter_catch_up_dtor;
	catch_up->waiter = waiter;
	ZEND_ASYNC_EVENT_ADD_REF(&waiter->event);
	ZEND_ASYNC_ADD_MICROTASK(&catch_up->microtask);
}

static bool waiter_future_add_callback(zend_async_event_t *event, zend_async_event_callback_t *callback)
{
	task_group_waiter_event_t *waiter = (task_group_waiter_event_t *) event;

	task_set_waiter_catch_up(waiter);
	return waiter->original_add_callback(event, callback);
}

/* Called by map(), catch() and finally() too, which have callbacks of their own. */
static bool waiter_future_start(zend_async_event_t *event)
{
	task_set_waiter_catch_up((task_group_waiter_event_t *) event);
	return true;
}

///////////////////////////////////////////////////////////
/// Waiter creation
///////////////////////////////////////////////////////////

static void task_group_waiter_add_to_vector(async_task_group_t *group, task_group_waiter_event_t *waiter)
{
	if (group->waiter_events_length == group->waiter_events_capacity) {
		const uint32_t new_cap = group->waiter_events_capacity ? group->waiter_events_capacity * 2 : 4;
		group->waiter_events = safe_erealloc(group->waiter_events, new_cap, sizeof(task_group_waiter_event_t *), 0);
		group->waiter_events_capacity = new_cap;
	}

	group->waiter_events[group->waiter_events_length++] = waiter;
}

/* Create iterator waiter — lightweight event, no future */
static task_group_waiter_event_t *task_group_waiter_iterator_new(async_task_group_t *group)
{
	task_group_waiter_event_t *waiter = ecalloc(1, sizeof(task_group_waiter_event_t));

	waiter->event.ref_count = 1;
	waiter->event.add_callback = waiter_event_add_callback;
	waiter->event.del_callback = waiter_event_del_callback;
	waiter->event.start = waiter_event_start;
	waiter->event.stop = waiter_event_stop;
	waiter->event.dispose = waiter_iterator_dispose;
	waiter->group = group;
	waiter->type = WAITER_TYPE_ITERATOR;

	task_group_waiter_add_to_vector(group, waiter);

	return waiter;
}

/* Create future waiter for race/any/all — extends zend_future_t */
static task_group_waiter_event_t *task_group_waiter_future_new(async_task_group_t *group,
															   const task_group_waiter_type_t type)
{
	const size_t extra_size = sizeof(task_group_waiter_event_t) - sizeof(zend_future_t);
	zend_future_t *future = ZEND_ASYNC_NEW_FUTURE_EX(false, extra_size);

	task_group_waiter_event_t *waiter = (task_group_waiter_event_t *) future;
	waiter->group = group;
	waiter->type = type;

	/* Intercept dispose to remove from group vector */
	waiter->original_dispose = future->event.dispose;
	future->event.dispose = waiter_future_dispose;
	waiter->original_add_callback = future->event.add_callback;
	future->event.add_callback = waiter_future_add_callback;
	future->event.start = waiter_future_start;

	task_group_waiter_add_to_vector(group, waiter);

	return waiter;
}

static void task_group_waiter_event_remove(task_group_waiter_event_t *waiter)
{
	async_task_group_t *group = waiter->group;

	if (UNEXPECTED(group == NULL)) {
		return;
	}

	for (uint32_t i = 0; i < group->waiter_events_length; i++) {
		if (group->waiter_events[i] == waiter) {
			/* The order stays: a TaskSet serves its waiters in the order in which they came. */
			group->waiter_events_length--;
			memmove(&group->waiter_events[i],
					&group->waiter_events[i + 1],
					(group->waiter_events_length - i) * sizeof(group->waiter_events[0]));

			/* Adjust active iterator */
			if (i < group->waiter_notify_index) {
				group->waiter_notify_index--;
			}
			break;
		}
	}

	/* Detach from the group so a later dispose does not touch a freed
	 * task_group — the synchronous-settled paths in all()/race()/any()
	 * detach the waiter without wrapping it in dispose, leaving the wrapper
	 * Future to outlive the task_group object. */
	waiter->group = NULL;
}

#define METHOD(name) PHP_METHOD(Async_TaskGroup, name)
#define THIS_GROUP() ASYNC_TASK_GROUP_FROM_OBJ(Z_OBJ_P(ZEND_THIS))

zend_class_entry *async_ce_task_group = NULL;
zend_class_entry *async_ce_task_set = NULL;
static zend_object_handlers task_group_handlers;
static zend_object_handlers task_set_handlers;

/* Forward declarations */
static void task_group_try_complete(async_task_group_t *group);
static void task_group_drain(async_task_group_t *group);
static void task_set_reject_waiters(async_task_group_t *group);
static bool task_group_has_errors(const async_task_group_t *group);
static bool task_group_all_settled(const async_task_group_t *group);
static bool task_group_has_pending(const async_task_group_t *group);
static HashTable *task_group_collect_results(const async_task_group_t *group);
static bool
task_group_waiter_takes_error(const async_task_group_t *group, task_group_waiter_event_t *waiter, bool is_handled);
static void task_group_waiter_reject_all(async_task_group_t *group, task_group_waiter_event_t *waiter);
static bool task_group_waiter_is_over(const task_group_waiter_event_t *waiter);
static void task_group_on_coroutine_complete(zend_async_event_t *event,
											 zend_async_event_callback_t *callback,
											 void *result,
											 zend_object *exception);
static void task_group_fire_one_slot_waiter(async_task_group_t *group);
static void task_group_fire_all_slot_waiters(async_task_group_t *group);

///////////////////////////////////////////////////////////
/// task_entry_t lifecycle
///////////////////////////////////////////////////////////

static task_entry_t *task_entry_new_pending(zend_fcall_t *fcall)
{
	task_entry_t *entry = emalloc(sizeof(task_entry_t));
	entry->state = TASK_STATE_PENDING;
	entry->error_handled = false;
	entry->fcall = fcall;
	return entry;
}

static task_entry_t *task_entry_new_running(zend_object *coroutine)
{
	task_entry_t *entry = emalloc(sizeof(task_entry_t));
	entry->state = TASK_STATE_RUNNING;
	entry->error_handled = false;
	entry->coroutine = coroutine;
	GC_ADDREF(coroutine);
	return entry;
}

static void task_entry_free(task_entry_t *entry)
{
	switch (entry->state) {
		case TASK_STATE_PENDING:
			zend_fcall_release(entry->fcall);
			break;
		case TASK_STATE_RUNNING:
			OBJ_RELEASE(entry->coroutine);
			break;
		case TASK_STATE_ERROR:
			OBJ_RELEASE(entry->exception);
			break;
	}
	efree(entry);
}

static void task_group_mark_errors_handled(async_task_group_t *group)
{
	zval *zv;

	ZEND_HASH_FOREACH_VAL(&group->tasks, zv)
	{
		if (Z_TYPE_P(zv) == IS_PTR && ((task_entry_t *) Z_PTR_P(zv))->state == TASK_STATE_ERROR) {
			((task_entry_t *) Z_PTR_P(zv))->error_handled = true;
		}
	}
	ZEND_HASH_FOREACH_END();
}

/* Custom dtor for tasks HashTable elements */
static void task_zval_dtor(zval *zv)
{
	if (Z_TYPE_P(zv) == IS_PTR) {
		task_entry_free((task_entry_t *) Z_PTR_P(zv));
	} else {
		zval_ptr_dtor(zv);
	}
}

///////////////////////////////////////////////////////////
/// Helpers: check task state in unified array
///////////////////////////////////////////////////////////

static zend_always_inline bool task_is_pending(const zval *zv)
{
	return Z_TYPE_P(zv) == IS_PTR && ((task_entry_t *) Z_PTR_P(zv))->state == TASK_STATE_PENDING;
}

static zend_always_inline bool task_is_error(const zval *zv)
{
	return Z_TYPE_P(zv) == IS_PTR && ((task_entry_t *) Z_PTR_P(zv))->state == TASK_STATE_ERROR;
}

static zend_always_inline bool task_is_completed(const zval *zv)
{
	return Z_TYPE_P(zv) != IS_PTR;
}

/* Check if all tasks in the group are settled (success or error) */
static zend_always_inline bool task_group_all_settled(const async_task_group_t *group)
{
	return group->active_coroutines == 0;
}

/* Check if there are any pending tasks */
static bool task_group_has_pending(const async_task_group_t *group)
{
	zval *zv;
	ZEND_HASH_FOREACH_VAL(&group->tasks, zv)
	{
		if (task_is_pending(zv)) {
			return true;
		}
	}
	ZEND_HASH_FOREACH_END();
	return false;
}

///////////////////////////////////////////////////////////
/// Extended callback — holds task key reference
///////////////////////////////////////////////////////////

typedef struct
{
	zend_coroutine_event_callback_t base;
	async_task_group_t *group;
	zval key;
} task_group_coroutine_callback_t;

static void task_group_callback_dispose(zend_async_event_callback_t *callback, zend_async_event_t *event)
{
	task_group_coroutine_callback_t *cb = (task_group_coroutine_callback_t *) callback;
	zval_ptr_dtor(&cb->key);
	efree(cb);
}

///////////////////////////////////////////////////////////
/// Event vtable
///////////////////////////////////////////////////////////

static bool task_group_add_callback(zend_async_event_t *event, zend_async_event_callback_t *callback)
{
	return zend_async_callbacks_push(event, callback);
}

static bool task_group_del_callback(zend_async_event_t *event, zend_async_event_callback_t *callback)
{
	return zend_async_callbacks_remove(event, callback);
}

static bool task_group_start(zend_async_event_t *event)
{
	return true;
}

static bool task_group_stop(zend_async_event_t *event)
{
	return true;
}

static bool task_group_dispose(zend_async_event_t *event)
{
	return true;
}

static bool task_group_replay(zend_async_event_t *event,
							  zend_async_event_callback_t *callback,
							  zval *result,
							  zend_object **exception)
{
	const async_task_group_t *group = ASYNC_TASK_GROUP_FROM_EVENT(event);

	if (task_group_all_settled(group) && !task_group_has_pending(group)) {
		if (callback != NULL) {
			zval undef;
			ZVAL_UNDEF(&undef);
			callback->callback(event, callback, &undef, NULL);
			return true;
		}
		if (result != NULL) {
			ZVAL_NULL(result);
		}
		if (exception != NULL) {
			*exception = NULL;
		}
		return true;
	}

	return false;
}

void async_task_group_each_running(const zend_async_event_t *event,
								   void (*visit)(const zend_coroutine_t *, void *),
								   void *arg)
{
	const async_task_group_t *group;

	if (event->dispose == task_group_dispose) {
		group = ASYNC_TASK_GROUP_FROM_EVENT(event);
	} else if (event->dispose == waiter_iterator_dispose || event->dispose == waiter_future_dispose) {
		group = ((const task_group_waiter_event_t *) event)->group;
	} else {
		return;
	}

	if (group == NULL) {
		return;
	}

	const zval *task;

	ZEND_HASH_FOREACH_VAL(&group->tasks, task)
	{
		if (Z_TYPE_P(task) != IS_PTR) {
			continue;
		}

		const task_entry_t *const entry = Z_PTR_P(task);

		if (entry->state == TASK_STATE_RUNNING) {
			visit((const zend_coroutine_t *) ZEND_ASYNC_OBJECT_TO_EVENT(entry->coroutine), arg);
		}
	}
	ZEND_HASH_FOREACH_END();
}

static zend_string *task_group_info(zend_async_event_t *event)
{
	const async_task_group_t *group = ASYNC_TASK_GROUP_FROM_EVENT(event);
	const uint32_t total = zend_hash_num_elements(&group->tasks);
	const char *name = ASYNC_TASK_GROUP_IS_TASK_SET(group) ? "TaskSet" : "TaskGroup";
	return zend_strpprintf(0, "%s(total=%u, active=%d)", name, total, group->active_coroutines);
}

static void task_group_event_init(async_task_group_t *group)
{
	zend_async_event_t *event = &group->event;
	memset(event, 0, sizeof(zend_async_event_t));

	event->flags = ZEND_ASYNC_EVENT_F_ZEND_OBJ;
	event->zend_object_offset = offsetof(async_task_group_t, std);
	event->add_callback = task_group_add_callback;
	event->del_callback = task_group_del_callback;
	event->start = task_group_start;
	event->stop = task_group_stop;
	event->dispose = task_group_dispose;
	event->replay = task_group_replay;
	event->info = task_group_info;
}

///////////////////////////////////////////////////////////
/// Object lifecycle
///////////////////////////////////////////////////////////

static zend_object *task_group_create_object(zend_class_entry *ce)
{
	async_task_group_t *group = zend_object_alloc(sizeof(async_task_group_t), ce);

	zend_object_std_init(&group->std, ce);
	group->std.handlers = &task_group_handlers;

	task_group_event_init(group);

	group->scope = NULL;
	group->scope_object = NULL;
	group->concurrency = 0;
	group->queue_limit = 0;
	group->pending_count = 0;
	group->active_coroutines = 0;
	group->next_key = 0;
	group->finally_handlers = NULL;

	zend_hash_init(&group->tasks, 8, NULL, task_zval_dtor, 0);
	zend_hash_init(&group->slot_waiters, 0, NULL, NULL, 0);

	group->waiter_events = NULL;
	group->waiter_events_length = 0;
	group->waiter_events_capacity = 0;

	return &group->std;
}

/* Record that the group closes its scope. In a lent scope only the group's own running tasks are
 * marked: the coroutines of its owner run there too, and the owner did not close it. */
static void task_group_mark_scope_closed(const async_task_group_t *group, async_scope_t *scope)
{
	if (group->scope_object == NULL) {
		async_scope_mark_closed(&scope->scope);
		return;
	}

	zval *zv;

	ZEND_HASH_FOREACH_VAL(&group->tasks, zv)
	{
		if (Z_TYPE_P(zv) != IS_PTR) {
			continue;
		}

		const task_entry_t *entry = (task_entry_t *) Z_PTR_P(zv);

		if (entry->state == TASK_STATE_RUNNING) {
			((async_coroutine_t *) ZEND_ASYNC_OBJECT_TO_EVENT(entry->coroutine))->scope_closed = true;
		}
	}
	ZEND_HASH_FOREACH_END();
}

static void task_group_dtor_object(zend_object *object)
{
	async_task_group_t *group = ASYNC_TASK_GROUP_FROM_OBJ(object);
	async_exception_stash_t stash;
	async_exception_stash(&stash);

	/* Wake all spawn() waiters before scope teardown.
	 * After dtor runs, group->scope is cleared and do_spawn's resume path would
	 * still see the group object but with scope==NULL — SEALED isn't necessarily
	 * set, so we mark it explicitly so waiters throw instead of retrying. */
	if (zend_hash_num_elements(&group->slot_waiters) > 0) {
		ASYNC_TASK_GROUP_SET_SEALED(group);
		task_group_fire_all_slot_waiters(group);
	}

	/* The Futures that got no task outlive the group. With tasks still running, at the end of the request,
	 * the last of them settles the Futures. */
	if (group->active_coroutines == 0) {
		task_set_reject_waiters(group);
	}

	/* Report the errors nobody was given to the scope */
	if (group->scope != NULL) {
		zend_object *composite = NULL;
		zval *zv;

		ZEND_HASH_FOREACH_VAL(&group->tasks, zv)
		{
			if (false == task_is_error(zv)) {
				continue;
			}

			const task_entry_t *entry = (task_entry_t *) Z_PTR_P(zv);

			if (entry->error_handled) {
				continue;
			}

			if (composite == NULL) {
				composite = async_new_composite_exception();
			}

			async_composite_exception_add_exception(composite, entry->exception, false);
		}
		ZEND_HASH_FOREACH_END();

		if (composite != NULL) {
			ZEND_ASYNC_SCOPE_CATCH(&group->scope->scope, NULL, NULL, composite, true, false);
		}
	}

	/* Dispose owned scope (analogous to scope_destroy for Scope objects).
	 * Must happen in dtor, not free, because coroutines may still be alive. */
	if (group->scope != NULL) {
		zend_async_scope_t *scope = (zend_async_scope_t *) group->scope;
		group->scope = NULL;

		if (group->scope_object != NULL) {
			((async_scope_t *) scope)->borrowers--;
		}

		// Release the owner pin — from here on, parent-cascade and normal
		// disposal paths may free the scope.
		ZEND_ASYNC_SCOPE_CLR_OWNER_PINNED(scope);

		// Also when a failure has cancelled the scope already: its zombies still run.
		task_group_mark_scope_closed(group, (async_scope_t *) scope);

		// If coroutines are still alive, cancel them.
		if (false == ZEND_ASYNC_SCOPE_IS_COMPLETELY_DONE(scope)) {
			zend_object *exception = async_new_exception(async_ce_cancellation_exception,
														 "Scope is being disposed due to TaskGroup destruction");

			ZEND_ASYNC_SCOPE_CANCEL(scope, exception, true, ZEND_ASYNC_SCOPE_IS_DISPOSE_SAFELY(scope));
		}

		// Release our +1 ref and try to dispose. If no other references remain
		// and the scope is fully done, it will be freed here.
		ZEND_ASYNC_SCOPE_RELEASE(scope);
	}

	// Release the external Scope object, after the scope above so group->scope
	// stayed valid throughout.
	if (group->scope_object != NULL) {
		zend_object *scope_object = group->scope_object;
		group->scope_object = NULL;
		OBJ_RELEASE(scope_object);
	}

	async_exception_unstash(&stash);
}

static void task_group_free_object(zend_object *object)
{
	async_task_group_t *group = ASYNC_TASK_GROUP_FROM_OBJ(object);

	/* Slot waiters should have been drained in dtor via task_group_fire_all_slot_waiters().
	 * Any leftover entries are raw trigger pointers; the triggers themselves are
	 * owned by the suspended coroutine's waker, so we only destroy the hash. */
	zend_hash_destroy(&group->slot_waiters);

	zend_hash_destroy(&group->tasks);

	/* The waiters belong to whoever awaits them: the Future objects and the waker of an iterating coroutine. */
	if (group->waiter_events != NULL) {
		for (uint32_t i = 0; i < group->waiter_events_length; i++) {
			group->waiter_events[i]->group = NULL;
		}

		efree(group->waiter_events);
		group->waiter_events = NULL;
		group->waiter_events_length = 0;
	}

	/* Free finally handlers */
	if (group->finally_handlers != NULL) {
		zend_array_destroy(group->finally_handlers);
		group->finally_handlers = NULL;
	}

	/* Free event callbacks */
	zend_async_callbacks_free(&group->event);

	/* Normally released in the dtor; guard against leaks if it was skipped. */
	if (group->scope_object != NULL) {
		OBJ_RELEASE(group->scope_object);
		group->scope_object = NULL;
	}

	/* The dtor releases the scope; no dtor runs after a fatal error, and the scope goes with the request then. */
	ZEND_ASSERT((group->scope == NULL || CG(unclean_shutdown)) && "Scope should have been released in dtor");

	zend_object_std_dtor(object);
}

static HashTable *task_group_get_gc(zend_object *object, zval **table, int *n)
{
	async_task_group_t *group = ASYNC_TASK_GROUP_FROM_OBJ(object);
	zend_get_gc_buffer *buf = zend_get_gc_buffer_create();

	/* GC all task entries */
	zval *zv;
	ZEND_HASH_FOREACH_VAL(&group->tasks, zv)
	{
		if (Z_TYPE_P(zv) == IS_PTR) {
			task_entry_t *entry = (task_entry_t *) Z_PTR_P(zv);
			switch (entry->state) {
				case TASK_STATE_PENDING:
					if (entry->fcall != NULL) {
						zend_get_gc_buffer_add_zval(buf, &entry->fcall->fci.function_name);
						for (uint32_t p = 0; p < entry->fcall->fci.param_count; p++) {
							zend_get_gc_buffer_add_zval(buf, &entry->fcall->fci.params[p]);
						}
					}
					break;
				case TASK_STATE_RUNNING:
					zend_get_gc_buffer_add_obj(buf, entry->coroutine);
					break;
				case TASK_STATE_ERROR:
					zend_get_gc_buffer_add_obj(buf, entry->exception);
					break;
			}
		} else {
			zend_get_gc_buffer_add_zval(buf, zv);
		}
	}
	ZEND_HASH_FOREACH_END();

	/* GC finally handlers */
	if (group->finally_handlers != NULL) {
		ZEND_HASH_FOREACH_VAL(group->finally_handlers, zv)
		{
			zend_get_gc_buffer_add_zval(buf, zv);
		}
		ZEND_HASH_FOREACH_END();
	}

	/* GC the held external Scope object */
	if (group->scope_object != NULL) {
		zend_get_gc_buffer_add_obj(buf, group->scope_object);
	}

	zend_get_gc_buffer_use(buf, table, n);
	return NULL;
}

///////////////////////////////////////////////////////////
/// Internal functions
///////////////////////////////////////////////////////////

static void task_group_finally_handlers_dtor(finally_handlers_context_t *context)
{
	async_task_group_t *group = (async_task_group_t *) context->target;
	if (group != NULL) {
		context->target = NULL;
		OBJ_RELEASE(&group->std);
	}
}

/* TaskSet: remove a delivered entry by key zval (IS_STRING or IS_LONG). */
static zend_always_inline void task_set_remove_entry_by_zval(async_task_group_t *group, const zval *key)
{
	if (!ASYNC_TASK_GROUP_IS_TASK_SET(group)) {
		return;
	}
	if (Z_TYPE_P(key) == IS_STRING) {
		zend_hash_del(&group->tasks, Z_STR_P(key));
	} else {
		zend_hash_index_del(&group->tasks, Z_LVAL_P(key));
	}
}

/* TaskSet: remove a delivered entry by hash key (for FOREACH_KEY_VAL loops). */
static zend_always_inline void
task_set_remove_entry(async_task_group_t *group, zend_string *str_key, const zend_ulong num_key)
{
	if (!ASYNC_TASK_GROUP_IS_TASK_SET(group)) {
		return;
	}
	if (str_key != NULL) {
		zend_hash_del(&group->tasks, str_key);
	} else {
		zend_hash_index_del(&group->tasks, num_key);
	}
}

/* TaskSet: remove all entries after bulk delivery (joinAll). */
static zend_always_inline void task_set_remove_all_entries(async_task_group_t *group)
{
	if (ASYNC_TASK_GROUP_IS_TASK_SET(group)) {
		zend_hash_clean(&group->tasks);
	}
}

/* Ends the queued tasks without starting them: to the group each is a task that was cancelled. Returns their
 * callables, *count of them, for task_group_release_calls(). */
static zend_fcall_t **task_group_cancel_pending(async_task_group_t *group, zend_object *cancellation, uint32_t *count)
{
	*count = 0;

	if (EXPECTED(group->pending_count == 0)) {
		return NULL;
	}

	zend_fcall_t **fcalls = safe_emalloc(group->pending_count, sizeof(zend_fcall_t *), 0);
	zval *zv;

	ZEND_HASH_FOREACH_VAL(&group->tasks, zv)
	{
		if (false == task_is_pending(zv)) {
			continue;
		}

		task_entry_t *entry = (task_entry_t *) Z_PTR_P(zv);

		fcalls[(*count)++] = entry->fcall;
		entry->state = TASK_STATE_ERROR;
		entry->exception = cancellation;
		entry->error_handled = true;
		GC_ADDREF(cancellation);
	}
	ZEND_HASH_FOREACH_END();

	ZEND_ASSERT(*count == group->pending_count);
	group->pending_count = 0;

	return fcalls;
}

static void task_group_release_calls(zend_fcall_t **fcalls, const uint32_t count)
{
	for (uint32_t i = 0; i < count; i++) {
		zend_fcall_release(fcalls[i]);
	}

	if (fcalls != NULL) {
		efree(fcalls);
	}
}

/* Nobody waits for the Future any more, though somebody did: its await() ended early, by a timeout or because
 * another item of await_any() came first, or the Futures that map() made of it were cancelled. */
static zend_always_inline bool task_group_waiter_is_left(const task_group_waiter_event_t *waiter)
{
	if (waiter->event.callbacks.length > 0) {
		return false;
	}

	return waiter->future.resolve_callbacks.length > 0 ? async_future_children_are_over(&waiter->future)
													   : ZEND_FUTURE_IS_EXCEPTION_CAUGHT(&waiter->future);
}

/* Gives the first settled task, in spawn order, to the Future: any for race(), a successful one for any().
 * Returns false when there is none. Resolving comes last, it may drop the last reference to the Future. */
static bool task_group_waiter_take_settled(async_task_group_t *group, task_group_waiter_event_t *waiter)
{
	zval *zv;
	zend_string *str_key;
	zend_ulong num_key;

	ZEND_HASH_FOREACH_KEY_VAL(&group->tasks, num_key, str_key, zv)
	{
		if (task_is_completed(zv)) {
			zval value;
			ZVAL_COPY(&value, zv);
			task_set_remove_entry(group, str_key, num_key);
			/* Detach: see explanation in METHOD(all). */
			task_group_waiter_event_remove(waiter);
			ZEND_FUTURE_COMPLETE(&waiter->future, &value);
			zval_ptr_dtor(&value);
			return true;
		}

		if (task_is_error(zv) && waiter->type == WAITER_TYPE_RACE) {
			task_entry_t *entry = (task_entry_t *) Z_PTR_P(zv);
			zend_object *error = entry->exception;
			GC_ADDREF(error);

			if (task_group_waiter_takes_error(group, waiter, entry->error_handled)) {
				entry->error_handled = true;
			}

			task_set_remove_entry(group, str_key, num_key);
			task_group_waiter_event_remove(waiter);
			ZEND_FUTURE_REJECT(&waiter->future, error);
			OBJ_RELEASE(error);
			return true;
		}
	}
	ZEND_HASH_FOREACH_END();

	return false;
}

/* Whether the set holds a task that the Future of joinNext() or joinAny() can take. */
static bool task_set_has_settled_for(const async_task_group_t *group, const task_group_waiter_event_t *waiter)
{
	const zval *zv;

	if (false == ASYNC_TASK_GROUP_IS_TASK_SET(group) || ZEND_FUTURE_IS_COMPLETED(&waiter->future)
			|| (waiter->type != WAITER_TYPE_RACE && waiter->type != WAITER_TYPE_ANY)) {
		return false;
	}

	ZEND_HASH_FOREACH_VAL(&group->tasks, zv)
	{
		if (task_is_completed(zv) || (waiter->type == WAITER_TYPE_RACE && task_is_error(zv))) {
			return true;
		}
	}
	ZEND_HASH_FOREACH_END();

	return false;
}

/* No task is to be expected any more. */
static bool task_group_is_over(const async_task_group_t *group)
{
	return ASYNC_TASK_GROUP_IS_SEALED(group) || group->scope == NULL
			|| ZEND_ASYNC_SCOPE_IS_CLOSED(&group->scope->scope) || ZEND_ASYNC_SCOPE_IS_CANCELLED(&group->scope->scope);
}

/* The Future of joinNext() or joinAny() that no task is left for. */
static void task_set_waiter_reject(task_group_waiter_event_t *waiter)
{
	zend_object *error = async_new_exception(async_ce_async_exception, "The TaskSet is closed and has no tasks left");
	task_group_waiter_event_remove(waiter);

	/* No task has failed: whoever awaits the Future, or what map() made of it, is told, and nobody else is warned. */
	ZEND_FUTURE_SET_IGNORED(&waiter->future);

	if (EXPECTED(error != NULL)) {
		ZEND_FUTURE_REJECT(&waiter->future, error);
		OBJ_RELEASE(error);
	}
}

/* Nothing runs, nothing is queued, and nothing can be spawned any more. */
static bool task_set_is_done(const async_task_group_t *group)
{
	return ASYNC_TASK_GROUP_IS_TASK_SET(group) && group->active_coroutines == 0 && group->pending_count == 0
			&& task_group_is_over(group);
}

/* Gives a task of the set to the Future of joinNext() or joinAny(), or the news that there will be none. */
static void task_set_settle_waiter(async_task_group_t *group, task_group_waiter_event_t *waiter)
{
	if (waiter->type != WAITER_TYPE_RACE && waiter->type != WAITER_TYPE_ANY) {
		return;
	}

	if (task_group_waiter_is_over(waiter) || task_group_waiter_take_settled(group, waiter)
			|| false == task_set_is_done(group)) {
		return;
	}

	if (waiter->type == WAITER_TYPE_ANY && task_group_has_errors(group)) {
		task_group_waiter_event_remove(waiter);
		task_group_waiter_reject_all(group, waiter);
	} else {
		task_set_waiter_reject(waiter);
	}
}

/* Settles the Futures of joinNext() and joinAny() that are left when the set goes or its scope closes. */
static void task_set_reject_waiters(async_task_group_t *group)
{
	if (false == ASYNC_TASK_GROUP_IS_TASK_SET(group)) {
		return;
	}

	group->waiter_notify_index = 0;

	while (group->waiter_notify_index < group->waiter_events_length) {
		task_group_waiter_event_t *waiter = group->waiter_events[group->waiter_notify_index];

		if (waiter->type != WAITER_TYPE_RACE && waiter->type != WAITER_TYPE_ANY) {
			group->waiter_notify_index++;
		} else if (UNEXPECTED(task_group_waiter_is_over(waiter))) {
			task_group_waiter_event_remove(waiter);
		} else if (false == task_group_waiter_take_settled(group, waiter)) {
			task_set_waiter_reject(waiter);
		}
	}
}

/* Gives the tasks that cancel() has ended to the Futures of joinNext(), in the order of the calls. */
static void task_set_serve_waiters(async_task_group_t *group)
{
	if (false == ASYNC_TASK_GROUP_IS_TASK_SET(group)) {
		return;
	}

	group->waiter_notify_index = 0;

	while (group->waiter_notify_index < group->waiter_events_length) {
		task_group_waiter_event_t *waiter = group->waiter_events[group->waiter_notify_index];

		if (waiter->type != WAITER_TYPE_RACE || task_group_waiter_is_over(waiter) || task_group_waiter_is_left(waiter)
				|| false == task_group_waiter_take_settled(group, waiter)) {
			group->waiter_notify_index++;
		}
	}
}

/* The Futures of joinNext() and joinAny() may outnumber the tasks. One that got none waits for the next
 * spawn(), and is rejected when the closed set cannot give it a task any more. Returns true when that is
 * the case, with the waiter dealt with and waiter_notify_index at the next one. */
static bool task_set_waiter_has_nothing(async_task_group_t *group, task_group_waiter_event_t *waiter)
{
	if (false == ASYNC_TASK_GROUP_IS_TASK_SET(group) || zend_hash_num_elements(&group->tasks) > 0) {
		return false;
	}

	if (task_group_is_over(group)) {
		task_set_waiter_reject(waiter);
	} else {
		group->waiter_notify_index++;
	}

	return true;
}

static void task_group_try_complete(async_task_group_t *group)
{
	if (group->active_coroutines > 0 || task_group_has_pending(group)) {
		return;
	}

	/* Resolve future waiters when all tasks are settled.
	 * Removing a waiter moves another one to its index. */
	bool resolved_all = false;
	group->waiter_notify_index = 0;
	while (group->waiter_notify_index < group->waiter_events_length) {
		task_group_waiter_event_t *waiter = group->waiter_events[group->waiter_notify_index];

		if (UNEXPECTED(task_group_waiter_is_over(waiter))) {
			task_group_waiter_event_remove(waiter);
			continue;
		}

		switch (waiter->type) {
			case WAITER_TYPE_ALL:
				task_group_waiter_event_remove(waiter);

				if (task_group_has_errors(group)) {
					task_group_waiter_reject_all(group, waiter);
				} else {
					HashTable *results = task_group_collect_results(group);
					zval results_zv;
					ZVAL_ARR(&results_zv, results);
					ZEND_FUTURE_COMPLETE(&waiter->future, &results_zv);
					zval_ptr_dtor(&results_zv);
				}
				resolved_all = true;
				continue;

			case WAITER_TYPE_ALL_IGNORE_ERRORS: {
				task_group_waiter_event_remove(waiter);

				HashTable *results = task_group_collect_results(group);
				zval results_zv;
				ZVAL_ARR(&results_zv, results);
				ZEND_FUTURE_COMPLETE(&waiter->future, &results_zv);
				zval_ptr_dtor(&results_zv);
				resolved_all = true;
				continue;
			}

			case WAITER_TYPE_ANY:
				if (task_set_waiter_has_nothing(group, waiter)) {
					continue;
				}

				/* A success that waits in the set until the Future is awaited again. */
				if (UNEXPECTED(task_set_has_settled_for(group, waiter))) {
					group->waiter_notify_index++;
					continue;
				}

				task_group_waiter_event_remove(waiter);
				task_group_waiter_reject_all(group, waiter);
				continue;

			case WAITER_TYPE_ITERATOR:
				group->waiter_notify_index++;
				ZEND_ASYNC_CALLBACKS_NOTIFY(&waiter->event, NULL, NULL);
				continue;

			case WAITER_TYPE_RACE:
				if (false == task_set_waiter_has_nothing(group, waiter)
						&& (task_group_waiter_is_left(waiter) || false == task_group_waiter_take_settled(group, waiter))) {
					group->waiter_notify_index++;
				}

				continue;
		}
	}

	if (resolved_all) {
		task_set_remove_all_entries(group);
	}

	if (ASYNC_TASK_GROUP_IS_SEALED(group)) {
		ASYNC_TASK_GROUP_SET_COMPLETED(group);
	}

	/* Notify all/await waiters — group is fully settled */
	ZEND_ASYNC_CALLBACKS_NOTIFY(&group->event, NULL, NULL);
	ZEND_ASYNC_EVENT_SET_CLOSED(&group->event);

	/* The end of the request destroys every object, used or not: the tasks that a destructor started may outlive
	 * the group's own scope. */
	zend_async_scope_t *const scope = group->scope != NULL ? &group->scope->scope : ZEND_ASYNC_MAIN_SCOPE;

	/* Fire finally handlers asynchronously */
	if (scope != NULL && group->finally_handlers != NULL && zend_hash_num_elements(group->finally_handlers) > 0) {
		HashTable *handlers = group->finally_handlers;
		group->finally_handlers = NULL;

		finally_handlers_context_t *context = ecalloc(1, sizeof(finally_handlers_context_t));
		context->target = group;
		context->scope = scope;
		context->dtor = task_group_finally_handlers_dtor;
		context->params_count = 1;
		ZVAL_OBJ(&context->params[0], &group->std);

		if (async_call_finally_handlers(handlers, context, 0)) {
			GC_ADDREF(&group->std);
		} else {
			efree(context);
			zend_array_destroy(handlers);
		}
	}
}

static bool task_group_has_slot(const async_task_group_t *group)
{
	return group->concurrency == 0 || group->active_coroutines < (int32_t) group->concurrency;
}

/* Queue is full when queue_limit > 0 AND pending_count has reached the limit. */
static zend_always_inline bool task_group_queue_is_full(const async_task_group_t *group)
{
	return group->queue_limit > 0 && group->pending_count >= group->queue_limit;
}

/* Wake one waiter (FIFO, head of slot_waiters) to let them push into the now-freed queue slot. */
static void task_group_fire_one_slot_waiter(async_task_group_t *group)
{
	if (zend_hash_num_elements(&group->slot_waiters) == 0) {
		return;
	}

	zend_async_trigger_event_t *trigger = NULL;
	ZEND_HASH_FOREACH_PTR(&group->slot_waiters, trigger) {
		break; /* take the first (FIFO head — HashTable preserves insertion order) */
	} ZEND_HASH_FOREACH_END();

	if (trigger != NULL) {
		trigger->trigger(trigger);
	}
}

/* Wake all waiters — used when group is sealed/cancelled/disposed so suspended
 * spawners rejoin do_spawn, observe the terminal state, and throw. */
static void task_group_fire_all_slot_waiters(async_task_group_t *group)
{
	if (zend_hash_num_elements(&group->slot_waiters) == 0) {
		return;
	}

	zend_async_trigger_event_t *trigger;
	ZEND_HASH_FOREACH_PTR(&group->slot_waiters, trigger) {
		trigger->trigger(trigger);
	} ZEND_HASH_FOREACH_END();
}

static void
task_group_spawn_coroutine(async_task_group_t *group, zend_fcall_t *fcall, zval *key, task_entry_t *pending_entry)
{
	/* Create coroutine in group's scope */
	async_coroutine_t *coroutine = (async_coroutine_t *) ZEND_ASYNC_SPAWN_WITH(&group->scope->scope);

	if (UNEXPECTED(coroutine == NULL || EG(exception))) {
		/* A pending entry keeps its call. */
		if (pending_entry == NULL) {
			zend_fcall_release(fcall);
		}

		return;
	}

	/* Transfer fcall ownership to coroutine */
	coroutine->coroutine.fcall = fcall;

	/* Transition entry: PENDING → RUNNING */
	if (pending_entry != NULL) {
		/* fcall ownership transferred to coroutine, clear pointer without releasing */
		pending_entry->fcall = NULL;
		pending_entry->state = TASK_STATE_RUNNING;
		pending_entry->coroutine = &coroutine->std;
		GC_ADDREF(&coroutine->std);

		ZEND_ASSERT(group->pending_count > 0);
		group->pending_count--;

		/* A queue slot just freed — wake one waiter (if any) so it can enqueue.
		 * Fire after counter decrement so the waker sees the freed slot. */
		task_group_fire_one_slot_waiter(group);
	} else {
		/* Direct spawn — create RUNNING entry in tasks */
		task_entry_t *entry = task_entry_new_running(&coroutine->std);
		zval ptr_zv;
		ZVAL_PTR(&ptr_zv, entry);

		if (Z_TYPE_P(key) == IS_STRING) {
			zend_hash_add_new(&group->tasks, Z_STR_P(key), &ptr_zv);
		} else {
			zend_hash_index_add_new(&group->tasks, Z_LVAL_P(key), &ptr_zv);
		}
	}

	/* Create extended callback with key */
	task_group_coroutine_callback_t *cb = ecalloc(1, sizeof(task_group_coroutine_callback_t));
	cb->base.base.ref_count = 0;
	cb->base.base.callback = task_group_on_coroutine_complete;
	cb->base.base.dispose = task_group_callback_dispose;
	cb->base.coroutine = NULL;
	cb->base.event = &coroutine->coroutine.event;
	cb->group = group;
	ZVAL_COPY(&cb->key, key);

	coroutine->coroutine.event.add_callback(&coroutine->coroutine.event, &cb->base.base);

	group->active_coroutines++;
	GC_ADDREF(&group->std);
}

/* Drain pending tasks using internal pointer */
static void task_group_drain(async_task_group_t *group)
{
	zval *zv;

	/* Group is being torn down — scope was cleared in the dtor.
	 * Pending entries will be freed by task_group_free_object. */
	if (group->scope == NULL) {
		return;
	}

	zend_hash_internal_pointer_reset(&group->tasks);

	while (task_group_has_slot(group)) {
		/* Scan forward to find next PENDING entry */
		bool found = false;
		while ((zv = zend_hash_get_current_data(&group->tasks)) != NULL) {
			if (task_is_pending(zv)) {
				found = true;
				break;
			}
			zend_hash_move_forward(&group->tasks);
		}

		if (!found) {
			break;
		}

		task_entry_t *entry = (task_entry_t *) Z_PTR_P(zv);

		zval key_zv;
		zend_hash_get_current_key_zval(&group->tasks, &key_zv);

		task_group_spawn_coroutine(group, entry->fcall, &key_zv, entry);
		zval_ptr_dtor(&key_zv);

		zend_hash_move_forward(&group->tasks);

		if (UNEXPECTED(EG(exception))) {
			break;
		}
	}
}

static void task_set_left_waiter_takes_error(async_task_group_t *group, const task_entry_t *entry, const zval *key)
{
	for (uint32_t i = 0; i < group->waiter_events_length; i++) {
		task_group_waiter_event_t *waiter = group->waiter_events[i];

		if (waiter->type != WAITER_TYPE_RACE || false == task_group_waiter_is_left(waiter)
				|| task_group_waiter_is_over(waiter)) {
			continue;
		}

		zend_object *error = entry->exception;
		GC_ADDREF(error);
		task_group_waiter_takes_error(group, waiter, entry->error_handled);
		task_group_waiter_event_remove(waiter);
		task_set_remove_entry_by_zval(group, key);
		ZEND_FUTURE_REJECT(&waiter->future, error);
		OBJ_RELEASE(error);
		return;
	}
}

static void task_group_on_coroutine_complete(zend_async_event_t *event,
											 zend_async_event_callback_t *callback,
											 void *result,
											 zend_object *exception)
{
	const task_group_coroutine_callback_t *group_callback = (task_group_coroutine_callback_t *) callback;
	async_task_group_t *group = group_callback->group;
	zval *slot;
	task_entry_t *old_entry;
	task_entry_t *failed_entry = NULL;

	/* Find the slot in tasks HashTable */
	if (Z_TYPE(group_callback->key) == IS_STRING) {
		slot = zend_hash_find(&group->tasks, Z_STR(group_callback->key));
	} else {
		slot = zend_hash_index_find(&group->tasks, Z_LVAL(group_callback->key));
	}

	if (UNEXPECTED(slot == NULL)) {
		goto done;
	}

	old_entry = (task_entry_t *) Z_PTR_P(slot);

	if (exception != NULL) {
		/* Mark exception as handled on the coroutine so it won't propagate */
		ZEND_ASYNC_EVENT_SET_EXCEPTION_HANDLED(event);

		/* Transition: RUNNING → ERROR */
		OBJ_RELEASE(old_entry->coroutine);
		old_entry->state = TASK_STATE_ERROR;
		old_entry->exception = exception;
		old_entry->error_handled = async_coroutine_is_told_to_end((zend_coroutine_t *) event)
				&& async_find_only_cancellation(exception) != NULL;
		failed_entry = old_entry;
		GC_ADDREF(exception);
	} else {
		/* Transition: RUNNING → success (replace IS_PTR with result zval) */
		const zval *result_zv = (zval *) result;
		zval result_copy;

		if (result_zv != NULL && Z_TYPE_P(result_zv) != IS_UNDEF) {
			ZVAL_COPY(&result_copy, result_zv);
		} else {
			ZVAL_NULL(&result_copy);
		}

		/* Release coroutine ref (added in task_entry_new_running), then free entry */
		OBJ_RELEASE(old_entry->coroutine);
		efree(old_entry);
		ZVAL_COPY_VALUE(slot, &result_copy);
	}

done:
	group->active_coroutines--;

	/* Drain pending tasks */
	task_group_drain(group);

	/* Notify waiter events based on type.
	 * Use waiter_notify_index for safe iteration — remove may shift vector. */
	const bool is_success = (exception == NULL);
	const zval *result_zval = (zval *) result;
	/* A TaskSet gives each task to one Future; in a TaskGroup all of them get it. */
	const bool is_task_set = ASYNC_TASK_GROUP_IS_TASK_SET(group);
	bool is_taken = false;

	group->waiter_notify_index = 0;
	while (group->waiter_notify_index < group->waiter_events_length) {
		task_group_waiter_event_t *waiter = group->waiter_events[group->waiter_notify_index];

		if (UNEXPECTED(task_group_waiter_is_over(waiter))) {
			task_group_waiter_event_remove(waiter);
			continue;
		}

		switch (waiter->type) {
			case WAITER_TYPE_RACE:
				if (is_taken || (is_task_set && task_group_waiter_is_left(waiter))) {
					group->waiter_notify_index++;
					continue;
				}

				is_taken = is_task_set;

				/* Resolve future with first completion (success or error) */
				task_group_waiter_event_remove(waiter); /* the index stays: another waiter has moved to it */

				if (is_success) {
					task_set_remove_entry_by_zval(group, &group_callback->key);
					ZEND_FUTURE_COMPLETE(&waiter->future, result_zval);
					continue;
				}

				if (failed_entry != NULL && task_group_waiter_takes_error(group, waiter, failed_entry->error_handled)) {
					failed_entry->error_handled = true;

					/* A TaskSet frees the entry here. */
					if (ASYNC_TASK_GROUP_IS_TASK_SET(group)) {
						failed_entry = NULL;
						task_set_remove_entry_by_zval(group, &group_callback->key);
					}
				}

				ZEND_FUTURE_REJECT(&waiter->future, exception);
				continue;

			case WAITER_TYPE_ANY:
				if (!is_success || is_taken || (is_task_set && task_group_waiter_is_left(waiter))) {
					group->waiter_notify_index++;
					continue; /* skip errors, wait for success */
				}

				is_taken = is_task_set;
				task_group_waiter_event_remove(waiter);
				task_set_remove_entry_by_zval(group, &group_callback->key);
				ZEND_FUTURE_COMPLETE(&waiter->future, result_zval);
				continue;

			case WAITER_TYPE_ALL:
			case WAITER_TYPE_ALL_IGNORE_ERRORS:
				/* Don't resolve per-task — wait for terminal state */
				group->waiter_notify_index++;
				continue;

			case WAITER_TYPE_ITERATOR:
				group->waiter_notify_index++;
				ZEND_ASYNC_CALLBACKS_NOTIFY(&waiter->event, result, NULL);
				continue;
		}
	}

	/* A TaskSet gives each error once: with nobody else to take it, a Future that is not awaited any more does,
	 * and warns if nobody comes back. A result stays in the set instead, there is no warning for it. */
	if (is_task_set && failed_entry != NULL && false == is_taken) {
		task_set_left_waiter_takes_error(group, failed_entry, &group_callback->key);
	}

	/* Check terminal state */
	task_group_try_complete(group);

	/* Release group reference (added in spawn_coroutine). The task has finished, and destructors of the results may wait. */
	async_release_object(&group->std, NULL);
}

///////////////////////////////////////////////////////////
/// Helper: build results/errors arrays from unified tasks
///////////////////////////////////////////////////////////

static HashTable *task_group_collect_results(const async_task_group_t *group)
{
	HashTable *ht = zend_new_array(zend_hash_num_elements(&group->tasks));
	zval *zv;
	zend_string *str_key;
	zend_ulong num_key;

	ZEND_HASH_FOREACH_KEY_VAL(&group->tasks, num_key, str_key, zv)
	{
		if (task_is_completed(zv)) {
			zval copy;
			ZVAL_COPY(&copy, zv);
			if (str_key != NULL) {
				zend_hash_add_new(ht, str_key, &copy);
			} else {
				zend_hash_index_add_new(ht, num_key, &copy);
			}
		}
	}
	ZEND_HASH_FOREACH_END();

	return ht;
}

static bool task_group_has_errors(const async_task_group_t *group)
{
	zval *zv;
	ZEND_HASH_FOREACH_VAL(&group->tasks, zv)
	{
		if (task_is_error(zv)) {
			return true;
		}
	}
	ZEND_HASH_FOREACH_END();
	return false;
}

/* Whether the Future takes over an error. One whose await() ended early, by a timeout for example, leaves it with
 * the group. A TaskSet gives each error once, so its Future takes it all the same, and warns if nobody comes back. */
static bool
task_group_waiter_takes_error(const async_task_group_t *group, task_group_waiter_event_t *waiter, const bool is_handled)
{
	if (false == async_future_is_abandoned(&waiter->future)) {
		return true;
	}

	const bool is_task_set = ASYNC_TASK_GROUP_IS_TASK_SET(group);

	/* Reported by the group, or known to the script: the Future has nothing to warn about. */
	if (false == is_task_set || is_handled) {
		ZEND_FUTURE_SET_IGNORED(&waiter->future);
	} else {
		waiter->event.flags &= ~ASYNC_FUTURE_F_NOT_NEEDED;
	}

	return is_task_set;
}

/* The script has completed the Future itself, by Future::cancel(): it takes nothing from the group. */
static bool task_group_waiter_is_over(const task_group_waiter_event_t *waiter)
{
	return waiter->type != WAITER_TYPE_ITERATOR && ZEND_FUTURE_IS_COMPLETED(&waiter->future);
}

/* Rejects with all errors of the group in one CompositeException. */
static void task_group_waiter_reject_all(async_task_group_t *group, task_group_waiter_event_t *waiter)
{
	zend_object *composite = async_new_composite_exception();
	bool is_handled = true;
	zval *zv;

	ZEND_HASH_FOREACH_VAL(&group->tasks, zv)
	{
		if (task_is_error(zv)) {
			const task_entry_t *entry = (task_entry_t *) Z_PTR_P(zv);
			is_handled = is_handled && entry->error_handled;
			async_composite_exception_add_exception(composite, entry->exception, false);
		}
	}
	ZEND_HASH_FOREACH_END();

	if (task_group_waiter_takes_error(group, waiter, is_handled)) {
		task_group_mark_errors_handled(group);
	}

	ZEND_FUTURE_REJECT(&waiter->future, composite);
	OBJ_RELEASE(composite);
}

static HashTable *task_group_collect_errors(const async_task_group_t *group)
{
	HashTable *ht = zend_new_array(4);
	zval *zv;
	zend_string *str_key;
	zend_ulong num_key;

	ZEND_HASH_FOREACH_KEY_VAL(&group->tasks, num_key, str_key, zv)
	{
		if (task_is_error(zv)) {
			zval err;
			ZVAL_OBJ_COPY(&err, ((task_entry_t *) Z_PTR_P(zv))->exception);
			if (str_key != NULL) {
				zend_hash_add_new(ht, str_key, &err);
			} else {
				zend_hash_index_add_new(ht, num_key, &err);
			}
		}
	}
	ZEND_HASH_FOREACH_END();

	return ht;
}

///////////////////////////////////////////////////////////
/// Iterator
///////////////////////////////////////////////////////////

static void task_group_iterator_dtor(zend_object_iterator *iter)
{
	task_group_iterator_t *iterator = (task_group_iterator_t *) iter;
	zval_ptr_dtor(&iterator->current);
	zval_ptr_dtor(&iterator->current_key);
	zval_ptr_dtor(&iter->data);
}

static zend_result task_group_iterator_valid(zend_object_iterator *iter)
{
	return ((task_group_iterator_t *) iter)->valid ? SUCCESS : FAILURE;
}

static zval *task_group_iterator_get_current_data(zend_object_iterator *iter)
{
	task_group_iterator_t *iterator = (task_group_iterator_t *) iter;

	/* An error is given to the script here, not when the iterator moves to it: iterate() moves one ahead. */
	const zval *slot = Z_TYPE(iterator->current_key) == IS_STRING
			? zend_hash_find(&iterator->group->tasks, Z_STR(iterator->current_key))
			: zend_hash_index_find(&iterator->group->tasks, Z_LVAL(iterator->current_key));

	if (slot != NULL && task_is_error(slot)) {
		((task_entry_t *) Z_PTR_P(slot))->error_handled = true;
	}

	return &iterator->current;
}

static void task_group_iterator_get_current_key(zend_object_iterator *iter, zval *key)
{
	task_group_iterator_t *iterator = (task_group_iterator_t *) iter;
	ZVAL_COPY(key, &iterator->current_key);
}

static void
task_group_iterator_set_current(task_group_iterator_t *iterator, zval *key, zval *result, zend_object *error)
{
	zval_ptr_dtor(&iterator->current);
	zval_ptr_dtor(&iterator->current_key);

	/* Build [result, error] array */
	zval pair;
	array_init_size(&pair, 2);

	if (result != NULL) {
		Z_TRY_ADDREF_P(result);
		zend_hash_next_index_insert(Z_ARRVAL(pair), result);
	} else {
		zval null_zv;
		ZVAL_NULL(&null_zv);
		zend_hash_next_index_insert(Z_ARRVAL(pair), &null_zv);
	}

	if (error != NULL) {
		zval err_zv;
		ZVAL_OBJ_COPY(&err_zv, error);
		zend_hash_next_index_insert(Z_ARRVAL(pair), &err_zv);
	} else {
		zval null_zv;
		ZVAL_NULL(&null_zv);
		zend_hash_next_index_insert(Z_ARRVAL(pair), &null_zv);
	}

	ZVAL_COPY_VALUE(&iterator->current, &pair);
	ZVAL_COPY(&iterator->current_key, key);
	iterator->position++;
}

static void task_group_iterator_move_forward(zend_object_iterator *iter)
{
	task_group_iterator_t *iterator = (task_group_iterator_t *) iter;
	async_task_group_t *group = iterator->group;
	uint32_t idx;
	zval *zv;
	zend_string *str_key;
	zend_ulong num_key;
	zend_coroutine_t *current;

retry:
	/* Walk tasks in spawn order, starting from current position */
	idx = 0;

	ZEND_HASH_FOREACH_KEY_VAL(&group->tasks, num_key, str_key, zv)
	{
		if (idx < iterator->position) {
			idx++;
			continue;
		}

		/* Found our position — check if settled */
		if (task_is_completed(zv)) {
			zval key_zv;
			if (str_key != NULL) {
				ZVAL_STR_COPY(&key_zv, str_key);
			} else {
				ZVAL_LONG(&key_zv, num_key);
			}
			task_group_iterator_set_current(iterator, &key_zv, zv, NULL);
			zval_ptr_dtor(&key_zv);
			if (ASYNC_TASK_GROUP_IS_TASK_SET(group)) {
				task_set_remove_entry(group, str_key, num_key);
				iterator->position--;
			}
			iterator->valid = true;
			return;
		}

		if (task_is_error(zv)) {
			task_entry_t *entry = (task_entry_t *) Z_PTR_P(zv);
			zval key_zv;
			if (str_key != NULL) {
				ZVAL_STR_COPY(&key_zv, str_key);
			} else {
				ZVAL_LONG(&key_zv, num_key);
			}
			task_group_iterator_set_current(iterator, &key_zv, NULL, entry->exception);
			zval_ptr_dtor(&key_zv);
			if (ASYNC_TASK_GROUP_IS_TASK_SET(group)) {
				task_set_remove_entry(group, str_key, num_key);
				iterator->position--;
			}
			iterator->valid = true;
			return;
		}

		/* PENDING or RUNNING — need to wait */
		break;
	}
	ZEND_HASH_FOREACH_END();

	/* Check termination: past all elements */
	if (iterator->position >= zend_hash_num_elements(&group->tasks)) {
		if (ASYNC_TASK_GROUP_IS_SEALED(group) && group->active_coroutines == 0 && !task_group_has_pending(group)) {
			iterator->valid = false;
			return;
		}
	}

	/* Async — suspend and wait for next result */
	current = (zend_coroutine_t *) ZEND_ASYNC_CURRENT_COROUTINE;

	if (UNEXPECTED(current == NULL)) {
		async_throw_error("TaskGroup iterator can only be used inside a coroutine");
		iterator->valid = false;
		return;
	}

	ZEND_ASYNC_WAKER_NEW(current);

	if (UNEXPECTED(EG(exception))) {
		iterator->valid = false;
		return;
	}

	{
		task_group_waiter_event_t *waiter = task_group_waiter_iterator_new(group);

		zend_async_resume_when(current, &waiter->event, true, zend_async_waker_callback_resolve, NULL);

		if (UNEXPECTED(EG(exception))) {
			zend_async_waker_clean(current);
			iterator->valid = false;
			return;
		}

		ZEND_ASYNC_SUSPEND();
		zend_async_waker_clean(current);
	}

	if (UNEXPECTED(EG(exception))) {
		iterator->valid = false;
		return;
	}

	goto retry;
}

static void task_group_iterator_rewind(zend_object_iterator *iter)
{
	task_group_iterator_t *iterator = (task_group_iterator_t *) iter;
	if (!iterator->started) {
		iterator->started = true;
		task_group_iterator_move_forward(iter);
	}
}

static const zend_object_iterator_funcs task_group_iterator_funcs = {
	.dtor = task_group_iterator_dtor,
	.valid = task_group_iterator_valid,
	.get_current_data = task_group_iterator_get_current_data,
	.get_current_key = task_group_iterator_get_current_key,
	.move_forward = task_group_iterator_move_forward,
	.rewind = task_group_iterator_rewind,
};

void async_task_group_iterator_item_dropped(const zend_object_iterator *iter, const zval *item)
{
	if (iter->funcs != &task_group_iterator_funcs || Z_TYPE_P(item) != IS_ARRAY) {
		return;
	}

	const zval *error = zend_hash_index_find(Z_ARRVAL_P(item), 1);
	zval *zv;

	ZEND_HASH_FOREACH_VAL(&((const task_group_iterator_t *) iter)->group->tasks, zv)
	{
		if (task_is_error(zv) && Z_TYPE_P(error) == IS_OBJECT && ((task_entry_t *) Z_PTR_P(zv))->exception == Z_OBJ_P(error)) {
			((task_entry_t *) Z_PTR_P(zv))->error_handled = false;
		}
	}
	ZEND_HASH_FOREACH_END();
}

static zend_object_iterator *task_group_get_iterator(zend_class_entry *ce, zval *object, int by_ref)
{
	if (UNEXPECTED(by_ref)) {
		zend_throw_error(NULL, "Cannot iterate TaskGroup by reference");
		return NULL;
	}

	task_group_iterator_t *iterator = ecalloc(1, sizeof(task_group_iterator_t));
	zend_iterator_init(&iterator->it);

	iterator->it.funcs = &task_group_iterator_funcs;
	ZVAL_COPY(&iterator->it.data, object);
	iterator->group = ASYNC_TASK_GROUP_FROM_OBJ(Z_OBJ_P(object));
	ZVAL_UNDEF(&iterator->current);
	ZVAL_UNDEF(&iterator->current_key);
	iterator->position = 0;
	iterator->valid = true;
	iterator->started = false;

	/* A loop over a group that has ended answers for all its errors, also when it is left early. */
	if (task_group_all_settled(iterator->group) && false == task_group_has_pending(iterator->group)) {
		task_group_mark_errors_handled(iterator->group);
	}

	return &iterator->it;
}

///////////////////////////////////////////////////////////
/// API
///////////////////////////////////////////////////////////

zend_async_group_t *async_new_group(uint32_t concurrency, uint32_t queue_limit, zend_object *scope_obj)
{
	zval zv;
	object_init_ex(&zv, async_ce_task_group);

	if (UNEXPECTED(EG(exception))) {
		zval_ptr_dtor(&zv);
		return NULL;
	}

	async_task_group_t *group = ASYNC_TASK_GROUP_FROM_OBJ(Z_OBJ(zv));
	group->concurrency = concurrency;
	group->queue_limit = queue_limit;

	if (scope_obj != NULL) {
		const async_scope_object_t *scope_object = (async_scope_object_t *) scope_obj;
		if (UNEXPECTED(scope_object->scope == NULL)) {
			async_throw_error("Cannot use a disposed Scope for TaskGroup");
			zval_ptr_dtor(&zv);
			return NULL;
		}
		/* Hold a ref to the external Scope object: keeps scope_object != NULL so
		 * scope_can_be_disposed() won't free it while we hold group->scope. */
		GC_ADDREF(scope_obj);
		group->scope_object = scope_obj;
		ZEND_ASYNC_EVENT_ADD_REF(&scope_object->scope->scope.event);
		group->scope = scope_object->scope;
		group->scope->borrowers++;
	} else {
		zend_async_scope_t *child_scope = async_new_scope(ZEND_ASYNC_CURRENT_SCOPE, false);

		if (UNEXPECTED(child_scope == NULL)) {
			async_throw_error("Failed to create child scope for TaskGroup");
			zval_ptr_dtor(&zv);
			return NULL;
		}

		/* Pin this owned scope: parent-cascade disposal must not free it
		 * while we still hold group->scope. Released in task_group dtor. */
		ZEND_ASYNC_SCOPE_SET_OWNER_PINNED(child_scope);
		ZEND_ASYNC_EVENT_ADD_REF(&child_scope->event);
		group->scope = (async_scope_t *) child_scope;
	}

	return (zend_async_group_t *) group;
}

///////////////////////////////////////////////////////////
/// PHP Methods
///////////////////////////////////////////////////////////

METHOD(__construct)
{
	zend_long concurrency = 0;
	zend_long queue_limit = 0;
	bool concurrency_is_null = true;
	bool queue_limit_is_null = true;
	zend_object *scope_obj = NULL;

	ZEND_PARSE_PARAMETERS_START(0, 3)
	Z_PARAM_OPTIONAL
	Z_PARAM_LONG_OR_NULL(concurrency, concurrency_is_null)
	Z_PARAM_LONG_OR_NULL(queue_limit, queue_limit_is_null)
	Z_PARAM_OBJ_OF_CLASS_OR_NULL(scope_obj, async_ce_scope)
	ZEND_PARSE_PARAMETERS_END();

	async_task_group_t *group = THIS_GROUP();

	if (UNEXPECTED(concurrency < 0 || concurrency > UINT32_MAX)) {
		zend_argument_value_error(1, "must be between 0 and %u", UINT32_MAX);
		RETURN_THROWS();
	}
	group->concurrency = (uint32_t) concurrency;

	if (UNEXPECTED(!queue_limit_is_null && (queue_limit < 0 || queue_limit > UINT32_MAX))) {
		zend_argument_value_error(2, "must be between 0 and %u", UINT32_MAX);
		RETURN_THROWS();
	}

	/* Default queue_limit: 2 * concurrency (gives a modest backpressure window).
	 * Unlimited concurrency (0) always spawns immediately, so queue_limit is moot.
	 * Explicit queue_limit = 0 opts into the legacy unbounded queue.
	 * Saturate on overflow instead of wrapping. */
	if (queue_limit_is_null) {
		if (group->concurrency == 0) {
			group->queue_limit = 0;
		} else if (group->concurrency > UINT32_MAX / 2) {
			group->queue_limit = UINT32_MAX;
		} else {
			group->queue_limit = group->concurrency * 2;
		}
	} else {
		group->queue_limit = (uint32_t) queue_limit;
	}

	if (scope_obj != NULL) {
		const async_scope_object_t *scope_object = (async_scope_object_t *) scope_obj;
		if (UNEXPECTED(scope_object->scope == NULL)) {
			async_throw_error("Cannot use a disposed Scope for TaskGroup");
			RETURN_THROWS();
		}
		/* Hold a ref to the external Scope object: keeps scope_object != NULL so
		 * scope_can_be_disposed() won't free it while we hold group->scope. */
		GC_ADDREF(scope_obj);
		group->scope_object = scope_obj;
		ZEND_ASYNC_EVENT_ADD_REF(&scope_object->scope->scope.event);
		group->scope = scope_object->scope;
		group->scope->borrowers++;
	} else {
		zend_async_scope_t *child_scope = async_new_scope(ZEND_ASYNC_CURRENT_SCOPE, false);

		if (UNEXPECTED(child_scope == NULL)) {
			async_throw_error("Failed to create child scope for TaskGroup");
			RETURN_THROWS();
		}

		/* Pin this owned scope: parent-cascade disposal must not free it
		 * while we still hold group->scope. Released in task_group dtor. */
		ZEND_ASYNC_SCOPE_SET_OWNER_PINNED(child_scope);
		ZEND_ASYNC_EVENT_ADD_REF(&child_scope->event);
		group->scope = (async_scope_t *) child_scope;
	}
}

/* Internal spawn implementation shared by spawn() and spawnWithKey() */
static void task_group_do_spawn(async_task_group_t *group,
								zval *key_zv,
								zend_fcall_info *fci,
								zend_fcall_info_cache *fcc,
								zval *args,
								int args_count,
								HashTable *named_args)
{
	if (UNEXPECTED(group->scope == NULL)) {
		async_throw_error("Cannot spawn tasks on a destroyed TaskGroup");
		return;
	}

	/* Check sealed/completed */
	if (UNEXPECTED(ASYNC_TASK_GROUP_IS_SEALED(group))) {
		async_throw_error("Cannot spawn tasks on a closed TaskGroup");
		return;
	}

	if (UNEXPECTED(ASYNC_TASK_GROUP_IS_COMPLETED(group))) {
		async_throw_error("Cannot spawn tasks on a completed TaskGroup");
		return;
	}

	/* Check duplicate key */
	bool duplicate;
	if (Z_TYPE_P(key_zv) == IS_STRING) {
		duplicate = zend_hash_exists(&group->tasks, Z_STR_P(key_zv));
	} else {
		duplicate = zend_hash_index_exists(&group->tasks, Z_LVAL_P(key_zv));
	}

	if (UNEXPECTED(duplicate)) {
		if (Z_TYPE_P(key_zv) == IS_STRING) {
			async_throw_error("Duplicate key \"%s\" in TaskGroup", ZSTR_VAL(Z_STR_P(key_zv)));
		} else {
			async_throw_error("Duplicate key " ZEND_LONG_FMT " in TaskGroup", Z_LVAL_P(key_zv));
		}
		return;
	}

	/* Backpressure: suspend caller while the queue is full.
	 * Only applies when concurrency is set (otherwise spawn is always immediate),
	 * and only when the concurrency slots are also exhausted (pending_count can only
	 * grow past queue_limit after has_slot() returns false). */
	while (!task_group_has_slot(group) && task_group_queue_is_full(group)) {
		zend_async_trigger_event_t *trigger = ZEND_ASYNC_NEW_TRIGGER_EVENT();
		zend_hash_index_update_ptr(&group->slot_waiters, (zend_ulong)(uintptr_t) trigger, trigger);

		zend_async_resume_when(ZEND_ASYNC_CURRENT_COROUTINE,
			&trigger->base, false, zend_async_waker_callback_resolve, NULL);
		ZEND_ASYNC_SUSPEND();
		ZEND_ASYNC_WAKER_DESTROY(ZEND_ASYNC_CURRENT_COROUTINE);

		zend_hash_index_del(&group->slot_waiters, (zend_ulong)(uintptr_t) trigger);
		trigger->base.dispose(&trigger->base);

		if (UNEXPECTED(EG(exception))) {
			return;
		}

		/* Re-check terminal state after resume — group may have been sealed/completed. */
		if (UNEXPECTED(ASYNC_TASK_GROUP_IS_SEALED(group))) {
			async_throw_error("Cannot spawn tasks on a closed TaskGroup");
			return;
		}
		if (UNEXPECTED(ASYNC_TASK_GROUP_IS_COMPLETED(group))) {
			async_throw_error("Cannot spawn tasks on a completed TaskGroup");
			return;
		}
	}

	/* Build zend_fcall_t */
	ZEND_ASYNC_FCALL_DEFINE(fcall, (*fci), (*fcc), args, args_count, named_args);

	/* Spawn immediately or queue as pending */
	if (task_group_has_slot(group)) {
		task_group_spawn_coroutine(group, fcall, key_zv, NULL);
	} else {
		task_entry_t *entry = task_entry_new_pending(fcall);
		zval ptr_zv;
		ZVAL_PTR(&ptr_zv, entry);

		if (Z_TYPE_P(key_zv) == IS_STRING) {
			zend_hash_add_new(&group->tasks, Z_STR_P(key_zv), &ptr_zv);
		} else {
			zend_hash_index_add_new(&group->tasks, Z_LVAL_P(key_zv), &ptr_zv);
		}

		group->pending_count++;
	}
}

METHOD(spawn)
{
	zval *args = NULL;
	int args_count = 0;
	HashTable *named_args = NULL;
	zend_fcall_info fci;
	zend_fcall_info_cache fcc;

	ZEND_PARSE_PARAMETERS_START(1, -1)
	Z_PARAM_FUNC(fci, fcc)
	Z_PARAM_VARIADIC_WITH_NAMED(args, args_count, named_args)
	ZEND_PARSE_PARAMETERS_END();

	async_task_group_t *group = THIS_GROUP();

	zval key_zv;
	ZVAL_LONG(&key_zv, group->next_key++);

	task_group_do_spawn(group, &key_zv, &fci, &fcc, args, args_count, named_args);
}

METHOD(spawnWithKey)
{
	zval *key = NULL;
	zval *args = NULL;
	int args_count = 0;
	HashTable *named_args = NULL;
	zend_fcall_info fci;
	zend_fcall_info_cache fcc;

	ZEND_PARSE_PARAMETERS_START(2, -1)
	Z_PARAM_ZVAL(key)
	Z_PARAM_FUNC(fci, fcc)
	Z_PARAM_VARIADIC_WITH_NAMED(args, args_count, named_args)
	ZEND_PARSE_PARAMETERS_END();

	async_task_group_t *group = THIS_GROUP();

	zval key_zv;
	ZVAL_COPY(&key_zv, key);

	task_group_do_spawn(group, &key_zv, &fci, &fcc, args, args_count, named_args);
	zval_ptr_dtor(&key_zv);
}

METHOD(all)
{
	bool ignore_errors = false;

	ZEND_PARSE_PARAMETERS_START(0, 1)
	Z_PARAM_OPTIONAL
	Z_PARAM_BOOL(ignore_errors)
	ZEND_PARSE_PARAMETERS_END();

	async_task_group_t *group = THIS_GROUP();

	const task_group_waiter_type_t type = ignore_errors ? WAITER_TYPE_ALL_IGNORE_ERRORS : WAITER_TYPE_ALL;
	task_group_waiter_event_t *waiter = task_group_waiter_future_new(group, type);

	/* Already settled — resolve immediately */
	if (task_group_all_settled(group) && !task_group_has_pending(group)) {
		if (!ignore_errors && task_group_has_errors(group)) {
			task_group_waiter_reject_all(group, waiter);
		} else {
			HashTable *results = task_group_collect_results(group);
			zval results_zv;
			ZVAL_ARR(&results_zv, results);
			ZEND_FUTURE_COMPLETE(&waiter->future, &results_zv);
			zval_ptr_dtor(&results_zv);
		}

		task_set_remove_all_entries(group);
		/* Detach from the group's waiter vector now that we've resolved
		 * synchronously — otherwise task_group_free_object() would force a
		 * second dispose on the same waiter while the returned Future
		 * wrapper still holds its pointer, producing a use-after-free at
		 * shutdown. Mirrors the drain-path cleanup in task_group_drain(). */
		task_group_waiter_event_remove(waiter);
	}

	RETURN_OBJ(ZEND_ASYNC_NEW_FUTURE_OBJ(&waiter->future));
}

METHOD(race)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_task_group_t *group = THIS_GROUP();

	/* Empty group check */
	if (UNEXPECTED(zend_hash_num_elements(&group->tasks) == 0)) {
		async_throw_error("Cannot race on an empty TaskGroup");
		RETURN_THROWS();
	}

	task_group_waiter_event_t *waiter = task_group_waiter_future_new(group, WAITER_TYPE_RACE);

	/* Check already settled (first in spawn order) — resolve immediately */
	task_group_waiter_take_settled(group, waiter);

	RETURN_OBJ(ZEND_ASYNC_NEW_FUTURE_OBJ(&waiter->future));
}

METHOD(any)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_task_group_t *group = THIS_GROUP();

	/* Empty group check */
	if (UNEXPECTED(zend_hash_num_elements(&group->tasks) == 0)) {
		async_throw_error("Cannot call any() on an empty TaskGroup");
		RETURN_THROWS();
	}

	task_group_waiter_event_t *waiter = task_group_waiter_future_new(group, WAITER_TYPE_ANY);

	/* Check for first success — resolve immediately */
	zval *zv;
	zend_string *str_key;
	zend_ulong num_key;

	ZEND_HASH_FOREACH_KEY_VAL(&group->tasks, num_key, str_key, zv)
	{
		if (task_is_completed(zv)) {
			ZEND_FUTURE_COMPLETE(&waiter->future, zv);
			task_set_remove_entry(group, str_key, num_key);
			/* Detach: see explanation in METHOD(all). */
			task_group_waiter_event_remove(waiter);
			goto return_future;
		}
	}
	ZEND_HASH_FOREACH_END();

	/* All settled with errors only → reject immediately */
	if (task_group_all_settled(group) && !task_group_has_pending(group)) {
		task_group_waiter_reject_all(group, waiter);
		/* Detach: see explanation in METHOD(all). */
		task_group_waiter_event_remove(waiter);
	}

return_future:
	RETURN_OBJ(ZEND_ASYNC_NEW_FUTURE_OBJ(&waiter->future));
}

METHOD(getResults)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_task_group_t *group = THIS_GROUP();
	RETURN_ARR(task_group_collect_results(group));
}

METHOD(getErrors)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_task_group_t *group = THIS_GROUP();
	task_group_mark_errors_handled(group);
	RETURN_ARR(task_group_collect_errors(group));
}

METHOD(suppressErrors)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_task_group_t *group = THIS_GROUP();
	task_group_mark_errors_handled(group);
}

METHOD(cancel)
{
	zend_object *cancellation_obj = NULL;

	ZEND_PARSE_PARAMETERS_START(0, 1)
	Z_PARAM_OPTIONAL
	Z_PARAM_OBJ_OF_CLASS_OR_NULL(cancellation_obj, ZEND_ASYNC_GET_EXCEPTION_CE(ZEND_ASYNC_EXCEPTION_CANCELLATION))
	ZEND_PARSE_PARAMETERS_END();

	async_task_group_t *group = THIS_GROUP();

	/* A second cancellation would break off the cleanup of the tasks. */
	if (ASYNC_TASK_GROUP_IS_CANCELLED(group) || ASYNC_TASK_GROUP_IS_COMPLETED(group)) {
		return;
	}

	ASYNC_TASK_GROUP_SET_CANCELLED(group);
	ASYNC_TASK_GROUP_SET_SEALED(group);

	/* Wake all spawn() waiters — they will rejoin do_spawn and see SEALED → throw. */
	task_group_fire_all_slot_waiters(group);

	zend_object *exception;

	if (cancellation_obj != NULL) {
		exception = cancellation_obj;
		GC_ADDREF(exception);
	} else {
		exception = async_new_exception(async_ce_cancellation_exception, "TaskGroup cancelled");
	}

	/* Before the running tasks end: each of them would start a queued one. */
	uint32_t calls_count;
	zend_fcall_t **const calls = task_group_cancel_pending(group, exception, &calls_count);
	task_set_serve_waiters(group);

	/* Cancel running coroutines via scope.
	 * Note: CLOSED is NOT set here — coroutines may still be running.
	 * task_group_try_complete() will set CLOSED when all coroutines finish. */
	if (group->scope != NULL && false == group->scope->scope.try_to_dispose(&group->scope->scope)) {
		task_group_mark_scope_closed(group, group->scope);
		ZEND_ASYNC_SCOPE_CANCEL(
				&group->scope->scope, exception, false, ZEND_ASYNC_SCOPE_IS_DISPOSE_SAFELY(&group->scope->scope));
	}

	OBJ_RELEASE(exception);

	task_group_try_complete(group);

	/* Last: a destructor of an argument may wait, throw or use the group. */
	task_group_release_calls(calls, calls_count);
}

METHOD(close)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_task_group_t *group = THIS_GROUP();

	if (ASYNC_TASK_GROUP_IS_SEALED(group)) {
		return;
	}

	ASYNC_TASK_GROUP_SET_SEALED(group);

	/* Wake all spawn() waiters — they will rejoin do_spawn and see SEALED → throw. */
	task_group_fire_all_slot_waiters(group);

	task_group_try_complete(group);
}

METHOD(dispose)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_task_group_t *group = THIS_GROUP();

	if (group->scope != NULL && false == group->scope->scope.try_to_dispose(&group->scope->scope)) {
		zend_object *exception = async_new_exception(async_ce_cancellation_exception,
													 "Scope is being disposed due to TaskGroup disposal");

		task_group_mark_scope_closed(group, group->scope);
		ZEND_ASYNC_SCOPE_CANCEL(
				&group->scope->scope, exception, true, ZEND_ASYNC_SCOPE_IS_DISPOSE_SAFELY(&group->scope->scope));
	}

	/* The scope of an idle set is closed: nothing can be spawned for the Futures that wait. */
	if (group->active_coroutines == 0 && task_group_is_over(group)) {
		task_set_reject_waiters(group);
	}
}

METHOD(isFinished)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_task_group_t *group = THIS_GROUP();
	RETURN_BOOL(task_group_all_settled(group) && !task_group_has_pending(group));
}

METHOD(isClosed)
{
	ZEND_PARSE_PARAMETERS_NONE();

	const async_task_group_t *group = THIS_GROUP();
	RETURN_BOOL(ASYNC_TASK_GROUP_IS_SEALED(group));
}

METHOD(count)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_task_group_t *group = THIS_GROUP();
	RETURN_LONG(zend_hash_num_elements(&group->tasks));
}

METHOD(awaitCompletion)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_task_group_t *group = THIS_GROUP();

	if (UNEXPECTED(!ASYNC_TASK_GROUP_IS_SEALED(group))) {
		async_throw_error("TaskGroup must be closed before calling awaitCompletion()");
		RETURN_THROWS();
	}

	/* Already completed — return immediately */
	if (ASYNC_TASK_GROUP_IS_COMPLETED(group)) {
		return;
	}

retry:
	/* Check if all settled */
	if (task_group_all_settled(group) && !task_group_has_pending(group)) {
		return;
	}

	/* Suspend and wait */
	zend_coroutine_t *current = (zend_coroutine_t *) ZEND_ASYNC_CURRENT_COROUTINE;

	if (UNEXPECTED(current == NULL)) {
		async_throw_error("TaskGroup::awaitCompletion() can only be called inside a coroutine");
		RETURN_THROWS();
	}

	ZEND_ASYNC_WAKER_NEW(current);

	if (UNEXPECTED(EG(exception))) {
		RETURN_THROWS();
	}

	zend_async_resume_when(current, &group->event, false, zend_async_waker_callback_resolve, NULL);

	if (UNEXPECTED(EG(exception))) {
		zend_async_waker_clean(current);
		RETURN_THROWS();
	}

	ZEND_ASYNC_SUSPEND();
	zend_async_waker_clean(current);

	if (UNEXPECTED(EG(exception))) {
		RETURN_THROWS();
	}

	goto retry;
}

METHOD(finally)
{
	zval *callback;

	ZEND_PARSE_PARAMETERS_START(1, 1)
	Z_PARAM_ZVAL(callback)
	ZEND_PARSE_PARAMETERS_END();

	async_task_group_t *group = THIS_GROUP();

	/* If already completed — call immediately */
	if (ASYNC_TASK_GROUP_IS_COMPLETED(group)) {
		zval result;
		zval param;
		ZVAL_OBJ(&param, &group->std);

		if (UNEXPECTED(call_user_function(NULL, NULL, callback, &result, 1, &param) == FAILURE)) {
			async_throw_error("Failed to call finally handler on completed TaskGroup");
			zval_ptr_dtor(&result);
			RETURN_THROWS();
		}

		zval_ptr_dtor(&result);
		return;
	}

	/* Lazy init */
	if (group->finally_handlers == NULL) {
		group->finally_handlers = zend_new_array(0);
	}

	if (UNEXPECTED(zend_hash_next_index_insert(group->finally_handlers, callback) == NULL)) {
		async_throw_error("Failed to add finally handler to TaskGroup");
		RETURN_THROWS();
	}

	Z_TRY_ADDREF_P(callback);
}

METHOD(getIterator)
{
	ZEND_PARSE_PARAMETERS_NONE();

	/* getIterator is handled by get_iterator handler */
	zend_throw_error(NULL, "An object of class Async\\TaskGroup is not a traversable object in an invalid state");
}

///////////////////////////////////////////////////////////
/// Registration
///////////////////////////////////////////////////////////

void async_register_task_group_ce(void)
{
	async_ce_task_group = register_class_Async_TaskGroup(async_ce_awaitable, zend_ce_countable, zend_ce_aggregate);

	async_ce_task_group->create_object = task_group_create_object;
	async_ce_task_group->get_iterator = task_group_get_iterator;

	memcpy(&task_group_handlers, &std_object_handlers, sizeof(zend_object_handlers));
	task_group_handlers.offset = offsetof(async_task_group_t, std);
	task_group_handlers.get_gc = task_group_get_gc;
	task_group_handlers.dtor_obj = task_group_dtor_object;
	task_group_handlers.free_obj = task_group_free_object;
	task_group_handlers.clone_obj = NULL;
}

///////////////////////////////////////////////////////////
/// TaskSet registration (shares TaskGroup internals)
///////////////////////////////////////////////////////////

static zend_object *task_set_create_object(zend_class_entry *ce)
{
	zend_object *obj = task_group_create_object(ce);
	async_task_group_t *group = ASYNC_TASK_GROUP_FROM_OBJ(obj);
	ASYNC_TASK_GROUP_SET_TASK_SET(group);
	return obj;
}

void async_register_task_set_ce(void)
{
	async_ce_task_set = register_class_Async_TaskSet(async_ce_awaitable, zend_ce_countable, zend_ce_aggregate);

	async_ce_task_set->create_object = task_set_create_object;
	async_ce_task_set->get_iterator = task_group_get_iterator;

	memcpy(&task_set_handlers, &task_group_handlers, sizeof(zend_object_handlers));
}
