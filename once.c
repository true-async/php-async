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
#include "once.h"

#include "coroutine.h"
#include "exceptions.h"
#include "future.h"
#include "php_async.h"
#include "release.h"
#include "scheduler.h"
#include "scope.h"
#include "task_group.h"

static zend_always_inline zend_ulong once_wait_key(const zend_coroutine_t *coroutine)
{
	return (zend_ulong) (uintptr_t) coroutine;
}

static async_once_result_t once_suspend(zend_coroutine_t *coroutine, zend_async_once_t *once, async_once_wait_t *wait)
{
	if (once->ended == NULL) {
		zend_future_t *const future = async_new_future(false, 0);
		ZEND_FUTURE_SET_IGNORED(future);
		once->ended = &future->event;
	}

	zend_async_event_t *const ended = once->ended;
	ZEND_ASYNC_EVENT_ADD_REF(ended);
	ZEND_ASYNC_WAKER_NEW(coroutine);

	/* Set while a constant expression is evaluated, for this coroutine only. */
	zend_string *const filename = EG(filename_override);
	const zend_long lineno = EG(lineno_override);
	EG(filename_override) = NULL;
	EG(lineno_override) = -1;

	wait->coroutine = coroutine;
	wait->awaited = once;
	wait->is_cycle = false;
	zend_hash_index_add_new_ptr(&ASYNC_G(once_waits), once_wait_key(coroutine), wait);

	volatile bool bailed_out = false;

	zend_try
	{
		if (EXPECTED(EG(exception) == NULL)
			&& EXPECTED(zend_async_resume_when(coroutine, ended, false, zend_async_waker_callback_resolve, NULL))) {
			ZEND_ASYNC_SUSPEND();
		}
	}
	zend_catch
	{
		bailed_out = true;
	}
	zend_end_try();

	zend_hash_index_del(&ASYNC_G(once_waits), once_wait_key(coroutine));

	if (UNEXPECTED(bailed_out)) {
		zend_bailout();
	}

	EG(filename_override) = filename;
	EG(lineno_override) = lineno;

	ZEND_ASYNC_WAKER_DESTROY(coroutine);
	ZEND_ASYNC_EVENT_RELEASE(ended);

	if (UNEXPECTED(EG(exception) != NULL)) {
		return ASYNC_ONCE_REFUSED;
	}

	return UNEXPECTED(wait->is_cycle) ? ASYNC_ONCE_CYCLE : ASYNC_ONCE_ENDED;
}

async_once_result_t async_once_wait(zend_async_once_t *once, async_once_wait_t *wait)
{
	zend_coroutine_t *const coroutine = ZEND_ASYNC_CURRENT_COROUTINE;
	const zend_coroutine_t *const owner = async_once_coroutine(once);

	/* Whoever resumes a Fiber may be the one it would wait for. */
	if (coroutine == NULL || coroutine == owner || EG(exception) != NULL || false == async_can_wait()
		|| ZEND_COROUTINE_IS_FIBER(coroutine) || ZEND_COROUTINE_IS_FIBER(owner)) {
		return ASYNC_ONCE_REFUSED;
	}

	return once_suspend(coroutine, once, wait);
}

static bool once_wait_for_engine(zend_async_once_t *once)
{
	async_once_wait_t wait = { 0 };

	return async_once_wait(once, &wait) == ASYNC_ONCE_ENDED;
}

void async_once_end(zend_async_once_t *once)
{
	zend_future_t *const ended = (zend_future_t *) once->ended;

	if (EXPECTED(ended == NULL)) {
		return;
	}

	once->ended = NULL;

	/* With an exception of the work pending only the first one would be told. */
	async_exception_stash_t stash;
	async_exception_stash(&stash);

	zval nothing;
	ZVAL_NULL(&nothing);

	const bool was_in_scheduler_context = async_scheduler_notify_begin();
	ZEND_FUTURE_COMPLETE(ended, &nothing);
	async_scheduler_notify_end(was_in_scheduler_context);
	ZEND_ASYNC_EVENT_RELEASE(&ended->event);

	async_exception_unstash(&stash);
}

void async_once_startup(void)
{
	zend_async_once_wait_fn = once_wait_for_engine;
	zend_async_once_end_fn = async_once_end;
}

///////////////////////////////////////////////////////////
/// Cycles
///////////////////////////////////////////////////////////

static zend_always_inline async_once_wait_t *once_waiting(const zend_coroutine_t *coroutine)
{
	return zend_hash_index_find_ptr(&ASYNC_G(once_waits), once_wait_key(coroutine));
}

static zend_always_inline int once_wait_rank(const async_once_wait_t *wait)
{
	return wait->rank != NULL ? wait->rank(wait) : ASYNC_ONCE_RANK_BEARABLE;
}

/* The coroutines reached, each with the one that waits for it. */
typedef struct
{
	HashTable reached;
	const zend_coroutine_t *from;
} once_cycle_search_t;

static void search_add(const zend_coroutine_t *coroutine, void *arg)
{
	once_cycle_search_t *const search = arg;

	zend_hash_index_add_ptr(&search->reached, (zend_ulong) (uintptr_t) coroutine, (void *) search->from);
}

static void search_add_scope(once_cycle_search_t *search, const async_scope_t *scope)
{
	for (uint32_t i = 0; i < scope->coroutines.length; i++) {
		search_add(&scope->coroutines.data[i]->coroutine, search);
	}

	for (uint32_t i = 0; i < scope->scope.scopes.length; i++) {
		search_add_scope(search, (const async_scope_t *) scope->scope.scopes.data[i]);
	}
}

static void search_add_awaited(once_cycle_search_t *search, const zend_coroutine_t *coroutine)
{
	const zend_async_waker_t *const waker = coroutine->waker;

	/* One that is in the queue runs on. */
	if (waker == NULL || waker->status != ZEND_ASYNC_WAKER_WAITING) {
		return;
	}

	search->from = coroutine;

	const async_once_wait_t *const wait = once_waiting(coroutine);

	if (wait != NULL) {
		search_add(async_once_coroutine(wait->awaited), search);
		return;
	}

	const zend_async_waker_trigger_t *trigger;

	ZEND_HASH_FOREACH_PTR(&waker->events, trigger)
	{
		const zend_async_event_t *const event = trigger->event;

		if (async_event_is_coroutine(event)) {
			search_add((const zend_coroutine_t *) event, search);
		} else if (async_event_is_scope(event)) {
			search_add_scope(search, (const async_scope_t *) event);
		} else {
			async_task_group_each_running(event, search_add, search);
		}
	}
	ZEND_HASH_FOREACH_END();
}

/* The wait of the cycle through the coroutine that bears best to be ended, or NULL. */
static async_once_wait_t *once_find_cycle(const zend_coroutine_t *coroutine)
{
	const zend_ulong start = (zend_ulong) (uintptr_t) coroutine;
	once_cycle_search_t search;
	async_once_wait_t *found = NULL;

	zend_hash_init(&search.reached, 8, NULL, NULL, 0);
	search_add_awaited(&search, coroutine);

	/* The table grows meanwhile. */
	for (uint32_t i = 0; i < search.reached.nNumUsed; i++) {
		const zend_ulong reached = search.reached.arData[i].h;

		if (reached != start) {
			search_add_awaited(&search, (const zend_coroutine_t *) (uintptr_t) reached);
			continue;
		}

		const zend_coroutine_t *member = coroutine;

		do {
			member = zend_hash_index_find_ptr(&search.reached, (zend_ulong) (uintptr_t) member);
			async_once_wait_t *const wait = once_waiting(member);

			if (wait != NULL && (found == NULL || once_wait_rank(wait) > once_wait_rank(found))) {
				found = wait;
			}
		} while (member != coroutine);

		break;
	}

	zend_hash_destroy(&search.reached);

	return found;
}

static void once_wait_break(async_once_wait_t *wait)
{
	wait->is_cycle = true;
	ZEND_ASYNC_RESUME(wait->coroutine);
}

void async_once_break_cycles(zend_coroutine_t *coroutine)
{
	async_once_wait_t *wait;

	while (UNEXPECTED((wait = once_find_cycle(coroutine)) != NULL)) {
		once_wait_break(wait);
	}
}

bool async_once_break_deadlock(void)
{
	async_once_wait_t *found = NULL;
	async_once_wait_t *wait;

	ZEND_HASH_FOREACH_PTR(&ASYNC_G(once_waits), wait)
	{
		if (wait->coroutine->waker->status == ZEND_ASYNC_WAKER_WAITING
			&& (found == NULL || once_wait_rank(wait) > once_wait_rank(found))) {
			found = wait;
		}
	}
	ZEND_HASH_FOREACH_END();

	if (EXPECTED(found == NULL)) {
		return false;
	}

	once_wait_break(found);

	return true;
}
