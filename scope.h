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
#ifndef SCOPE_H
#define SCOPE_H

#include "php_async.h"

PHP_ASYNC_API extern zend_class_entry *async_ce_scope;
PHP_ASYNC_API extern zend_class_entry *async_ce_scope_provider;
PHP_ASYNC_API extern zend_class_entry *async_ce_spawn_strategy;

#define ASYNC_SCOPE_MAX_RECURSION_DEPTH 64

typedef struct _async_scope_s async_scope_t;

typedef struct async_coroutines_vector_t
{
	uint32_t length;          /* current number of items      */
	uint32_t capacity;        /* allocated slots in the array */
	async_coroutine_t **data; /* dynamically allocated array	 */
} async_coroutines_vector_t;

/* For an object that may outlive a scope and must not keep it, a Thread for one. */
typedef struct _async_scope_weak_s async_scope_weak_t;

struct _async_scope_weak_s
{
	uint32_t ref_count;
	/* NULL once the scope is freed. */
	zend_async_scope_t *scope;
	/* The reference to the parent scope, NULL for a scope without one. */
	async_scope_weak_t *outer;
};

struct _async_scope_s
{
	zend_async_scope_t scope;
	async_coroutines_vector_t coroutines;
	uint32_t active_coroutines_count; /* Number of active (non-zombie) coroutines */
	uint32_t zombie_coroutines_count; /* Number of zombie coroutines */

	/* Spawned file and line number */
	zend_string *filename;
	uint32_t lineno;

	/* Exception handlers */
	zend_fcall_info *exception_fci;
	zend_fcall_info_cache *exception_fcc;
	zend_fcall_info *child_exception_fci;
	zend_fcall_info_cache *child_exception_fcc;

	/* Finally handlers array (zval callables) - lazy initialization */
	HashTable *finally_handlers;

	/* Timer of the last disposeAfterTimeout(), NULL while none runs. It holds
	 * no reference to the scope: the scope stops it when it runs empty or is
	 * freed, so a finished scope does not keep the event loop alive. */
	zend_async_event_t *dispose_timer;

	/* A timer of disposeAfterTimeout() fired, and scope_dispose() has not started the finally handlers since:
	 * the coroutine of the timer may still cancel the scope. Handlers started by a cancellation leave it set:
	 * their scope is closed or cancelled by then, and a further cancellation does not reach them. */
	bool dispose_timeout_fired;

	/* TaskGroups the scope is lent to and iterators that run finally handlers for it: both use the
	 * scope until they are destroyed, so it is not disposed before. A reference alone does not
	 * prevent that, each attempt to dispose takes one. */
	uint32_t borrowers;
	uint32_t finally_iterators;

	/* Cancelled again while its coroutines still end: the last one closes it and starts the
	 * finally handlers. */
	bool close_when_empty;

	/* The scope gave back the reference it starts with and lives only by those of others: a child scope put
	 * into it now would dispose it once more when it ends, and take one of them. */
	bool is_over;

	/* The weak reference to this scope, NULL until somebody asks for one. */
	async_scope_weak_t *weak;
};

typedef struct _async_scope_object_s
{
	union
	{
		/* PHP object handle. */
		zend_object std;

		struct
		{
			char _padding[sizeof(zend_object) - sizeof(zval)];
			async_scope_t *scope;
			bool is_cancelled; /* Indicates if the scope is cancelled */
		};
	};
} async_scope_object_t;

typedef struct
{
	zend_coroutine_event_callback_t callback;
	zend_fcall_info *error_fci;
	zend_fcall_info_cache *error_fci_cache;
} scope_coroutine_callback_t;

zend_async_scope_t *async_new_scope(zend_async_scope_t *parent_scope, const bool with_zend_object);
void async_register_scope_ce(void);

/* Check if coroutine belongs to this scope or any of its child scopes */
bool async_scope_contains_coroutine(async_scope_t *scope, zend_coroutine_t *coroutine, uint32_t depth);

bool async_event_is_scope(const zend_async_event_t *event);

/* C core of Scope::awaitAfterCancellation (see scope.c). */
void async_scope_await_after_cancellation(
		zend_async_scope_t *scope, zend_coroutine_t *awaiter,
		zend_fcall_info *error_fci, zend_fcall_info_cache *error_fci_cache,
		zend_async_event_t *cancellation);

/* Suspends `awaiter` until no coroutine is left in the scope tree, `cancellation` fires or
 * `timeout_ms` passes (0: no limit). Returns false when it did not wait: the scope is closed
 * or empty, `awaiter` belongs to it (an exception is thrown), or the suspend failed.
 * Terminates nothing. */
bool async_scope_await_empty(
		zend_async_scope_t *scope, zend_coroutine_t *awaiter,
		zend_fcall_info *error_fci, zend_fcall_info_cache *error_fci_cache,
		zend_async_event_t *cancellation, const zend_ulong timeout_ms);

/* The await of a cancelled scope behind the C API (ZEND_ASYNC_SCOPE_AWAIT_AFTER_CANCELLATION).
 * With a `cancellation` token it waits as Scope::awaitAfterCancellation() does. Without one
 * it drains: after each async.shutdown_grace it terminates what is left with
 * async_coroutine_terminate() (finally blocks skipped), and returns once the scope tree is
 * empty, the scope is closed or a wait fails. A cancellation the awaiter receives meanwhile
 * does not stop the drain and is rethrown at the end. A grace of 0 or less waits without
 * terminating. */
void async_scope_drain_after_cancellation(
		zend_async_scope_t *scope, zend_coroutine_t *awaiter,
		zend_fcall_info *error_fci, zend_fcall_info_cache *error_fci_cache,
		zend_async_event_t *cancellation);

void async_scope_notify_coroutine_finished(async_coroutine_t *coroutine);
/* Takes the coroutine out of its scope and nothing else: no handler runs, nobody is notified. */
void async_scope_forget_coroutine(async_coroutine_t *coroutine);

/* A weak reference to the scope and to those around it. The caller owns one count of it. */
async_scope_weak_t *async_scope_weak_get(zend_async_scope_t *scope);
void async_scope_weak_release(async_scope_weak_t *weak);

/* The scope itself, or, when it is gone or being disposed, a new one in its place: a child of the nearest
 * scope around it that is left, else of the main scope, else a scope without a parent. A new one goes with
 * its last coroutine; a caller that puts none there disposes it. NULL if it cannot be created.
 * Without a reference, taken before the first use of the scheduler, it is the main scope. */
zend_async_scope_t *async_scope_weak_resolve(const async_scope_weak_t *weak);

/* Record a request to close the scope: every coroutine now in its tree gets scope_closed.
 * ZEND_ASYNC_SCOPE_CLOSE() does it itself. A caller of ZEND_ASYNC_SCOPE_CANCEL() that passes its own
 * exception must call this first, unless it spreads a failure or does not own the scope: a zombie
 * without the flag keeps the process alive. */
void async_scope_mark_closed(zend_async_scope_t *scope);

/* Mark coroutine as zombie and update active count */
void async_scope_mark_coroutine_zombie(async_coroutine_t *coroutine);

#endif // SCOPE_H
