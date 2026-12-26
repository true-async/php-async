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
#ifndef ASYNC_THREAD_POOL_H
#define ASYNC_THREAD_POOL_H

#include "php_async_api.h"
#include "future.h"
#include "thread.h"
#include "thread_channel.h"
#include <Zend/zend_async_API.h>

///////////////////////////////////////////////////////////
/// Thread pool (persistent memory, shared between threads)
///////////////////////////////////////////////////////////

typedef struct _async_thread_pool_s async_thread_pool_t;

struct _async_thread_pool_s {
	/* Base structure (must be first for casting) */
	zend_async_thread_pool_t base;

	/* Task channel (shared, persistent memory). Atomic: reload() swaps it on
	 * the owner thread while a bailing worker reads it cross-thread in
	 * thread_pool_close / thread_pool_drain_tasks. */
	zend_atomic_ptr task_channel;

	/* Optional bootloader: deep-copied closure to be executed once per worker
	 * on startup, before the task receive loop. The snapshot's `entry` slot
	 * holds the bootloader copy (the pool has no per-pool "entry" — each task
	 * brings its own snapshot). NULL when no bootloader was provided. */
	async_thread_snapshot_t *bootloader_snapshot;

	/* When true, each PHP-closure task runs inside its own coroutine in the
	 * worker's scheduler; completion is delivered via an event callback that
	 * resolves the future. When false, tasks run synchronously inline. */
	bool coroutine_mode;

	/* Max concurrent task coroutines per worker (0 = unlimited). Only
	 * meaningful in coroutine_mode. Total pool concurrency = workers ×
	 * concurrency. Worker blocks on a slot-trigger before each receive
	 * once its active count hits this limit. */
	int32_t concurrency;

	/* Set by cancel() before channel.close. Coroutine workers see it on
	 * wakeup and scope-cancel in-flight tasks; sync workers can't be
	 * preempted out of zend_call_function, so they ignore it. */
	zend_atomic_int cancel_requested;

	/* Workers that entered thread_pool_worker_handler and have not returned
	 * from it. Incremented on the spawning thread before the new thread can
	 * run and decremented by the worker itself just before it returns, so this
	 * count is never larger than the number of threads able to serve a task.
	 * Atomic because PHP-land reads it while workers exit on other threads.
	 * base.worker_count keeps the constructed cohort size and the length of
	 * base.workers; the two disagree once a worker dies. */
	zend_atomic_int live_workers;

	/* Bootloader-failure message (persistent), set once by the first worker
	 * whose bootloader fails, before it closes the channel. A submit() that
	 * loses the race against the close reports THIS real reason instead of a
	 * generic closed-pool error. Set under rotation_mutex. */
	char *bootloader_error;

	/* What the bootloader failed with (transferred), set and guarded like bootloader_error. A task of
	 * submit_internal() that comes after the close gets it, as a task drained at the close does. */
	zval bootloader_exception;

	/* Those of live_workers that receive from task_channel, the only ones a new
	 * task can reach: not the workers a reload() is retiring. */
	zend_atomic_int cohort_workers;

	/* Guards the fields below up to next_workers, replacing task_channel, and
	 * changes of live_workers and cohort_workers.
	 * Nothing that can throw or suspend runs under it: a bailout would leave it locked. */
#ifdef ZTS
	MUTEX_T rotation_mutex;
#endif

	/* Active-rotation pair, NULL outside a rotation, read by exiting workers:
	 * notify is the exit-token channel, reload_old the cohort channel that
	 * rotation retired. A worker sends a token only when its captured channel ==
	 * reload_old (identity gate), so replacements and stragglers never miscount.
	 * They hold the references of reload(), for the pool to release when a fatal
	 * error cuts reload() off. */
	async_thread_channel_t *reload_notify;
	async_thread_channel_t *reload_old;

	/* A reload() is at work: workers are to come, so none that leaves is the last. */
	bool rotating;

	/* While reload() tries the bootloader: the channel that is to replace
	 * task_channel, and the live workers bound to it. The pool releases it like
	 * the pair above. */
	async_thread_channel_t *next_channel;
	int32_t next_workers;

	/* Owner-thread-only rotation bookkeeping: overlapping reload() calls queue
	 * on reload_waiters and coalesce via the counters (one follow-up rotation
	 * satisfies every caller that entered during the active one). */
	bool reload_in_progress;
	uint64_t rotations_started;
	uint64_t rotations_completed;
	HashTable reload_waiters;
};

///////////////////////////////////////////////////////////
/// PHP object wrapper (emalloc, per-thread)
///////////////////////////////////////////////////////////

typedef struct _thread_pool_object_s {
	async_thread_pool_t *pool;     /* pemalloc'd, shared */
	zend_object std;               /* must be last */
} thread_pool_object_t;

/* Class entries */
extern zend_class_entry *async_ce_thread_pool;
extern zend_class_entry *async_ce_thread_pool_exception;

/* Convert zend_object to thread_pool_object_t */
#define ASYNC_THREAD_POOL_FROM_OBJ(obj) \
	((thread_pool_object_t *)((char *)(obj) - offsetof(thread_pool_object_t, std)))

/* Factory — matches `zend_async_new_thread_pool_t`. Registered with
 * `zend_async_thread_pool_register` and invoked from PHP `__construct`.
 * `bootloader` may be NULL; `coroutine_mode`=false uses the basic
 * synchronous-task path; `concurrency`=0 means unlimited (only used
 * in coroutine mode). See ZEND_ASYNC_NEW_THREAD_POOL macro. */
zend_async_thread_pool_t *async_thread_pool_create(
	int32_t worker_count, int32_t queue_size, const zend_fcall_t *bootloader,
	bool coroutine_mode, int32_t concurrency);

/* Registration function */
void async_register_thread_pool_ce(void);

#endif /* ASYNC_THREAD_POOL_H */
