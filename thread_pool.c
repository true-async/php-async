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

#include "thread_pool.h"
#include "thread_pool_arginfo.h"
#include "thread.h"
#include "async_API.h"
#include "exceptions.h"
#include "php_async.h"
#include "scheduler.h"
#include "scope.h"
#include "thread_channel.h"
#include "future.h"
#include "zend_common.h"
#include "zend_interfaces.h"
#include "zend_exceptions.h"
#include "zend_closures.h"

zend_class_entry *async_ce_thread_pool = NULL;
zend_class_entry *async_ce_thread_pool_exception = NULL;

static zend_object_handlers thread_pool_handlers;

#define METHOD(name) PHP_METHOD(Async_ThreadPool, name)
#define THIS_POOL() (ASYNC_THREAD_POOL_FROM_OBJ(Z_OBJ_P(ZEND_THIS))->pool)

/* How often a retiring worker that waits for a task to end checks for cancel(), in ms. */
#define POOL_RETIRE_CANCEL_CHECK_MS 100

///////////////////////////////////////////////////////////
/// Pool refcount
///////////////////////////////////////////////////////////

static void thread_pool_destroy(async_thread_pool_t *pool);
static void thread_pool_close(async_thread_pool_t *pool);
static void thread_pool_close_cohort(
	async_thread_pool_t *pool, async_thread_channel_t *cohort, zend_object *reason, bool boot_failed);
static void thread_pool_drain_tasks(async_thread_pool_t *pool, bool reject, zend_object *reject_with);
static void thread_pool_drain_channel(
	async_thread_pool_t *pool, async_thread_channel_t *ch, bool reject, zend_object *reject_with);

typedef struct _pool_worker_cancel_s pool_worker_cancel_t;
typedef struct _pool_task_ctx_s pool_task_ctx_t;

/* What became of a task the worker took off the channel. CANCELLED means the
 * consumer asked for it before the coroutine existed: nothing ran, and the
 * caller settles the task itself. */
typedef enum {
	POOL_TASK_SPAWNED,
	POOL_TASK_SPAWN_FAILED,
	POOL_TASK_CANCELLED
} pool_task_spawn_t;

static pool_task_spawn_t thread_pool_spawn_task_coroutine(
	async_thread_pool_t *pool, zend_async_scope_t *pool_scope,
	zval *callable,
	zend_fcall_info *fci, zend_fcall_info_cache *fcc,
	zval *params, uint32_t param_count,
	async_thread_snapshot_t *snapshot, zend_future_shared_state_t *state,
	int32_t *active_count, zend_async_trigger_event_t *slot_event,
	pool_worker_cancel_t *cancel);
static pool_worker_cancel_t *pool_worker_cancel_create(void);
static void pool_worker_cancel_destroy(pool_worker_cancel_t *cancel);
static pool_task_ctx_t *pool_worker_detach_tasks(pool_worker_cancel_t *cancel);
static void pool_worker_fail_tasks(pool_task_ctx_t *tasks, zend_object *reason);
/* `entry` is the coroutine serving the state, or POOL_TASK_PREPARING while it
 * does not exist yet. Tracking and binding go together, so that "listed here"
 * and "bound to this worker" stay the same statement. */
static bool pool_worker_cancel_track(
	pool_worker_cancel_t *cancel, zend_future_shared_state_t *state, void *entry);
static void pool_worker_cancel_forget(
	pool_worker_cancel_t *cancel, zend_future_shared_state_t *state);

///////////////////////////////////////////////////////////
/// Worker entry — C handler called inside spawned thread
///////////////////////////////////////////////////////////

/**
 * @brief Worker loop — receives tasks from channel, executes, completes.
 *
 * ctx = async_thread_pool_t* (shared pool).
 *
 * Each task is a 4-element array:
 *   [0] kind        — TASK_KIND_CLOSURE | TASK_KIND_INTERNAL (long)
 *   [1] payload_a   — closure: snapshot_ptr ; internal: handler_ptr
 *   [2] payload_b   — closure: args_array   ; internal: ctx_ptr
 *   [3] state_ptr   — shared future state (long)
 *
 * The discriminator lets the worker dispatch either to the PHP-closure
 * code path (snapshot + zend_call_function) or to a C-handler call
 * (handler(event, ctx)) without changing the channel transport.
 */
#define TASK_SLOT_KIND      0
#define TASK_SLOT_PAYLOAD_A 1
#define TASK_SLOT_PAYLOAD_B 2
#define TASK_SLOT_STATE     3
#define TASK_KIND_CLOSURE   0
#define TASK_KIND_INTERNAL  1

static zend_function worker_root_function = { ZEND_INTERNAL_FUNCTION };

/* Build a ThreadTransferException carrying the current bailout's message.
 * Used when the worker observed a graceful exit()/die() (unwind-exit token) or a
 * fatal-error bailout: the pool delivers this to awaiters instead of re-raising
 * zend_bailout() or passing the token to reject() — either crashes the worker
 * fiber, which can't transfer a non-throwable exit token. */
static zend_object *thread_pool_bailout_exception(void)
{
	/* The last error message belongs to some earlier error, not to an exit(). */
	if (ASYNC_G(exit_called)) {
		return async_new_exception(async_ce_thread_transfer_exception, "ThreadPool worker terminated via exit()");
	}

	const zend_string *msg = PG(last_error_message);
	return async_new_exception(async_ce_thread_transfer_exception, "%s",
		msg != NULL ? ZSTR_VAL(msg)
		            : "ThreadPool worker terminated via exit() or a fatal error");
}

/* Build a clean ThreadTransferException carrying another exception's message.
 * Used for errors thrown deep in the cross-thread transfer machinery (e.g.
 * "Cannot load transferred object"): that Error's full object graph — its
 * backtrace reaches into worker-local load state — can crash the awaiter when
 * deep-copied to the parent thread, so we re-ship only its message text. The
 * copy happens inside async_new_exception while `src` is still alive. */
static zend_object *thread_pool_wrap_transfer_error(zend_object *src)
{
	zval rv;
	const zval *msg = zend_read_property_ex(src->ce, src, ZSTR_KNOWN(ZEND_STR_MESSAGE), 1, &rv);
	return async_new_exception(async_ce_thread_transfer_exception, "%s",
		(msg != NULL && Z_TYPE_P(msg) == IS_STRING) ? Z_STRVAL_P(msg) : "thread transfer failed");
}

/* Report the bootloader's uncaught exception through this worker's own error
 * stream — display_errors and error_log, the same route an uncaught exception
 * takes in any other request — and consume EG(exception).
 *
 * The rejection of pending tasks is the pool's only other channel for a failed
 * bootloader, and it reaches nobody when the pool serves as a set of long-lived
 * workers (an HTTP server submits one task per worker and never awaits it) or
 * when the failure happens before anything is submitted. Without this the whole
 * pool dies with no diagnostic at all. */
static void thread_pool_report_boot_failure(void)
{
	if (EG(exception) == NULL) {
		return;
	}

	/* E_ERROR is reported, not raised: zend_exception_error adds E_DONT_BAIL,
	 * so the worker keeps running and reaches the reject/close path below. */
	zend_exception_error(EG(exception), E_ERROR);
	zend_clear_exception();
}

/* task_channel is swapped by reload() and read cross-thread on bailout paths —
 * always go through the atomic load. */
#define POOL_TASK_CHANNEL(pool) \
	((async_thread_channel_t *) zend_atomic_ptr_load_ex(&(pool)->task_channel))

/* The current task channel with a reference for the caller, or NULL. The pool's own reference does not
 * last: reload() on the owner thread replaces the channel, while workers of older cohorts still run. */
static async_thread_channel_t *thread_pool_acquire_channel(async_thread_pool_t *pool)
{
	ASYNC_MUTEX_LOCK(pool->rotation_mutex);
	async_thread_channel_t *channel = POOL_TASK_CHANNEL(pool);

	if (channel != NULL) {
		async_thread_channel_addref(channel);
	}

	ASYNC_MUTEX_UNLOCK(pool->rotation_mutex);

	return channel;
}

static zend_always_inline void thread_pool_release_channel(async_thread_channel_t *channel)
{
	channel->channel.event.dispose(&channel->channel.event);
}

/* Queue a task, waiting for room. The reference keeps the channel through the wait: a reload() may
 * end meanwhile and give up the pool's own. */
static bool thread_pool_send_task(async_thread_pool_t *pool, zval *task)
{
	async_thread_channel_t *channel = thread_pool_acquire_channel(pool);
	const bool sent = channel->channel.send(&channel->channel, task);

	thread_pool_release_channel(channel);

	return sent;
}

/* Throw the reason a submit failed against a closed pool: the real bootloader
 * error if a worker recorded one before closing the channel, otherwise the
 * given generic message. A pending exception of the closed channel is replaced by
 * either: the pool closed between the check and the send, or while the send waited
 * for room in the queue. Any other one, a cancellation for example, stays. */
static void thread_pool_throw_closed(async_thread_pool_t *pool, const char *fallback)
{
	if (pool->bootloader_error != NULL) {
		if (EG(exception)) {
			zend_clear_exception();
		}
		zend_throw_exception(async_ce_thread_transfer_exception, pool->bootloader_error, 0);
		return;
	}

	if (EG(exception) != NULL && EG(exception)->ce == async_ce_thread_channel_exception) {
		zend_clear_exception();
	}

	if (EG(exception) == NULL) {
		zend_throw_exception(async_ce_thread_pool_exception, fallback, 0);
	}
}

/* Guard for every enqueue path. An open pool with no live worker still accepts
 * a task into the channel, where nothing receives it and its future never
 * settles. Returns true after throwing, so the caller stops; returns false
 * while at least one worker can serve. */
static bool thread_pool_throw_if_no_workers(async_thread_pool_t *pool)
{
	/* A reload() brings workers, or settles what is queued at its end */
	if (EXPECTED(zend_atomic_int_load(&pool->cohort_workers) > 0 || pool->reload_in_progress)) {
		return false;
	}

	zend_throw_exception(async_ce_thread_pool_exception,
			"ThreadPool has no live worker threads", 0);

	return true;
}

/* event is always NULL for pool workers (started via ZEND_ASYNC_START_THREAD) */
/* Per-spawn worker context: the cohort channel is captured SYNCHRONOUSLY at
 * spawn time (in start_worker), not read lazily here — so a worker started by
 * reload N stays bound to that reload's channel even if reload N+1 swaps
 * pool->task_channel before this thread runs. Freed by the worker on exit,
 * with the reference it holds on the channel. */
typedef struct {
	async_thread_pool_t    *pool;
	async_thread_channel_t *channel;
	/* Owned; NULL unless reload() waits for the outcome of this worker's boot */
	zend_future_shared_state_t *boot;
	/* Started by reload(): its failed boot costs the pool this worker only */
	bool replacement;

	/* The task the worker itself is busy with, from the channel until it is settled or handed to a
	 * coroutine. Kept here for the way out of a bailout. */
	struct {
		zend_future_shared_state_t *state;
		/* NULL for a C task */
		async_thread_snapshot_t *snapshot;
		/* The message while it is being loaded, else undefined */
		zval message;
		/* Counted in running_count */
		bool running;
	} task;
} thread_pool_worker_ctx_t;

/* The current task no longer runs. Called before it is settled, so an awaiter sees the counters right. */
static void thread_pool_task_stopped(thread_pool_worker_ctx_t *wc)
{
	if (wc->task.running) {
		wc->task.running = false;
		zend_atomic_int_dec(&wc->pool->base.running_count);
		zend_atomic_int_inc(&wc->pool->base.completed_count);
	}
}

/* Gives up what the worker holds of the current task. */
static void thread_pool_task_release(thread_pool_worker_ctx_t *wc)
{
	async_thread_snapshot_t *const snapshot = wc->task.snapshot;
	zend_future_shared_state_t *const state = wc->task.state;

	wc->task.snapshot = NULL;
	wc->task.state = NULL;

	if (snapshot != NULL) {
		async_thread_snapshot_destroy(snapshot);
	}

	if (state != NULL) {
		async_future_shared_state_delref(state);
	}
}

/* The pending exception becomes the answer of the task. It is taken out first: the transfer may
 * have an exception of its own. */
static void thread_pool_reject_pending(zend_future_shared_state_t *state)
{
	zend_object *exception = EG(exception);

	GC_ADDREF(exception);
	zend_clear_exception();

	/* The token exit() unwinds with is no exception and cannot be transferred. */
	if (UNEXPECTED(zend_is_unwind_exit(exception) || zend_is_graceful_exit(exception))) {
		OBJ_RELEASE(exception);
		exception = thread_pool_bailout_exception();
	}

	async_future_shared_state_reject(state, exception);
	OBJ_RELEASE(exception);
}

/* The answer for a task that never ran, and the one the drain path already
 * gives, so a cancelled task reads the same whichever side dropped it. */
static void thread_pool_reject_cancelled(zend_future_shared_state_t *state)
{
	zend_object *cancelled = async_new_exception(
		async_ce_cancellation_exception, "ThreadPool task was cancelled before execution");
	async_future_shared_state_reject(state, cancelled);
	OBJ_RELEASE(cancelled);
}

/* Own function so the handler's zend_try isn't nested (GCC -Wmaybe-uninitialized). */
static bool thread_pool_call_guarded(zend_fcall_info *fci, zend_fcall_info_cache *fcc)
{
	volatile bool bailed = false;
	zend_try {
		zend_call_function(fci, fcc);
	} zend_catch {
		bailed = true;
	} zend_end_try();
	return bailed;
}

static bool thread_pool_suspend_guarded(void)
{
	volatile bool bailed = false;
	zend_try {
		ZEND_ASYNC_SUSPEND();
	} zend_catch {
		bailed = true;
	} zend_end_try();
	return bailed;
}

static void thread_pool_worker_handler(zend_async_thread_event_t *event, void *ctx)
{
	thread_pool_worker_ctx_t *wc = (thread_pool_worker_ctx_t *) ctx;
	async_thread_pool_t *pool = wc->pool;
	/* This worker's cohort channel. reload() gives fresh workers a NEW channel
	 * and closes this one, so an old worker leaves its loop when receive()
	 * returns false on the closed channel. */
	async_thread_channel_t *channel = wc->channel;
	int bailout = 0;
	/* Set when this worker leaves after a task passed memory_limit: the pool
	 * and the tasks queued for the other workers stay. */
	volatile bool oom_exit = false;
	/* Per-worker pool scope: child of worker's main scope. Pinned for the
	 * worker's lifetime; each spawned task lives in its own child scope of
	 * this one (see thread_pool_spawn_task_coroutine). Created lazily, only
	 * when coroutine_mode is enabled — sync workers don't need it. */
	zend_async_scope_t *pool_scope = NULL;
	/* Concurrency accounting (pool->concurrency > 0 only). Worker parks on
	 * slot_event at the limit. Volatile: assigned in the try, read by the
	 * bailout handler below, so it must survive the longjmp. */
	int32_t active_count = 0;
	zend_async_trigger_event_t * volatile slot_event = NULL;
	/* Cancellation mailbox of this worker, created on its first closure task and
	 * used by both modes. Volatile for the same reason as slot_event: the
	 * bailout handler below reads it after a longjmp. */
	pool_worker_cancel_t * volatile worker_cancel = NULL;
	zend_future_shared_state_t * volatile boot = wc->boot;
	/* Why this worker leaves without having served; the pool may end with it. Owned. */
	zend_object * volatile boot_error = NULL;
	volatile bool booted = false;

	ZEND_ASSERT(event == NULL);

	/* Create a fake internal frame so EG(current_execute_data) != NULL.
	 * Without this, zend_throw_exception triggers bailout because it thinks
	 * there is no PHP stack to catch the exception. */
	zend_execute_data fake_frame = {0};
	fake_frame.func = &worker_root_function;
	fake_frame.prev_execute_data = EG(current_execute_data);
	EG(current_execute_data) = &fake_frame;

	zend_try {
		ZEND_ASYNC_SCHEDULER_INIT();

		if (UNEXPECTED(EG(exception))) {
			zend_exception_error(EG(exception), E_WARNING);
			zend_clear_exception();
			goto done;
		}

		/* Bootloader — run once per worker before entering the receive loop.
		 * On failure of one of the first workers we fail the entire pool: close the
		 * channel and reject all pending submissions. Other workers will then exit
		 * on next recv(). One started by reload() only leaves. */
		if (pool->bootloader_snapshot != NULL) {
			zval boot_callable, boot_retval;
			ZVAL_UNDEF(&boot_callable);
			ZVAL_UNDEF(&boot_retval);

			async_thread_create_closure(&pool->bootloader_snapshot->entry, &boot_callable);

			if (UNEXPECTED(EG(exception))) {
				/* Bootloader transfer failed (e.g. a $this-bound bootloader whose
				 * class isn't defined on the worker). Re-ship the error's message
				 * as a clean transfer exception (the raw Error's backtrace reaches
				 * into worker-local load state and crashes the awaiter if copied). */
				zend_object *boot_ex = thread_pool_wrap_transfer_error(EG(exception));
				thread_pool_report_boot_failure();
				zval_ptr_dtor(&boot_callable);
				boot_error = boot_ex;
				goto boot_failed;
			}

			zend_fcall_info boot_fci;
			zend_fcall_info_cache boot_fcc;
			volatile bool boot_bailed = false;
			if (zend_fcall_info_init(&boot_callable, 0, &boot_fci, &boot_fcc, NULL, NULL) == SUCCESS) {
				boot_fci.retval = &boot_retval;
				boot_bailed = thread_pool_call_guarded(&boot_fci, &boot_fcc);
			}

			zval_ptr_dtor(&boot_retval);
			zval_ptr_dtor(&boot_callable);

			/* The bootloader runs on the worker's main coroutine, whose finalize does not see its
			 * exit(); an exit() in a coroutine it spawned reaches it as the shutdown's cancellation. */
			if (EG(exception) != NULL && zend_is_unwind_exit(EG(exception)) && false == ZEND_HAS_OOM()) {
				ASYNC_G(exit_called) = true;
			}

			if (boot_bailed || ASYNC_G(exit_called)
				|| (EG(exception) != NULL
					&& (zend_is_unwind_exit(EG(exception))
						|| zend_is_graceful_exit(EG(exception))))) {
				/* Bootloader called exit()/die() (unwind-exit token) or hit a fatal
				 * error (bailout). Convert into a transfer exception for every
				 * pending task instead of leaking the token through reject or
				 * re-raising zend_bailout(), either of which crashes the worker fiber.
				 * Nothing is reported here: a fatal error printed itself on the way
				 * to the bailout, and exit() is not an error. */
				if (EG(exception) != NULL) {
					zend_clear_exception();
				}
				zend_object *boot_ex = thread_pool_bailout_exception();
				boot_error = boot_ex;
				goto boot_failed;
			}

			if (UNEXPECTED(EG(exception))) {
				/* Bootloader body threw — propagate the real exception to every
				 * pending task's awaiter instead of a generic cancellation. */
				zend_object *boot_ex = EG(exception);
				GC_ADDREF(boot_ex);
				/* Takes over the reference EG(exception) held; ours keeps boot_ex
				 * alive for the reject below. */
				thread_pool_report_boot_failure();
				boot_error = boot_ex;
				goto boot_failed;
			}
		}

		booted = true;

		if (boot != NULL) {
			zval outcome;
			ZVAL_TRUE(&outcome);

			async_future_shared_state_complete(boot, &outcome);
		}

		zval task;
		while (true) {
			/* A task past memory_limit leaves the engine in its error state
			 * until the thread ends, and the scheduler is shutting down: a
			 * receive here would park on a loop that is about to close. The
			 * bailout path below is the one built for a dead engine. */
			if (UNEXPECTED(ZEND_HAS_OOM())) {
				oom_exit = true;
				/* Loading a task may have passed the limit, and then nothing has reported it yet. */
				zend_handle_delayed_oom();
				zend_clear_exception();
				zend_bailout();
			}

			/* exit() in a task closes this worker: the graceful shutdown it started is unwinding
			 * this thread's scheduler. */
			if (UNEXPECTED(ASYNC_G(exit_called))) {
				break;
			}

			/* Concurrency gate: when at the limit, park via wait-only
			 * receive (result=NULL) suspending on both the channel and
			 * slot_event. Wakes on a free slot (dispose fires
			 * slot_event), new submit, OR close. */
			while (pool->coroutine_mode && pool->concurrency > 0
				&& active_count >= pool->concurrency) {
				if (slot_event == NULL) {
					slot_event = ZEND_ASYNC_NEW_TRIGGER_EVENT();
				}
				if (!channel->channel.receive(&channel->channel, NULL, &slot_event->base)
					&& EG(exception) == NULL) {
					/* Channel closed: what is queued is still served, as by a worker that takes
					 * one task at a time. */
					if (zend_atomic_int_load(&pool->cancel_requested) || !async_thread_channel_has_messages(channel)) {
						goto done;
					}

					/* A task may have ended in the wait above, and slot_event fires once for it. */
					if (active_count < pool->concurrency) {
						break;
					}

					/* cancel() finds the channel closed already and only sets its flag, which this wait
					 * wakes up to read. */
					zend_coroutine_t *worker_coro = ZEND_ASYNC_CURRENT_COROUTINE;
					zend_async_waker_new_with_timeout(worker_coro, POOL_RETIRE_CANCEL_CHECK_MS, NULL);
					zend_async_resume_when(
						worker_coro, &slot_event->base, false, zend_async_waker_callback_resolve, NULL);
					ZEND_ASYNC_SUSPEND();
					ZEND_ASYNC_WAKER_DESTROY(worker_coro);
				}

				if (UNEXPECTED(EG(exception))) {
					zend_clear_exception();
					goto done;
				}
			}

			if (!async_thread_channel_take(channel, &wc->task.message)) {
				ZVAL_UNDEF(&wc->task.message);
				break;
			}

			ZEND_ASSERT(Z_TYPE(wc->task.message) == IS_ARRAY);

			const zend_long kind = Z_LVAL_P(zend_hash_index_find(Z_ARRVAL(wc->task.message), TASK_SLOT_KIND));
			zend_future_shared_state_t *state = (zend_future_shared_state_t *)(uintptr_t) Z_LVAL_P(
				zend_hash_index_find(Z_ARRVAL(wc->task.message), TASK_SLOT_STATE));

			wc->task.state = state;
			wc->task.snapshot = kind == TASK_KIND_CLOSURE
				? (async_thread_snapshot_t *)(uintptr_t) Z_LVAL_P(
					zend_hash_index_find(Z_ARRVAL(wc->task.message), TASK_SLOT_PAYLOAD_A))
				: NULL;

			zend_atomic_int_dec(&pool->base.pending_count);
			zend_atomic_int_inc(&pool->base.running_count);
			wc->task.running = true;

			/* The arguments may run an autoloader, and that may end in a fatal error */
			async_thread_load_zval(&task, &wc->task.message);
			async_thread_release_transferred_zval(&wc->task.message);
			ZVAL_UNDEF(&wc->task.message);

			if (kind == TASK_KIND_INTERNAL) {
				/* C-handler task — payload_a is handler ptr, payload_b is
				 * caller's pemalloc'd ctx. Handler frees ctx itself before
				 * returning; pool only takes ownership when dispatch fails
				 * (handled in drain path).
				 *
				 * Deliberately outside the cancellation protocol: the handler
				 * owns its ctx and frees it on the way out, so a task skipped
				 * here would leak it. A consumer that gives up on such a task
				 * raises the flag and nobody reads it. */
				zend_thread_pool_internal_handler_t handler =
					(zend_thread_pool_internal_handler_t)(uintptr_t) Z_LVAL_P(
						zend_hash_index_find(Z_ARRVAL(task), TASK_SLOT_PAYLOAD_A));
				void *handler_ctx = (void *)(uintptr_t) Z_LVAL_P(
					zend_hash_index_find(Z_ARRVAL(task), TASK_SLOT_PAYLOAD_B));

				/* event arg reserved for future extension (handler stashing
				 * result/exception). The shared_state's external event lives
				 * behind a private struct field; until a public accessor lands
				 * we pass NULL. Handler completes via return + EG(exception). */
				handler(NULL, handler_ctx);

				thread_pool_task_stopped(wc);

				if (EG(exception)) {
					thread_pool_reject_pending(state);
				} else {
					zval undef;
					ZVAL_UNDEF(&undef);
					async_future_shared_state_complete(state, &undef);
				}

				thread_pool_task_release(wc);
				zval_ptr_dtor(&task);
				continue;
			}

			/* TASK_KIND_CLOSURE — original PHP-closure path. */
			async_thread_snapshot_t *snapshot =
				(async_thread_snapshot_t *)(uintptr_t) Z_LVAL_P(
					zend_hash_index_find(Z_ARRVAL(task), TASK_SLOT_PAYLOAD_A));
			const zval *args_zv =
				zend_hash_index_find(Z_ARRVAL(task), TASK_SLOT_PAYLOAD_B);

			/* Dropped before it began. Read before the closure is unpacked, so a
			 * task nobody waits for costs a flag read instead of a materialized
			 * op_array and a copy of every captured value. */
			if (UNEXPECTED(async_future_shared_state_is_cancel_requested(state))) {
				thread_pool_task_stopped(wc);
				/* An argument that failed to load; left pending, it would end the worker */
				if (UNEXPECTED(EG(exception) != NULL)) {
					zend_clear_exception();
				}
				thread_pool_reject_cancelled(state);
				thread_pool_task_release(wc);
				zval_ptr_dtor(&task);
				continue;
			}

			/* Both modes cancel through this mailbox, so it is created here once
			 * rather than in each branch. A reactor that refuses the handle is a
			 * sick worker: reporting that on the task is louder than running it
			 * uncancellable, which would leave cancel() silently doing nothing
			 * exactly on the loaded worker where it is needed most. */
			if (worker_cancel == NULL) {
				worker_cancel = pool_worker_cancel_create();

				if (UNEXPECTED(worker_cancel == NULL)) {
					thread_pool_task_stopped(wc);

					/* Settled whether or not the reactor left a reason behind:
					 * a task that leaves here unsettled is an awaiter waiting
					 * forever. */
					if (EG(exception)) {
						thread_pool_reject_pending(state);
					} else {
						zend_object *failed = async_new_exception(
							async_ce_thread_pool_exception,
							"ThreadPool worker could not create its cancellation handle");
						async_future_shared_state_reject(state, failed);
						OBJ_RELEASE(failed);
					}

					thread_pool_task_release(wc);
					zval_ptr_dtor(&task);
					continue;
				}
			}

			zval callable, retval;
			zval *params = NULL;
			uint32_t param_count = 0;
			ZVAL_UNDEF(&retval);
			ZVAL_UNDEF(&callable);

			/* Heap-copy op_array names so they outlive the arena on a fatal. */
			async_thread_snapshot_materialize_entry(snapshot);

			async_thread_create_closure(&snapshot->entry, &callable);

			if (UNEXPECTED(EG(exception))) {
				thread_pool_task_stopped(wc);
				thread_pool_reject_pending(state);
				goto task_cleanup;
			}

			zend_fcall_info fci;
			zend_fcall_info_cache fcc;

			if (UNEXPECTED(zend_fcall_info_init(&callable, 0, &fci, &fcc, NULL, NULL) != SUCCESS)) {
				thread_pool_task_stopped(wc);
				if (EG(exception)) {
					thread_pool_reject_pending(state);
				}
				goto task_cleanup;
			}

			fci.retval = &retval;
			param_count = zend_hash_num_elements(Z_ARRVAL_P(args_zv));

			if (param_count > 0) {
				params = emalloc(sizeof(zval) * param_count);
				fci.params = params;
				fci.param_count = param_count;
				uint32_t i = 0;
				zval *arg;
				ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(args_zv), arg) {
					ZVAL_COPY(&params[i++], arg);
				} ZEND_HASH_FOREACH_END();
			}

			if (pool->coroutine_mode) {
				/* Lazily create the worker's pool scope on first task. Pinned
				 * so a cancellation cascade from the worker's main scope
				 * doesn't free it out from under in-flight tasks. */
				if (pool_scope == NULL) {
					pool_scope = ZEND_ASYNC_NEW_SCOPE(ZEND_ASYNC_CURRENT_SCOPE);
					if (UNEXPECTED(pool_scope == NULL)) {
						thread_pool_task_stopped(wc);
						if (EG(exception)) {
							thread_pool_reject_pending(state);
						}
						goto task_cleanup;
					}
					ZEND_ASYNC_SCOPE_SET_OWNER_PINNED(pool_scope);
				}

				/* Spawn task in a fresh child scope of pool_scope.
				 * Completion via pool_task_dispose. The slot pointers are
				 * passed only when concurrency is enforced so dispose
				 * skips the fire path entirely otherwise. */
				int32_t *task_active = NULL;
				zend_async_trigger_event_t *task_event = NULL;
				if (pool->concurrency > 0) {
					if (slot_event == NULL) {
						slot_event = ZEND_ASYNC_NEW_TRIGGER_EVENT();
					}
					task_active = &active_count;
					task_event = slot_event;
				}
				const pool_task_spawn_t spawned = thread_pool_spawn_task_coroutine(
						pool, pool_scope, &callable, &fci, &fcc, params,
						param_count, snapshot, state,
						task_active, task_event, worker_cancel);

				if (spawned == POOL_TASK_SPAWNED) {
					/* The coroutine has them now */
					wc->task.running = false;
					wc->task.snapshot = NULL;
					wc->task.state = NULL;

					if (pool->concurrency > 0) {
						active_count++;
					}
					/* Ownership of params/snapshot/state transferred to
					 * coroutine. callable's closure was addref'd into
					 * fcall->fci.function_name — release our local ref.
					 * retval was UNDEF (real return goes into coroutine->result). */
					zval_ptr_dtor(&callable);
					zval_ptr_dtor(&retval);
					zval_ptr_dtor(&task);
					continue;
				}

				thread_pool_task_stopped(wc);

				if (spawned == POOL_TASK_CANCELLED) {
					/* Asked for between the read above and the bind: nothing
					 * ran, so the answer is the one the early path gives. */
					thread_pool_reject_cancelled(state);
					goto task_cleanup;
				}

				/* Spawn failed — reject the future with the pending exception
				 * (if any) and free everything synchronously. */
				if (EG(exception)) {
					thread_pool_reject_pending(state);
				}
				goto task_cleanup;
			}

			/* Sync mode: run the body as a coroutine in a per-task nursery scope so
			 * Async\spawn() inside it lands there. Cancel + drain before freeing the
			 * snapshot so an un-awaited child can't outlive its arena. */
			zend_coroutine_t *worker_coro = ZEND_ASYNC_CURRENT_COROUTINE;
			zend_async_scope_t *task_scope =
				worker_coro != NULL ? ZEND_ASYNC_NEW_SCOPE(ZEND_ASYNC_CURRENT_SCOPE) : NULL;

			if (UNEXPECTED(task_scope == NULL)) {
				thread_pool_task_stopped(wc);
				if (EG(exception)) {
					thread_pool_reject_pending(state);
				}
				goto task_cleanup;
			}

			/* Nursery (NOT-safe): un-awaited children cancelled at exit. Pinned so
			 * it survives the drain; unpinned before RELEASE. */
			ZEND_ASYNC_SCOPE_CLR_DISPOSE_SAFELY(task_scope);
			ZEND_ASYNC_SCOPE_SET_OWNER_PINNED(task_scope);

			zend_coroutine_t *body = ZEND_ASYNC_SPAWN_WITH(task_scope);
			if (UNEXPECTED(body == NULL)) {
				ZEND_ASYNC_SCOPE_CLR_OWNER_PINNED(task_scope);
				ZEND_ASYNC_SCOPE_RELEASE(task_scope);
				thread_pool_task_stopped(wc);
				if (EG(exception)) {
					thread_pool_reject_pending(state);
				}
				goto task_cleanup;
			}

			/* Hand the call to the body; params ownership moves to it, snapshot
			 * stays ours to free after the drain. */
			zend_fcall_t *fcall = ecalloc(1, sizeof(zend_fcall_t));
			fcall->fci = fci;
			fcall->fci_cache = fcc;
			fcall->fci.param_count = param_count;
			fcall->fci.params = params;
			fcall->fci.retval = &body->result;
			Z_TRY_ADDREF(fcall->fci.function_name);
			body->fcall = fcall;
			params = NULL;

			/* The body is a coroutine here too, so a consumer that gives up
			 * reaches it the same way as in coroutine mode: the trigger fires
			 * while this worker sleeps on the body's event, the body unwinds
			 * with the cancellation, and it arrives below as body_error. */
			if (UNEXPECTED(false == pool_worker_cancel_track(worker_cancel, state, body))) {
				/* Asked for between the read at the top of the loop and this
				 * bind. The body has its fcall already, so it is cancelled
				 * rather than skipped; awaiting it below unwinds it at once. */
				ZEND_ASYNC_CANCEL(body, NULL, false);

				if (UNEXPECTED(EG(exception))) {
					zend_clear_exception();
				}
			}

			/* Await the body; its callback copies result/error into our waker. A
			 * fatal re-raises zend_bailout() out of the coroutine — caught here. */
			bool body_bailed = false;
			ZEND_ASYNC_WAKER_NEW(worker_coro);
			zend_async_resume_when(worker_coro, &body->event, false,
								   zend_async_waker_callback_resolve, NULL);
			body_bailed = thread_pool_suspend_guarded();

			/* Off the trigger before anything can settle or free the state. */
			pool_worker_cancel_forget(worker_cancel, state);

			/* Decrement running and bump completed BEFORE notifying the awaiter
			 * via complete/reject — otherwise a coroutine waking from await()
			 * would observe stale running_count and a missing completed bump. */
			thread_pool_task_stopped(wc);

			if (UNEXPECTED(body_bailed)) {
				/* Fatal in the body: reject this task and tear the pool down. */
				zend_async_waker_clean(worker_coro);
				zend_object *bex = thread_pool_bailout_exception();
				async_future_shared_state_reject(state, bex);
				thread_pool_close_cohort(pool, channel, bex, false);
				OBJ_RELEASE(bex);
				ZEND_ASYNC_SCOPE_CLR_OWNER_PINNED(task_scope);
				ZEND_ASYNC_SCOPE_RELEASE(task_scope);
				zval_ptr_dtor(&callable);
				zval_ptr_dtor(&retval);
				thread_pool_task_release(wc);
				zval_ptr_dtor(&task);
				break;
			}

			zend_object *body_error = NULL;
			if (worker_coro->waker != NULL && worker_coro->waker->error != NULL) {
				body_error = worker_coro->waker->error;
				worker_coro->waker->error = NULL;
			} else if (EG(exception) != NULL) {
				body_error = EG(exception);
				GC_ADDREF(body_error);
				zend_clear_exception();
			}

			/* exit() in the body: the shutdown it starts cancels this worker while it waits, and the
			 * task gets that cancellation. It ended without a result, as a bailout does. */
			if (UNEXPECTED(ASYNC_G(exit_called) && worker_coro->waker != NULL
					&& Z_TYPE(worker_coro->waker->result) == IS_UNDEF)) {
				if (body_error != NULL) {
					OBJ_RELEASE(body_error);
				}

				body_error = thread_pool_bailout_exception();
			}

			if (body_error != NULL) {
				async_future_shared_state_reject(state, body_error);
				OBJ_RELEASE(body_error);
			} else if (worker_coro->waker != NULL
					&& Z_TYPE(worker_coro->waker->result) != IS_UNDEF) {
				async_future_shared_state_complete(state, &worker_coro->waker->result);
			} else {
				zval null_result;
				ZVAL_NULL(&null_result);
				async_future_shared_state_complete(state, &null_result);
			}

			/* The task's value goes here, after the waker: a destructor that waits needs that one. */
			zval body_result;
			ZVAL_UNDEF(&body_result);

			if (worker_coro->waker != NULL) {
				ZVAL_COPY_VALUE(&body_result, &worker_coro->waker->result);
				ZVAL_UNDEF(&worker_coro->waker->result);
			}

			zend_async_waker_clean(worker_coro);
			zval_ptr_dtor(&body_result);

			/* The task has its outcome already. */
			if (UNEXPECTED(EG(exception))) {
				zend_exception_error(EG(exception), E_WARNING);
				zend_clear_exception();
			}

			/* Cancel + await un-awaited children before freeing the snapshot
			 * arena that backs their op_arrays. */
			if (!ZEND_ASYNC_SCOPE_IS_CLOSED(task_scope)) {
				ZEND_ASYNC_SCOPE_CANCEL(task_scope, NULL, false, false);
				ZEND_ASYNC_SCOPE_AWAIT_AFTER_CANCELLATION(task_scope, worker_coro, NULL, NULL, NULL);
				if (UNEXPECTED(EG(exception))) {
					zend_clear_exception();
				}
			}

			ZEND_ASYNC_SCOPE_CLR_OWNER_PINNED(task_scope);
			ZEND_ASYNC_SCOPE_RELEASE(task_scope);

			/* Drop the closure ref and free the snapshot. */
			zval_ptr_dtor(&callable);
			zval_ptr_dtor(&retval);
			thread_pool_task_release(wc);
			zval_ptr_dtor(&task);
			continue;

		task_cleanup:
			if (params) {
				for (uint32_t i = 0; i < param_count; i++) {
					zval_ptr_dtor(&params[i]);
				}
				efree(params);
			}
			zval_ptr_dtor(&retval);
			zval_ptr_dtor(&callable);
			thread_pool_task_release(wc);
			zval_ptr_dtor(&task);
		}

		if (EG(exception)) {
			/* A graceful shutdown, such as the one exit() in a task starts, cancels the receive. */
			const bool shutdown_cancelled = ZEND_ASYNC_GRACEFUL_SHUTDOWN
					&& instanceof_function(EG(exception)->ce, async_ce_cancellation_exception);

			if (!shutdown_cancelled && !instanceof_function(EG(exception)->ce, async_ce_thread_channel_exception)) {
				zend_exception_error(EG(exception), E_WARNING);
			}
			zend_clear_exception();
		}

	boot_failed:
		if (UNEXPECTED(boot_error != NULL)) {
			if (boot != NULL) {
				async_future_shared_state_reject(boot, boot_error);
			} else if (!wc->replacement) {
				/* The first workers: the pool never came up */
				thread_pool_close_cohort(pool, channel, boot_error, true);
			} else if (ASYNC_G(exit_called)) {
				/* An exception or a fatal error has printed itself, an exit() has not. A handler
				 * of the application would not see a core warning, nor turn it into an exception. */
				zend_error(E_CORE_WARNING, "ThreadPool::reload(): a new worker ended in its bootloader by exit()");
			}
		}

	done:
		/* Cancel (if requested) and release pool_scope BEFORE AFTER_MAIN:
		 * unpinning + release lets the cascade disposal complete during
		 * the scheduler drain instead of leaking the scope. */
		if (pool_scope != NULL) {
			/* close() and reload() let in-flight task coroutines finish. They are
			 * awaited here, so the graceful shutdown below meets only what is not
			 * a task: coroutines the bootloader or a task left behind. cancel()
			 * only sets a flag, so the wait wakes up to read it. A scope cancelled by an
			 * error of its own is left to that shutdown, which terminates stragglers. */
			while (false == zend_atomic_int_load(&pool->cancel_requested)
				   && false == ZEND_ASYNC_SCOPE_IS_CANCELLED(pool_scope)
				   && async_scope_await_empty(pool_scope, ZEND_ASYNC_CURRENT_COROUTINE, NULL, NULL, NULL,
											  POOL_RETIRE_CANCEL_CHECK_MS)) {
				if (UNEXPECTED(EG(exception))) {
					zend_clear_exception();
				}
			}

			if (zend_atomic_int_load(&pool->cancel_requested)) {
				/* is_safely=false overrides inherited DISPOSE_SAFELY —
				 * we want in-flight task coroutines to actually die. */
				ZEND_ASYNC_SCOPE_CANCEL(pool_scope, NULL, false, false);
			}
			ZEND_ASYNC_SCOPE_CLR_OWNER_PINNED(pool_scope);
			ZEND_ASYNC_SCOPE_RELEASE(pool_scope);
			pool_scope = NULL;
		}

		/* Backstop for a retiring worker: any coroutine still alive is a straggler
		 * the bootloader spawned into the main scope (e.g. a DB-pool healthcheck
		 * timer) that the server-side scope drain never reaches. Its live reactor
		 * handle would keep AFTER_MAIN — and this worker's reload exit-token —
		 * hung forever, so force graceful shutdown to cancel it. Coroutine-mode
		 * in-flight task coroutines were awaited above (see 077), or cancelled
		 * with pool_scope on cancel(); the shutdown terminates what a task or
		 * the bootloader left. */
		start_graceful_shutdown();

		ZEND_ASYNC_RUN_SCHEDULER_AFTER_MAIN(false);

		/* AFTER_MAIN drained all task coroutines (and ran their dispose,
		 * which may have fired slot_event). Now safe to release it. */
		if (slot_event != NULL) {
			slot_event->base.dispose(&slot_event->base);
			slot_event = NULL;
		}

		pool_worker_cancel_destroy(worker_cancel);
		worker_cancel = NULL;

	} zend_catch {
		bailout = 1;
	} zend_end_try();

	/* A bailout may have left another frame. Tasks are still settled below, and an exception thrown
	 * without a frame is a fatal error. */
	EG(current_execute_data) = &fake_frame;

	/* Out of the count before the token, not after: reload() sizes its next
	 * cohort from this number, and a worker that has already answered with a
	 * token would otherwise be counted into a cohort it cannot answer for
	 * again, leaving that rotation waiting forever. Before the drains below as
	 * well: of two workers leaving at once, exactly one sees itself as the last
	 * of the cohort that takes the tasks. During a rotation none does: more
	 * workers are to come, and reload() settles the queue if they do not.
	 * Under the mutex reload() counts its cohort in, so a worker is either in
	 * that count and owes a token, or left before it and owes none. The token
	 * goes out below without the mutex, hence the reference. */
	ASYNC_MUTEX_LOCK(pool->rotation_mutex);
	zend_atomic_int_dec(&pool->live_workers);
	const bool in_cohort = channel == POOL_TASK_CHANNEL(pool);
	bool last_worker = false;

	if (in_cohort) {
		last_worker = zend_atomic_int_dec(&pool->cohort_workers) == 1 && !pool->rotating;
	} else if (channel == pool->next_channel) {
		pool->next_workers--;
	}

	async_thread_channel_t *reload_notify = pool->reload_old == channel ? pool->reload_notify : NULL;

	if (UNEXPECTED(reload_notify != NULL)) {
		async_thread_channel_addref(reload_notify);
	}

	ASYNC_MUTEX_UNLOCK(pool->rotation_mutex);

	/* A bailout that came past the guards of the bootloader */
	if (UNEXPECTED(!booted && boot_error == NULL)) {
		boot_error = thread_pool_bailout_exception();
	}

	if (boot != NULL) {
		if (boot_error != NULL) {
			async_future_shared_state_reject(boot, boot_error);
		}

		async_future_shared_state_delref(boot);
		boot = NULL;
	}

	/* The last worker, closed by exit() or never booted, closes the pool: no worker is left to take
	 * the queued tasks, and they would wait forever. */
	if (UNEXPECTED(false == bailout && last_worker && (boot_error != NULL || ASYNC_G(exit_called)))) {
		const bool boot_failed = boot_error != NULL;
		zend_object *reason = boot_failed ? boot_error : thread_pool_bailout_exception();

		thread_pool_close_cohort(pool, channel, reason, boot_failed);

		if (!boot_failed) {
			OBJ_RELEASE(reason);
		}
	}

	/* The last one of a closed pool leaves nothing behind, whatever made it leave early. */
	if (false == bailout && last_worker && zend_atomic_int_load(&pool->base.closed)) {
		thread_pool_drain_channel(pool, channel, true, NULL);
	}

	if (UNEXPECTED(boot_error != NULL)) {
		OBJ_RELEASE(boot_error);
		boot_error = NULL;
	}

	if (bailout) {
		/* Before anything that can bail out again — thread_pool_drain_tasks
		 * allocates and is not guarded — take every state off this worker's
		 * trigger. A state left pointing at it becomes a cross-thread
		 * use-after-free as soon as its consumer cancels. */
		pool_task_ctx_t *tasks = pool_worker_detach_tasks(worker_cancel);
		pool_worker_cancel_destroy(worker_cancel);
		worker_cancel = NULL;

		if (tasks != NULL || wc->task.state != NULL) {
			zend_object *reason = thread_pool_bailout_exception();
			pool_worker_fail_tasks(tasks, reason);

			if (wc->task.state != NULL) {
				thread_pool_task_stopped(wc);
				async_future_shared_state_reject(wc->task.state, reason);
				thread_pool_task_release(wc);
			}

			OBJ_RELEASE(reason);
		}

		if (!Z_ISUNDEF(wc->task.message)) {
			async_thread_release_transferred_zval(&wc->task.message);
			ZVAL_UNDEF(&wc->task.message);
		}

		/* The scheduler has done this after a fatal error in a coroutine, not after memory_limit there
		 * nor when the worker itself failed: the tasks settled above would run on, after their awaiters
		 * were told of a failure. The worker may have been thrown out of a wait: with its waker left it
		 * would be cancelled, and queued, like the others. */
		if (EXPECTED(ZEND_ASYNC_CURRENT_COROUTINE != NULL)) {
			ZEND_ASYNC_WAKER_DESTROY(ZEND_ASYNC_CURRENT_COROUTINE);
		}

		start_graceful_shutdown();

		/* A bailout escaped the per-task/bootloader guards (e.g. during the
		 * scheduler drain). Re-raising zend_bailout() inside the worker fiber
		 * crashes it, so reject any still-pending tasks and exit cleanly. Done
		 * before DELREF so the pool is still alive for the drain. */
		/* A worker leaving on memory_limit closes the pool only as its last
		 * worker: no one else would ever take the queued tasks. One that does not
		 * serve the current channel has nothing to close. */
		if (in_cohort && ((!oom_exit && (booted || !wc->replacement)) || last_worker)) {
			zend_object *bex = thread_pool_bailout_exception();
			thread_pool_close_cohort(pool, channel, bex, false);
			OBJ_RELEASE(bex);
		}

		/* Bailout longjmped past `done:` (which disposes slot_event). Its open
		 * uv_async would block uv_loop_close — dispose it while reactor is up. */
		if (slot_event != NULL) {
			slot_event->base.dispose(&slot_event->base);
			slot_event = NULL;
		}
	}

	/* Rolling reload: post one exit token; after an aborted rotation nobody reads
	 * it. Past zend_end_try so bailout exits report too; capacity >= cohort size,
	 * so the send never blocks. */
	if (UNEXPECTED(reload_notify != NULL)) {
		zval token;
		ZVAL_TRUE(&token);

		/* False when the owner's thread has ended: then nobody waits. */
		(void) async_thread_channel_post(reload_notify, &token);
		thread_pool_release_channel(reload_notify);
	}

	thread_pool_release_channel(channel);

	/* Release worker's ref on pool. The last one settles what is still queued. */
	ZEND_THREAD_POOL_DELREF(&pool->base);

	EG(current_execute_data) = fake_frame.prev_execute_data;

	pefree(wc, 1);
}

///////////////////////////////////////////////////////////
/// Coroutine-mode task: spawn + extended_dispose
///////////////////////////////////////////////////////////

/* Per-worker cancellation. One trigger serves every task of this worker: a
 * consumer that gives up raises the flag on its own shared state and fires this
 * trigger, and the callback below looks for whoever is flagged. Per-task
 * triggers would double the loop handles a task costs, and the pool exists to
 * be cheap per task.
 *
 * `inflight` maps a shared state to the coroutine running for it. An entry
 * appears before the trigger is bound and disappears in pool_task_dispose, so
 * "bound to this worker" and "listed here" mean the same thing — which is what
 * makes the sweep on the way out complete. A task between its entry and its
 * coroutine holds POOL_TASK_PREPARING; the callback passes it by, and the
 * spawn re-reads the flag once the coroutine is listed.
 *
 * No lock: every touch — spawn, dispose, this callback, the sweep — runs on
 * the worker's own thread. */
#define POOL_TASK_PREPARING ((void *) (uintptr_t) 1)

struct _pool_worker_cancel_s {
	zend_async_trigger_event_t *event;
	zend_async_event_callback_t callback;
	HashTable inflight;
};

struct _pool_task_ctx_s {
	async_thread_pool_t *pool;
	/* The task's own scope, borrowed: the coroutine owns it and dispose runs
	 * while the coroutine is still in it. */
	zend_async_scope_t *task_scope;
	zend_future_shared_state_t *state;
	/* Slot accounting (both NULL when concurrency=0). Pointers point into
	 * the worker handler's stack — safe because dispose runs in the same
	 * scheduler as the worker. */
	int32_t *active_count;
	zend_async_trigger_event_t *slot_event;
	pool_worker_cancel_t *cancel;
	/* Chain of pool_worker_detach_tasks() */
	pool_task_ctx_t *next;
};

/* Runs in the worker's loop while the worker itself sleeps in receive(). Cancels
 * every task whose consumer has asked for it. Exceptions are swallowed on
 * purpose: the reactor stops on a pending exception, and one task that refused
 * to be cancelled must not take the worker's other tasks with it. */
static void pool_worker_cancel_notify(zend_async_event_t *event,
	zend_async_event_callback_t *callback, void *result, zend_object *exception)
{
	pool_worker_cancel_t *cancel =
		(pool_worker_cancel_t *) ((char *) callback - offsetof(pool_worker_cancel_t, callback));

	zend_ulong key;
	void *entry;

	ZEND_HASH_FOREACH_NUM_KEY_PTR(&cancel->inflight, key, entry) {
		if (entry == POOL_TASK_PREPARING) {
			continue;
		}

		zend_future_shared_state_t *state = (zend_future_shared_state_t *) (uintptr_t) key;

		if (async_future_shared_state_is_cancel_requested(state)) {
			ZEND_ASYNC_CANCEL((zend_coroutine_t *) entry, NULL, false);

			if (UNEXPECTED(EG(exception))) {
				zend_clear_exception();
			}
		}
	} ZEND_HASH_FOREACH_END();
}

/* The callback is embedded in the worker's cancel object and freed with it, so
 * there is nothing to release when the trigger drops its callback list. Still
 * required: the list calls dispose unconditionally. */
static void pool_worker_cancel_callback_dispose(zend_async_event_callback_t *callback, zend_async_event_t *event)
{
}

/* Called once per worker, lazily. NULL means this worker runs without in-flight
 * cancellation: the reactor refused a handle, which is a sick worker, and the
 * caller reports that on the task instead of running it uncancellable. */
static pool_worker_cancel_t *pool_worker_cancel_create(void)
{
	zend_async_trigger_event_t *trigger = ZEND_ASYNC_NEW_TRIGGER_EVENT();

	if (UNEXPECTED(trigger == NULL)) {
		return NULL;
	}

	pool_worker_cancel_t *cancel = emalloc(sizeof(pool_worker_cancel_t));
	cancel->event = trigger;
	cancel->callback.ref_count = 1;
	cancel->callback.callback = pool_worker_cancel_notify;
	cancel->callback.dispose = pool_worker_cancel_callback_dispose;
	zend_hash_init(&cancel->inflight, 8, NULL, NULL, 0);

	trigger->base.add_callback(&trigger->base, &cancel->callback);

	return cancel;
}

/* Returns false when cancellation was already requested: nothing is listed and
 * nothing is bound, and the caller must not let the task run. */
static bool pool_worker_cancel_track(
	pool_worker_cancel_t *cancel, zend_future_shared_state_t *state, void *entry)
{
	zend_hash_index_update_ptr(&cancel->inflight, (zend_ulong)(uintptr_t) state, entry);

	if (UNEXPECTED(false == async_future_shared_state_bind_cancel(state, cancel->event))) {
		zend_hash_index_del(&cancel->inflight, (zend_ulong)(uintptr_t) state);
		return false;
	}

	return true;
}

static void pool_worker_cancel_forget(
	pool_worker_cancel_t *cancel, zend_future_shared_state_t *state)
{
	zend_hash_index_del(&cancel->inflight, (zend_ulong)(uintptr_t) state);
	async_future_shared_state_unbind_cancel(state);
}

/* Unbind every state still listed, then drop the trigger. Callable twice, and
 * called on both ways out of the worker, because a state left pointing at a
 * disposed trigger is a cross-thread use-after-free the moment its consumer
 * cancels. */
static void pool_worker_cancel_destroy(pool_worker_cancel_t *cancel)
{
	if (cancel == NULL) {
		return;
	}

	zend_ulong key;

	ZEND_HASH_FOREACH_NUM_KEY(&cancel->inflight, key) {
		async_future_shared_state_unbind_cancel((zend_future_shared_state_t *) (uintptr_t) key);
	} ZEND_HASH_FOREACH_END();

	zend_hash_destroy(&cancel->inflight);
	cancel->event->base.dispose(&cancel->event->base);
	efree(cancel);
}

/* Ties the task snapshot to the task scope instead of to the task coroutine.
 * The arena backs the op_arrays of everything the task spawned, so it may only
 * be freed once that scope holds nobody: the scope frees its callbacks as it is
 * torn down, and this dispose is where the arena goes. */
typedef struct {
	zend_async_event_callback_t base;
	async_thread_snapshot_t *snapshot;
} pool_snapshot_guard_t;

/* The scope reports completion whenever its last coroutine finishes, and may
 * report it more than once, so the arena is not freed from here — teardown is
 * the single point, and that is dispose below. */
static void pool_snapshot_guard_fire(zend_async_event_t *event,
	zend_async_event_callback_t *callback, void *result, zend_object *exception)
{
}

static void pool_snapshot_guard_dispose(zend_async_event_callback_t *callback, zend_async_event_t *event)
{
	pool_snapshot_guard_t *guard = (pool_snapshot_guard_t *) callback;

	if (guard->snapshot != NULL) {
		async_thread_snapshot_destroy(guard->snapshot);
		guard->snapshot = NULL;
	}

	efree(guard);
}

/* Coroutine extended_dispose — invoked by the runtime after the task
 * coroutine finishes (return or throw). At this point coroutine->result
 * and coroutine->exception are populated; event callbacks have already
 * fired. We resolve the future, release pool-side resources, then mark
 * the exception handled so the scheduler doesn't propagate it up the
 * scope chain (which would trigger a spurious graceful-shutdown cancel
 * of sibling coroutines, including the worker's main). */
static void pool_task_dispose(zend_coroutine_t *coroutine)
{
	pool_task_ctx_t *ctx = coroutine->extended_data;

	if (UNEXPECTED(ctx == NULL)) {
		/* Settled by pool_worker_fail_tasks(), so an exception of its own, thrown by a finally block for
		 * instance, has no awaiter left and is only reported. */
		zend_object *const exception = coroutine->exception;

		if (exception != NULL) {
			ZEND_COROUTINE_SET_EXCEPTION_HANDLED(coroutine);

			if (!instanceof_function(exception->ce, async_ce_cancellation_exception)) {
				GC_ADDREF(exception);
				zend_exception_error(exception, E_WARNING);
				/* A __toString() of the user may have thrown. */
				zend_clear_exception();
			}
		}

		return;
	}

	coroutine->extended_data = NULL;

	zend_atomic_int_dec(&ctx->pool->base.running_count);
	zend_atomic_int_inc(&ctx->pool->base.completed_count);

	if (coroutine->exception != NULL) {
		async_future_shared_state_reject(ctx->state, coroutine->exception);
		ZEND_COROUTINE_SET_EXCEPTION_HANDLED(coroutine);
	} else if (Z_TYPE(coroutine->result) != IS_UNDEF) {
		async_future_shared_state_complete(ctx->state, &coroutine->result);
	} else {
		/* UNDEF result, no exception = the body bailed out (fatal/OOM/exit).
		 * Reject with the cause instead of resolving to a silent null. */
		zend_object *bex = thread_pool_bailout_exception();
		async_future_shared_state_reject(ctx->state, bex);
		OBJ_RELEASE(bex);
	}

	/* Off the worker's books before the state can go: the state must not outlive
	 * this worker still pointing at its trigger. */
	pool_worker_cancel_forget(ctx->cancel, ctx->state);

	/* Cancel what the task left behind. Waiting for it here is impossible and
	 * unnecessary: the arena outlives this call, because the guard registered on
	 * the scope frees it only once the scope is torn down. */
	if (!ZEND_ASYNC_SCOPE_IS_CLOSED(ctx->task_scope)) {
		ZEND_ASYNC_SCOPE_CANCEL(ctx->task_scope, NULL, false, false);
	}

	async_future_shared_state_delref(ctx->state);

	/* Release the slot: decrement and wake the worker. notify is a no-op
	 * if no waker is registered. The active < limit invariant always holds
	 * after decrement (worker never exceeds the limit), so we fire
	 * unconditionally. */
	if (ctx->active_count != NULL) {
		(*ctx->active_count)--;
		ZEND_ASYNC_CALLBACKS_NOTIFY(&ctx->slot_event->base, NULL, NULL);
	}

	efree(ctx);
}

/* Takes the running tasks from a worker that ends in a bailout. Their coroutines are disposed only
 * after the worker, whose counters, trigger and pool they must not touch then. Allocates nothing.
 * Returns a chain for pool_worker_fail_tasks(). */
static pool_task_ctx_t *pool_worker_detach_tasks(pool_worker_cancel_t *cancel)
{
	pool_task_ctx_t *tasks = NULL;

	if (cancel == NULL) {
		return NULL;
	}

	void *entry;

	ZEND_HASH_FOREACH_PTR(&cancel->inflight, entry) {
		zend_coroutine_t *coroutine = entry;

		/* The body of a task outside coroutine mode is the worker's own business */
		if (entry == POOL_TASK_PREPARING || coroutine->extended_dispose != pool_task_dispose) {
			continue;
		}

		pool_task_ctx_t *ctx = coroutine->extended_data;

		if (ctx != NULL) {
			coroutine->extended_data = NULL;
			ctx->next = tasks;
			tasks = ctx;
		}
	} ZEND_HASH_FOREACH_END();

	return tasks;
}

/* Settles the tasks of a worker that ended in a bailout with its reason. */
static void pool_worker_fail_tasks(pool_task_ctx_t *tasks, zend_object *reason)
{
	while (tasks != NULL) {
		pool_task_ctx_t *const ctx = tasks;
		tasks = ctx->next;

		zend_atomic_int_dec(&ctx->pool->base.running_count);
		zend_atomic_int_inc(&ctx->pool->base.completed_count);
		async_future_shared_state_reject(ctx->state, reason);
		async_future_shared_state_delref(ctx->state);
		efree(ctx);
	}
}

/* Build fcall, spawn a coroutine in the worker's scheduler, attach the
 * completion handler via extended_dispose. Ownership of callable/params/
 * snapshot/state transfers to the coroutine on success.
 *
 * Each task runs in its own child scope of `pool_scope` so cancellation of
 * one task doesn't disturb siblings, and cancelling `pool_scope` cascades
 * to every in-flight task. */
static pool_task_spawn_t thread_pool_spawn_task_coroutine(
	async_thread_pool_t *pool, zend_async_scope_t *pool_scope,
	zval *callable,
	zend_fcall_info *fci, zend_fcall_info_cache *fcc,
	zval *params, uint32_t param_count,
	async_thread_snapshot_t *snapshot, zend_future_shared_state_t *state,
	int32_t *active_count, zend_async_trigger_event_t *slot_event,
	pool_worker_cancel_t *cancel)
{
	(void) callable;

	/* Listed before the trigger is bound, so a bailout anywhere below still
	 * leaves this state visible to the sweep on the way out. */
	if (UNEXPECTED(false == pool_worker_cancel_track(cancel, state, POOL_TASK_PREPARING))) {
		return POOL_TASK_CANCELLED;
	}

	zend_async_scope_t *task_scope = ZEND_ASYNC_NEW_SCOPE(pool_scope);
	if (UNEXPECTED(task_scope == NULL)) {
		goto spawn_failed;
	}

	/* The task scope is a nursery: leftovers are cancelled, not left to run.
	 * Inherited DISPOSE_SAFELY would zombie them instead, and a zombie is out
	 * of the active count, so it can outlive the worker's drain. */
	ZEND_ASYNC_SCOPE_CLR_DISPOSE_SAFELY(task_scope);

	zend_coroutine_t *coroutine = ZEND_ASYNC_SPAWN_WITH(task_scope);
	if (UNEXPECTED(coroutine == NULL)) {
		/* No coroutine took ownership; the task scope was freshly created
		 * with refcount=1, so release it here. */
		ZEND_ASYNC_SCOPE_RELEASE(task_scope);
		goto spawn_failed;
	}

	/* Build the coroutine's fcall — same shape as ZEND_ASYNC_FCALL_DEFINE
	 * but reuses the params buffer the worker already populated. */
	zend_fcall_t *fcall = ecalloc(1, sizeof(zend_fcall_t));
	fcall->fci = *fci;
	fcall->fci_cache = *fcc;
	fcall->fci.param_count = param_count;
	fcall->fci.params = params; /* taken over by fcall; freed via release */
	fcall->fci.retval = &coroutine->result;
	Z_TRY_ADDREF(fcall->fci.function_name);

	coroutine->fcall = fcall;

	pool_task_ctx_t *ctx = emalloc(sizeof(pool_task_ctx_t));
	ctx->pool = pool;
	ctx->task_scope = task_scope;
	ctx->state = state;
	ctx->active_count = active_count;
	ctx->slot_event = slot_event;
	ctx->cancel = cancel;

	coroutine->extended_data = ctx;
	coroutine->extended_dispose = pool_task_dispose;

	zend_hash_index_update_ptr(&cancel->inflight, (zend_ulong)(uintptr_t) state, coroutine);

	/* Hand the arena to the scope, last of all: until this line the caller still
	 * owns the snapshot and frees it on its own error paths. The guard is
	 * registered before the cancellation below, which can tear the scope down
	 * immediately. */
	pool_snapshot_guard_t *guard = emalloc(sizeof(pool_snapshot_guard_t));
	guard->base.ref_count = 1;
	guard->base.callback = pool_snapshot_guard_fire;
	guard->base.dispose = pool_snapshot_guard_dispose;
	guard->snapshot = snapshot;

	task_scope->event.add_callback(&task_scope->event, &guard->base);

	/* The flag may have been raised while this task held PREPARING, and the
	 * callback passes those by. Read it once more now that the coroutine is
	 * listed, so the request is not lost in that window. */
	if (UNEXPECTED(async_future_shared_state_is_cancel_requested(state))) {
		ZEND_ASYNC_CANCEL(coroutine, NULL, false);

		if (UNEXPECTED(EG(exception))) {
			zend_clear_exception();
		}
	}

	return POOL_TASK_SPAWNED;

spawn_failed:
	pool_worker_cancel_forget(cancel, state);

	return POOL_TASK_SPAWN_FAILED;
}

///////////////////////////////////////////////////////////
/// Pool lifecycle
///////////////////////////////////////////////////////////

/* The ABI that has zend_async_thread_pool_t::reload_ex */
#define THREAD_POOL_RELOAD_EX_ABI ((0 << 16) | (29 << 8))

typedef void (*thread_pool_retire_t)(zend_async_thread_pool_t *pool, void *arg);

static void thread_pool_close_base(zend_async_thread_pool_t *pool);
static void thread_pool_dispose_base(zend_async_thread_pool_t *pool);

static void thread_pool_count_worker(async_thread_pool_t *pool, const bool next, const int change)
{
	ASYNC_MUTEX_LOCK(pool->rotation_mutex);
	zend_atomic_int_store(&pool->live_workers, zend_atomic_int_load(&pool->live_workers) + change);

	if (next) {
		pool->next_workers += change;
	} else {
		zend_atomic_int_store(&pool->cohort_workers, zend_atomic_int_load(&pool->cohort_workers) + change);
	}

	ASYNC_MUTEX_UNLOCK(pool->rotation_mutex);
}

/**
 * Create and start a single worker thread.
 * On success, stores the thread handle in pool->workers[index] and
 * increments pool refcount (+1 for the worker).
 * With `boot` the worker belongs to pool->next_channel and settles that state
 * with the outcome of its bootloader; it takes a reference of its own.
 * Returns true on success, false on failure.
 */
static bool thread_pool_start_worker(
	async_thread_pool_t *pool, int32_t index, zend_future_shared_state_t *boot)
{
	zend_async_thread_internal_entry_t *entry = pecalloc(1, sizeof(zend_async_thread_internal_entry_t), 1);
	entry->handler = thread_pool_worker_handler;

	/* Capture the cohort channel NOW (on the spawning thread), so the worker
	 * binds to the current channel even if a later reload swaps it. The worker
	 * frees this context on exit. */
	thread_pool_worker_ctx_t *wc = pecalloc(1, sizeof(*wc), 1);
	wc->pool = pool;
	wc->boot = boot;
	wc->replacement = pool->reload_in_progress;
	entry->ctx = wc;

	if (boot != NULL) {
		wc->channel = pool->next_channel;
		async_thread_channel_addref(wc->channel);
		async_future_shared_state_addref(boot);
	} else {
		wc->channel = thread_pool_acquire_channel(pool);
	}

	/* Create thread context (no event for pool workers).
	 * start_thread will add ref for the runner. */
	zend_async_thread_context_t *context = pecalloc(1, sizeof(zend_async_thread_context_t), 1);
	ZEND_ATOMIC_INT_INIT(&context->ref_count, 0);
	ZEND_ATOMIC_INT64_INIT(&context->thread_id, 0);
	context->snapshot = NULL;
	context->bailout_error_message = NULL;
	zend_atomic_ptr_init(&context->event, NULL); /* pool workers never have an event */
	ZEND_ASYNC_THREAD_CONTEXT_EVENT_MUTEX_ALLOC(context);
	context->internal_entry = NULL; /* set by start_thread */

	/* Take the worker's pool ref BEFORE spawning. A worker can run to
	 * completion and DELREF immediately (e.g. a bootloader that throws), so
	 * its ref must already be accounted for — otherwise that DELREF drops the
	 * pool to zero and frees it before we store the handle below. */
	ZEND_THREAD_POOL_ADDREF(&pool->base);

	/* Counted before the spawn for the same reason as the ref above: the worker
	 * can run to its exit, and to its own decrement, before
	 * ZEND_ASYNC_START_THREAD returns here. */
	thread_pool_count_worker(pool, boot != NULL, 1);

	zend_async_thread_handle_t handle = ZEND_ASYNC_START_THREAD(entry, context);

	if (UNEXPECTED(handle == 0)) {
		thread_pool_count_worker(pool, boot != NULL, -1);

		if (boot != NULL) {
			async_future_shared_state_delref(boot);
		}

		thread_pool_release_channel(wc->channel);
		ZEND_THREAD_POOL_DELREF(&pool->base);
		pefree(wc, 1);
		pefree(entry, 1);
		ZEND_ASYNC_THREAD_CONTEXT_EVENT_MUTEX_FREE(context);
		pefree(context, 1);
		return false;
	}

	pool->base.workers[index] = handle;

	return true;
}

/* Wake every reload() caller queued behind the active rotation; each re-checks
 * the rotation counters and either coalesces or becomes the next rotator. */
static void thread_pool_reload_fire_waiters(async_thread_pool_t *pool)
{
	zend_async_trigger_event_t *trigger;

	ZEND_HASH_FOREACH_PTR(&pool->reload_waiters, trigger)
	{
		trigger->trigger(trigger);
	}
	ZEND_HASH_FOREACH_END();
}

/* Park the calling coroutine until the active rotation finishes (same
 * per-waiter trigger pattern as thread_channel). false = woken by exception. */
static bool thread_pool_reload_wait(async_thread_pool_t *pool)
{
	zend_async_trigger_event_t *trigger = ZEND_ASYNC_NEW_TRIGGER_EVENT();

	if (UNEXPECTED(trigger == NULL)) {
		return false;
	}

	zend_hash_index_update_ptr(&pool->reload_waiters, (zend_ulong)(uintptr_t) trigger, trigger);
	zend_async_resume_when(ZEND_ASYNC_CURRENT_COROUTINE, &trigger->base, false,
			zend_async_waker_callback_resolve, NULL);

	/* A bailout through SUSPEND would leak the trigger and leave a stale entry
	 * in reload_waiters. Catch, clean up, re-raise. */
	bool bailed = false;
	zend_try {
		ZEND_ASYNC_SUSPEND();
	} zend_catch {
		bailed = true;
	} zend_end_try();

	ZEND_ASYNC_WAKER_DESTROY(ZEND_ASYNC_CURRENT_COROUTINE);
	zend_hash_index_del(&pool->reload_waiters, (zend_ulong)(uintptr_t) trigger);
	trigger->base.dispose(&trigger->base);

	if (UNEXPECTED(bailed)) {
		zend_bailout();
	}

	return !EG(exception);
}

/* Starts the first worker of the next cohort and waits until its bootloader is through. Returns
 * false with an exception pending when it failed or the wait was cancelled. */
static bool thread_pool_try_bootloader(async_thread_pool_t *pool)
{
	zend_future_shared_state_t *boot = async_future_shared_state_create();
	zend_future_remote_t *outcome = async_new_remote_future(boot);
	zend_async_event_t *event = &outcome->future.event;

	ZEND_FUTURE_SET_USED(&outcome->future);

	if (UNEXPECTED(false == thread_pool_start_worker(pool, 0, boot))) {
		ZEND_ASYNC_EVENT_RELEASE(event);
		zend_throw_exception(async_ce_thread_pool_exception, "Failed to start worker thread", 0);
		return false;
	}

	zend_coroutine_t *coroutine = ZEND_ASYNC_CURRENT_COROUTINE;
	ZEND_ASYNC_WAKER_NEW(coroutine);
	zend_async_resume_when(coroutine, event, false, zend_async_waker_callback_resolve, NULL);
	const bool bailed = thread_pool_suspend_guarded();

	ZEND_ASYNC_WAKER_DESTROY(coroutine);
	ZEND_FUTURE_SET_EXCEPTION_CAUGHT(&outcome->future);
	ZEND_ASYNC_EVENT_RELEASE(event);

	if (UNEXPECTED(bailed)) {
		zend_bailout();
	}

	return EG(exception) == NULL;
}

/* A closure brings all it needs. The context of a C task belongs to its caller, who may count on the
 * old cohort alone running it. */
static bool thread_pool_task_is_closure(const zval *task)
{
	const zval *kind = zend_hash_index_find(Z_ARRVAL_P(task), TASK_SLOT_KIND);

	return kind != NULL && Z_LVAL_P(kind) == TASK_KIND_CLOSURE;
}

/* Ends a reload(), whatever came of it. A pool that lost its last worker meanwhile is closed, and
 * what is queued is rejected: during a rotation no worker does that. */
static void thread_pool_finish_reload(async_thread_pool_t *pool)
{
	/* Once the pair is cleared no worker touches the notify channel. */
	ASYNC_MUTEX_LOCK(pool->rotation_mutex);
	pool->reload_notify = NULL;
	pool->reload_old = NULL;
	pool->next_channel = NULL;
	pool->next_workers = 0;
	pool->rotating = false;
	const bool deserted = zend_atomic_int_load(&pool->cohort_workers) == 0;
	const bool closed = zend_atomic_int_load(&pool->base.closed);
	ASYNC_MUTEX_UNLOCK(pool->rotation_mutex);

	pool->reload_in_progress = false;
	thread_pool_reload_fire_waiters(pool);

	if (EXPECTED(!deserted)) {
		return;
	}

	/* Settling a task looks at EG(exception) for its own errors */
	zend_object *pending = EG(exception);
	EG(exception) = NULL;

	thread_pool_close(pool);
	thread_pool_drain_tasks(pool, true, NULL);

	if (pending != NULL) {
		EG(exception) = pending;
	} else if (!closed) {
		zend_throw_exception(async_ce_thread_pool_exception,
				"ThreadPool::reload() left the pool without workers", 0);
	}
}

/**
 * In-place rolling reload (blue-green). With a bootloader, one fresh worker
 * boots first, while the old ones go on; if it fails, reload() throws and
 * nothing has changed. A later one that fails only leaves. Fresh workers start on a NEW task
 * channel; the old cohort is retired by closing theirs (their receive() returns
 * false and they leave the loop). Replacements spawn 1:1 as old workers drain —
 * at most N+1 workers, no 2N spike. Runs on the calling coroutine: it awaits
 * each old worker's exit token before spawning its replacement.
 *
 * Overlapping calls serialize and coalesce: callers queued behind an active
 * rotation are all satisfied by the single follow-up rotation that starts after
 * their entry ("when my reload() returns, no live worker predates my call").
 *
 * `retire`, which may be NULL, is called when the old cohort is to leave; a
 * caller whose tasks end only on a signal gives it there.
 */
static void thread_pool_reload_impl(async_thread_pool_t *pool, thread_pool_retire_t retire, void *arg)
{
	zend_async_thread_pool_t *base = &pool->base;

	if (UNEXPECTED(zend_atomic_int_load(&base->closed))) {
		return;
	}

	if (UNEXPECTED(ZEND_ASYNC_CURRENT_COROUTINE == NULL)) {
		zend_throw_error(NULL, "ThreadPool::reload() must be called from within a coroutine");
		return;
	}

	/* The next rotation to START runs after this call entered — its completion
	 * delivers our freshness guarantee. */
	const uint64_t target = pool->rotations_started + 1;

	while (pool->reload_in_progress) {
		if (UNEXPECTED(false == thread_pool_reload_wait(pool))) {
			return; /* cancelled while queued — exception propagates */
		}

		if (pool->rotations_completed >= target) {
			return; /* coalesced onto a rotation that started after our entry */
		}

		if (UNEXPECTED(zend_atomic_int_load(&base->closed))) {
			return;
		}
	}

	pool->reload_in_progress = true;
	const uint64_t rotation = ++pool->rotations_started;

	async_thread_channel_t *old_channel = POOL_TASK_CHANNEL(pool);
	async_thread_channel_t *new_channel = async_thread_channel_create(old_channel->capacity);
	const bool try_first = pool->bootloader_snapshot != NULL;

	ASYNC_MUTEX_LOCK(pool->rotation_mutex);
	pool->rotating = true;
	pool->next_channel = try_first ? new_channel : NULL;
	ASYNC_MUTEX_UNLOCK(pool->rotation_mutex);

	if (UNEXPECTED(try_first && !thread_pool_try_bootloader(pool))) {
		thread_pool_finish_reload(pool);

		/* A worker that boots nevertheless, after a cancelled wait, leaves */
		async_thread_channel_close(new_channel);
		thread_pool_release_channel(new_channel);
		return;
	}

	/* No worker joins the current cohort until the rotation is over, so this is
	 * the most tokens there can be. */
	const int32_t max_tokens = MAX(1, zend_atomic_int_load(&pool->cohort_workers));
	async_thread_channel_t *notify = async_thread_channel_create(max_tokens);

	/* Count the cohort and publish the pair as one step, or a worker leaving in
	 * between would be waited for and never answer. Then wake the old cohort by
	 * closing its channel. A pool closed meanwhile goes through this too, so that
	 * its workers are gone when reload() returns. */
	ASYNC_MUTEX_LOCK(pool->rotation_mutex);
	const int32_t n = zend_atomic_int_load(&pool->cohort_workers);
	const bool closed = zend_atomic_int_load(&base->closed);
	int32_t started = pool->next_workers;

	pool->reload_old = old_channel;
	pool->reload_notify = notify;
	zend_atomic_ptr_store_ex(&pool->task_channel, new_channel);
	zend_atomic_int_store(&pool->cohort_workers, started);
	pool->next_channel = NULL;
	pool->next_workers = 0;
	ASYNC_MUTEX_UNLOCK(pool->rotation_mutex);

	/* The old workers may be busy for long, or at their limit of coroutines, where they leave without
	 * another look at the queue. The new channel is empty and as large, so everything fits. */
	if (EXPECTED(!closed)) {
		async_thread_channel_move(old_channel, new_channel, thread_pool_task_is_closure);
	}

	if (retire != NULL) {
		retire(base, arg);
	}

	async_thread_channel_close(old_channel);

	if (UNEXPECTED(closed)) {
		async_thread_channel_close(new_channel);
	}

	bool aborted = false;

	for (int32_t i = 0; i < n; i++) {
		/* Spawn failure or a pool closed mid-rotation degrade the replacement
		 * count, never the token accounting — old exits are still collected. */
		if (started <= i && !zend_atomic_int_load(&base->closed) && thread_pool_start_worker(pool, i, NULL)) {
			started++;
		}

		zval token;
		ZVAL_UNDEF(&token);

		if (notify->channel.receive(&notify->channel, &token, NULL)) {
			zval_ptr_dtor(&token);
			continue;
		}

		aborted = true;
		break;
	}

	/* Back to the full size, also after workers the pool had lost. One attempt for each. After an
	 * abort the old cohort still runs, so only as much as keeps the pool alive. */
	const int32_t serving = zend_atomic_int_load(&pool->cohort_workers);
	const int32_t missing = aborted ? serving == 0 : base->worker_count - serving;

	for (int32_t i = 0; i < missing && !zend_atomic_int_load(&base->closed); i++) {
		if (UNEXPECTED(false == thread_pool_start_worker(pool, i, NULL))) {
			break;
		}
	}

	/* After an abort some of the old cohort still run: their own references keep
	 * the old channel. completed is NOT moved then: a woken waiter runs the
	 * follow-up rotation and heals the partial cohort. */
	if (EXPECTED(!aborted)) {
		/* C tasks the old workers left, when they ended early by exit() for instance. Draining looks
		 * at EG(exception), where a worker that could not be started may have left one. */
		zend_object *pending = EG(exception);
		EG(exception) = NULL;
		thread_pool_drain_channel(pool, old_channel, true, NULL);
		EG(exception) = pending;
		pool->rotations_completed = rotation;
	}

	thread_pool_finish_reload(pool);
	thread_pool_release_channel(notify);
	thread_pool_release_channel(old_channel);

	/* On abort the cancellation exception propagates to the caller. */
}

static void thread_pool_reload(zend_async_thread_pool_t *base)
{
	thread_pool_reload_impl((async_thread_pool_t *) base, NULL, NULL);
}

#if ZEND_ASYNC_API_VERSION_NUMBER >= THREAD_POOL_RELOAD_EX_ABI
static void thread_pool_reload_ex(zend_async_thread_pool_t *base, zend_thread_pool_retire_t retire, void *arg)
{
	thread_pool_reload_impl((async_thread_pool_t *) base, retire, arg);
}
#endif

/* The answer of submit_internal() when the pool takes no task: after a failed bootloader an event that
 * is rejected with what the bootloader threw, as if the task had been queued in time, since the caller
 * cannot know which came first. Otherwise NULL with an exception. */
static zend_async_event_t *thread_pool_refuse_internal(async_thread_pool_t *pool)
{
	if (!zend_atomic_int_load(&pool->base.closed) || Z_ISUNDEF(pool->bootloader_exception)) {
		if (EG(exception) == NULL || EG(exception)->ce == async_ce_thread_channel_exception) {
			thread_pool_throw_closed(pool, "ThreadPool is closed");
		}
		return NULL;
	}

	if (EG(exception) != NULL) {
		/* A cancellation of the caller, for example */
		if (EG(exception)->ce != async_ce_thread_channel_exception
			&& EG(exception)->ce != async_ce_thread_pool_exception) {
			return NULL;
		}

		zend_clear_exception();
	}

	zend_object *exit_token = NULL;
	zend_object *reason = async_thread_load_exception(&pool->bootloader_exception, &exit_token);

	if (UNEXPECTED(exit_token != NULL)) {
		OBJ_RELEASE(reason);
		async_rethrow_exception(exit_token);
		return NULL;
	}

	zend_future_shared_state_t *state = async_future_shared_state_create();
	zend_future_remote_t *remote = async_new_remote_future(state);

	/* Reaches the caller through the event loop, so after it has subscribed. */
	async_future_shared_state_reject(state, reason);
	OBJ_RELEASE(reason);

	ZEND_FUTURE_SET_USED(&remote->future);
	return &remote->future.event;
}

/**
 * C-level submit. Posts a TASK_KIND_INTERNAL onto the same task_channel
 * the PHP submit uses; the worker dispatches by kind. ctx is opaque to
 * the pool — caller owns its lifecycle (success: handler frees or
 * decrefs; failure: caller cleans up after seeing NULL return).
 */
static zend_async_event_t *thread_pool_submit_internal_impl(
	zend_async_thread_pool_t *base,
	zend_thread_pool_internal_handler_t handler,
	void *ctx)
{
	async_thread_pool_t *pool = (async_thread_pool_t *) base;

	if (UNEXPECTED(zend_atomic_int_load(&pool->base.closed))) {
		return thread_pool_refuse_internal(pool);
	}

	if (UNEXPECTED(thread_pool_throw_if_no_workers(pool))) {
		return thread_pool_refuse_internal(pool);
	}

	zend_future_shared_state_t *state = async_future_shared_state_create();
	zend_future_remote_t *remote = async_new_remote_future(state);
	if (UNEXPECTED(remote == NULL)) {
		async_future_shared_state_destroy(state);
		zend_throw_exception(async_ce_thread_pool_exception, "Failed to create future", 0);
		return NULL;
	}

	/* +1 ref for the task — worker delrefs after complete/reject. */
	async_future_shared_state_addref(state);

	/* Pack: [kind=1, handler_ptr, ctx_ptr, state_ptr] */
	zval task;
	array_init_size(&task, 4);
	zval slot;
	ZVAL_LONG(&slot, TASK_KIND_INTERNAL);
	zend_hash_next_index_insert_new(Z_ARRVAL(task), &slot);
	ZVAL_LONG(&slot, (zend_long)(uintptr_t) handler);
	zend_hash_next_index_insert_new(Z_ARRVAL(task), &slot);
	ZVAL_LONG(&slot, (zend_long)(uintptr_t) ctx);
	zend_hash_next_index_insert_new(Z_ARRVAL(task), &slot);
	ZVAL_LONG(&slot, (zend_long)(uintptr_t) state);
	zend_hash_next_index_insert_new(Z_ARRVAL(task), &slot);

	if (UNEXPECTED(!thread_pool_send_task(pool, &task))) {
		zval_ptr_dtor(&task);
		async_future_shared_state_delref(state);
		ZEND_ASYNC_EVENT_RELEASE(&remote->future.event);
		return thread_pool_refuse_internal(pool);
	}

	zval_ptr_dtor(&task);
	zend_atomic_int_inc(&pool->base.pending_count);

	ZEND_FUTURE_SET_USED(&remote->future);
	return &remote->future.event;
}

zend_async_thread_pool_t *async_thread_pool_create(
	int32_t worker_count, int32_t queue_size, const zend_fcall_t *bootloader,
	bool coroutine_mode, int32_t concurrency)
{
	async_thread_pool_t *pool = pecalloc(1, sizeof(async_thread_pool_t), 1);
	pool->coroutine_mode = coroutine_mode;
	pool->concurrency = concurrency;
	ZEND_ATOMIC_INT_INIT(&pool->cancel_requested, 0);
	ZEND_ATOMIC_INT_INIT(&pool->live_workers, 0);
	ZEND_ATOMIC_INT_INIT(&pool->cohort_workers, 0);
	zend_atomic_ptr_init(&pool->task_channel, NULL);
	ASYNC_MUTEX_INIT(pool->rotation_mutex);
	zend_hash_init(&pool->reload_waiters, 0, NULL, NULL, 1);

	pool->base.worker_count = 0;
	ZEND_ATOMIC_INT_INIT(&pool->base.pending_count, 0);
	ZEND_ATOMIC_INT_INIT(&pool->base.running_count, 0);
	ZEND_ATOMIC_INT_INIT(&pool->base.completed_count, 0);
	ZEND_ATOMIC_INT_INIT(&pool->base.closed, 0);
	ZEND_ATOMIC_INT_INIT(&pool->base.ref_count, 1); /* PHP object holds 1 ref */

	/* Set method pointers */
	pool->base.close = thread_pool_close_base;
	pool->base.dispose = thread_pool_dispose_base;
	pool->base.submit_internal = thread_pool_submit_internal_impl;
	pool->base.reload = thread_pool_reload;
#if ZEND_ASYNC_API_VERSION_NUMBER >= THREAD_POOL_RELOAD_EX_ABI
	pool->base.reload_ex = thread_pool_reload_ex;
#endif

	/* Deep-copy bootloader once into a persistent snapshot reused by every
	 * worker. We stash it in `entry` because pool snapshots have no separate
	 * entry — each task brings its own. */
	pool->bootloader_snapshot = NULL;
	ZVAL_UNDEF(&pool->bootloader_exception);
	if (bootloader != NULL) {
		pool->bootloader_snapshot = async_thread_snapshot_create(bootloader, NULL, true);
		if (UNEXPECTED(pool->bootloader_snapshot == NULL)) {
			/* snapshot_create propagated an exception (e.g. captured value
			 * refused transfer). Fail construction. */
			pool->base.workers = NULL;
			return &pool->base;
		}
	}

	zend_atomic_ptr_store_ex(&pool->task_channel, async_thread_channel_create(queue_size));
	pool->base.workers = pecalloc(worker_count, sizeof(zend_async_thread_handle_t), 1);

	for (int32_t i = 0; i < worker_count; i++) {
		if (UNEXPECTED(false == thread_pool_start_worker(pool, i, NULL))) {
			pool->base.worker_count = i;
			thread_pool_close(pool);
			zend_throw_exception(async_ce_thread_pool_exception,"Failed to start worker thread", 0);
			return &pool->base;
		}

		pool->base.worker_count = i + 1;
	}

	return &pool->base;
}

/* Closes the pool, when `cohort` is given only if that is the channel in use: a worker of an older
 * cohort has no say over the workers that replaced it. `error` becomes the reason submit() gives and
 * `exception` (transferred) that of submit_internal(); both are taken over, and both may be NULL.
 * Returns whether the pool is closed as asked. */
static bool thread_pool_close_if(
	async_thread_pool_t *pool, const async_thread_channel_t *cohort, char *error, zval *exception)
{
	async_thread_channel_t *channels[2] = { NULL, NULL };

	/* In one step with a reload() that replaces the channel, so that none is left open. The next
	 * one may have a worker already. */
	ASYNC_MUTEX_LOCK(pool->rotation_mutex);
	const bool applies = cohort == NULL || cohort == POOL_TASK_CHANNEL(pool);

	if (applies) {
		if (pool->bootloader_error == NULL) {
			pool->bootloader_error = error;
			error = NULL;

			if (exception != NULL) {
				ZVAL_COPY_VALUE(&pool->bootloader_exception, exception);
				exception = NULL;
			}
		}

		zend_atomic_int_store(&pool->base.closed, 1);
		channels[0] = POOL_TASK_CHANNEL(pool);
		channels[1] = pool->next_channel;

		for (int i = 0; i < 2; i++) {
			if (channels[i] != NULL) {
				async_thread_channel_addref(channels[i]);
			}
		}
	}

	ASYNC_MUTEX_UNLOCK(pool->rotation_mutex);

	if (error != NULL) {
		pefree(error, 1);
	}

	if (exception != NULL) {
		async_thread_release_transferred_zval(exception);
	}

	/* Workers see closed on next recv and exit */
	for (int i = 0; i < 2; i++) {
		if (channels[i] != NULL) {
			async_thread_channel_close(channels[i]);
			thread_pool_release_channel(channels[i]);
		}
	}

	return applies;
}

static void thread_pool_close(async_thread_pool_t *pool)
{
	thread_pool_close_if(pool, NULL, NULL, NULL);
}

/* A worker of `cohort` ends the pool: its queue is rejected with `reason`. */
static void thread_pool_close_cohort(
	async_thread_pool_t *pool, async_thread_channel_t *cohort, zend_object *reason, const bool boot_failed)
{
	char *error = NULL;
	zval exception;
	ZVAL_UNDEF(&exception);

	if (boot_failed) {
		async_thread_transfer_exception(&exception, reason);

		zval rv;
		const zval *message =
			zend_read_property_ex(reason->ce, reason, ZSTR_KNOWN(ZEND_STR_MESSAGE), 1, &rv);

		error = pestrdup(Z_TYPE_P(message) == IS_STRING ? Z_STRVAL_P(message) : "ThreadPool bootloader failed", 1);
	}

	if (thread_pool_close_if(pool, cohort, error, boot_failed ? &exception : NULL)) {
		thread_pool_drain_channel(pool, cohort, true, reason);
	}
}

static void thread_pool_close_base(zend_async_thread_pool_t *base)
{
	thread_pool_close((async_thread_pool_t *) base);
}

/**
 * Drain remaining tasks from channel buffer.
 * @param reject       If true, reject each task's future with an exception.
 *                     If false, just release the shared_state ref (for destroy path).
 * @param reject_with  Exception to reject with (borrowed). If NULL, a generic
 *                     "cancelled before execution" exception is synthesized per task.
 *                     Used to propagate the real bootloader-transfer error.
 */
static void thread_pool_drain_channel(
	async_thread_pool_t *pool, async_thread_channel_t *ch, bool reject, zend_object *reject_with)
{
	while (true) {
		/* Pop under the channel mutex: cancel() drains concurrently with
		 * worker threads still inside recv(), so a raw buffer access races
		 * them and corrupts the circular buffer. Process the task after
		 * unlocking — the body never re-enters the channel. */
		zval persistent_task;
		ASYNC_MUTEX_LOCK(ch->mutex);
		if (circular_buffer_is_not_empty(&ch->buffer) == false
			|| circular_buffer_pop(&ch->buffer, &persistent_task) != SUCCESS) {
			ASYNC_MUTEX_UNLOCK(ch->mutex);
			break;
		}
		ASYNC_MUTEX_UNLOCK(ch->mutex);

		/* Read as it lies there: loading the arguments could run an autoloader.
		 * Branch on kind to free the right payload. Both kinds share
		 * slot[3] = state_ptr. */
		const zval *kind_zv = zend_hash_index_find(Z_ARRVAL(persistent_task), TASK_SLOT_KIND);
		const zend_long kind = (kind_zv != NULL && Z_TYPE_P(kind_zv) == IS_LONG)
			? Z_LVAL_P(kind_zv) : TASK_KIND_CLOSURE;

		if (kind == TASK_KIND_INTERNAL) {
			/* Internal task — handler never ran. ctx is caller-owned;
			 * pool doesn't touch it. The shared_state's callbacks fire
			 * via reject below so the caller observes cancellation. */
		} else {
			/* Closure task — slot[1] is the snapshot. */
			const zval *snapshot_zv =
				zend_hash_index_find(Z_ARRVAL(persistent_task), TASK_SLOT_PAYLOAD_A);
			if (snapshot_zv != NULL && Z_TYPE_P(snapshot_zv) == IS_LONG) {
				async_thread_snapshot_t *snapshot =
					(async_thread_snapshot_t *)(uintptr_t) Z_LVAL_P(snapshot_zv);
				async_thread_snapshot_destroy(snapshot);
			}
		}

		const zval *state_zv = zend_hash_index_find(Z_ARRVAL(persistent_task), TASK_SLOT_STATE);
		if (state_zv != NULL && Z_TYPE_P(state_zv) == IS_LONG) {
			zend_future_shared_state_t *state =
				(zend_future_shared_state_t *)(uintptr_t) Z_LVAL_P(state_zv);

			if (reject) {
				if (reject_with != NULL) {
					async_future_shared_state_reject(state, reject_with);
				} else {
					thread_pool_reject_cancelled(state);
				}
			}

			async_future_shared_state_delref(state);
		}

		zend_atomic_int_dec(&pool->base.pending_count);
		async_thread_release_transferred_zval(&persistent_task);
	}
}

/* The same for the channel new tasks go to */
static void thread_pool_drain_tasks(async_thread_pool_t *pool, bool reject, zend_object *reject_with)
{
	async_thread_channel_t *channel = thread_pool_acquire_channel(pool);

	if (channel != NULL) {
		thread_pool_drain_channel(pool, channel, reject, reject_with);
		thread_pool_release_channel(channel);
	}
}

/**
 * Destroy the real pool. Called when ref_count reaches 0.
 * By this point all workers have exited and released their refs.
 */
static void thread_pool_destroy(async_thread_pool_t *pool)
{
	thread_pool_drain_tasks(pool, false, NULL);

	async_thread_channel_t *channel = POOL_TASK_CHANNEL(pool);

	if (channel != NULL) {
		channel->channel.event.dispose(&channel->channel.event);
		zend_atomic_ptr_store_ex(&pool->task_channel, NULL);
	}

	/* Left by a reload() that a fatal error cut off */
	if (UNEXPECTED(pool->reload_notify != NULL)) {
		thread_pool_release_channel(pool->reload_notify);
		thread_pool_release_channel(pool->reload_old);
	}

	if (UNEXPECTED(pool->next_channel != NULL)) {
		thread_pool_release_channel(pool->next_channel);
	}

	zend_hash_destroy(&pool->reload_waiters);
	ASYNC_MUTEX_DESTROY(pool->rotation_mutex);

	if (pool->base.workers != NULL) {
		pefree(pool->base.workers, 1);
		pool->base.workers = NULL;
	}

	if (pool->bootloader_snapshot != NULL) {
		async_thread_snapshot_destroy(pool->bootloader_snapshot);
		pool->bootloader_snapshot = NULL;
	}

	if (pool->bootloader_error != NULL) {
		pefree(pool->bootloader_error, 1);
		pool->bootloader_error = NULL;
	}

	if (!Z_ISUNDEF(pool->bootloader_exception)) {
		async_thread_release_transferred_zval(&pool->bootloader_exception);
		ZVAL_UNDEF(&pool->bootloader_exception);
	}

	pefree(pool, 1);
}

static zend_always_inline void thread_pool_dispose_base(zend_async_thread_pool_t *base)
{
	thread_pool_destroy((async_thread_pool_t *) base);
}

///////////////////////////////////////////////////////////
/// PHP object lifecycle
///////////////////////////////////////////////////////////

static zend_object *thread_pool_create_object(zend_class_entry *ce)
{
	thread_pool_object_t *obj = zend_object_alloc(sizeof(thread_pool_object_t), ce);
	zend_object_std_init(&obj->std, ce);
	obj->std.handlers = &thread_pool_handlers;
	obj->pool = NULL;
	return &obj->std;
}

static void thread_pool_free_object(zend_object *object)
{
	thread_pool_object_t *obj = ASYNC_THREAD_POOL_FROM_OBJ(object);

	if (obj->pool != NULL) {
		/* Close channel so workers exit their receive loop */
		thread_pool_close(obj->pool);

		/* Drop PHP object's ref on the pool.
		 * Workers hold their own refs — when the last worker finishes
		 * and does ZEND_THREAD_POOL_DELREF, pool refcount reaches 0 and
		 * thread_pool_destroy releases pool's refs on worker events. */
		ZEND_THREAD_POOL_DELREF(&obj->pool->base);
		obj->pool = NULL;
	}

	zend_object_std_dtor(object);
}

///////////////////////////////////////////////////////////
/// PHP Methods
///////////////////////////////////////////////////////////

METHOD(__construct)
{
	zend_long workers = 0;
	zend_long queue_size = 0;
	zval *bootloader_zv = NULL;
	bool coroutine_mode = false;
	zend_long concurrency = 0;

	ZEND_PARSE_PARAMETERS_START(0, 5)
		Z_PARAM_OPTIONAL
		Z_PARAM_LONG(workers)
		Z_PARAM_LONG(queue_size)
		Z_PARAM_OBJECT_OF_CLASS_OR_NULL(bootloader_zv, zend_ce_closure)
		Z_PARAM_BOOL(coroutine_mode)
		Z_PARAM_LONG(concurrency)
	ZEND_PARSE_PARAMETERS_END();

#ifndef ZTS
	zend_throw_exception(async_ce_thread_pool_exception,
		"ThreadPool requires a Thread-Safe (ZTS) PHP build", 0);
	RETURN_THROWS();
#endif

	if (workers < 0 || workers > INT32_MAX) {
		zend_argument_value_error(1, "must be between 0 and %d", INT32_MAX);
		RETURN_THROWS();
	}

	if (workers == 0) {
		/* Auto-detect: same source as Async\available_parallelism(). Floor
		 * at 1 if the reactor reports 0 (defensive — should not happen). */
		zend_long detected = zend_async_available_parallelism_fn != NULL
			? (zend_long) ZEND_ASYNC_AVAILABLE_PARALLELISM() : 0;
		workers = detected > 0 ? detected : 1;
	}

	if (queue_size > INT32_MAX) {
		zend_argument_value_error(2, "must be between 0 and %d", INT32_MAX);
		RETURN_THROWS();
	}

	if (concurrency < 0 || concurrency > INT32_MAX) {
		zend_argument_value_error(5, "must be between 0 and %d", INT32_MAX);
		RETURN_THROWS();
	}

	if (queue_size <= 0) {
		/* Saturate default (4 * workers) instead of wrapping. */
		queue_size = (workers > INT32_MAX / 4) ? INT32_MAX : workers * 4;
	}

	zend_fcall_t boot, *boot_ptr = NULL;
	if (bootloader_zv != NULL
		&& zend_fcall_info_init(bootloader_zv, 0, &boot.fci, &boot.fci_cache, NULL, NULL) == SUCCESS) {
		boot_ptr = &boot;
	}

	thread_pool_object_t *obj = ASYNC_THREAD_POOL_FROM_OBJ(Z_OBJ_P(ZEND_THIS));
	obj->pool = (async_thread_pool_t *) async_thread_pool_create(
		(int32_t) workers, (int32_t) queue_size, boot_ptr, coroutine_mode,
		(int32_t) concurrency);

	if (UNEXPECTED(EG(exception))) {
		/* Factory failure (e.g. bootloader deep-copy refused a captured value).
		 * Pool wrapper is already wired into obj->pool, but in a partial state —
		 * thread_pool_free_object will tear it down via thread_pool_close +
		 * destroy, which is safe (close is idempotent; destroy frees what
		 * exists). */
		RETURN_THROWS();
	}
}

METHOD(submit)
{
	zend_fcall_info fci;
	zend_fcall_info_cache fcc;
	zval *args = NULL;
	int args_count = 0;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_FUNC(fci, fcc)
		Z_PARAM_VARIADIC('+', args, args_count)
	ZEND_PARSE_PARAMETERS_END();

	async_thread_pool_t *pool = THIS_POOL();

	if (UNEXPECTED(pool == NULL)) {
		zend_throw_exception(async_ce_thread_pool_exception, "ThreadPool not initialized", 0);
		RETURN_THROWS();
	}

	if (UNEXPECTED(zend_atomic_int_load(&pool->base.closed))) {
		thread_pool_throw_closed(pool, "ThreadPool is closed");
		RETURN_THROWS();
	}

	if (UNEXPECTED(thread_pool_throw_if_no_workers(pool))) {
		RETURN_THROWS();
	}

	/* channel.send may suspend on a full buffer — needs a live coroutine. */
	ZEND_ASYNC_SCHEDULER_INIT();

	if (UNEXPECTED(EG(exception) != NULL)) {
		RETURN_THROWS();
	}

	/* 1. Create snapshot — deep-copies closure op_array + bound vars */
	const zend_fcall_t fcall = { .fci = fci, .fci_cache = fcc };
	async_thread_snapshot_t *snapshot = async_thread_snapshot_create(&fcall, NULL, false);

	if (UNEXPECTED(snapshot == NULL)) {
		zend_throw_exception(async_ce_thread_pool_exception, "Failed to create task snapshot", 0);
		RETURN_THROWS();
	}

	/* 2. Create shared_state + remote_future (holds trigger in parent thread) */
	zend_future_shared_state_t *state = async_future_shared_state_create();
	zend_future_remote_t *remote = async_new_remote_future(state);

	if (UNEXPECTED(remote == NULL)) {
		async_thread_snapshot_destroy(snapshot);
		async_future_shared_state_destroy(state);
		zend_throw_exception(async_ce_thread_pool_exception, "Failed to create future", 0);
		RETURN_THROWS();
	}

	/* +1 ref for the task — worker will delref after complete/reject */
	async_future_shared_state_addref(state);

	/* 3. Pack task: [kind=0, snapshot_ptr, args_array, state_ptr] */
	zval task;
	array_init_size(&task, 4);

	zval kind_zv;
	ZVAL_LONG(&kind_zv, TASK_KIND_CLOSURE);
	zend_hash_next_index_insert_new(Z_ARRVAL(task), &kind_zv);

	zval snapshot_zv;
	ZVAL_LONG(&snapshot_zv, (zend_long)(uintptr_t) snapshot);
	zend_hash_next_index_insert_new(Z_ARRVAL(task), &snapshot_zv);

	zval args_arr;
	array_init_size(&args_arr, args_count);
	for (int i = 0; i < args_count; i++) {
		zval arg_copy;
		ZVAL_COPY(&arg_copy, &args[i]);
		zend_hash_next_index_insert_new(Z_ARRVAL(args_arr), &arg_copy);
	}
	zend_hash_next_index_insert_new(Z_ARRVAL(task), &args_arr);

	zval state_zv;
	ZVAL_LONG(&state_zv, (zend_long)(uintptr_t) state);
	zend_hash_next_index_insert_new(Z_ARRVAL(task), &state_zv);

	/* 4. Send through channel (may suspend if full — backpressure) */
	if (!thread_pool_send_task(pool, &task)) {
		zval_ptr_dtor(&task);
		async_thread_snapshot_destroy(snapshot);
		async_future_shared_state_delref(state);
		ZEND_ASYNC_EVENT_RELEASE(&remote->future.event);
		thread_pool_throw_closed(pool, "ThreadPool is closed");
		RETURN_THROWS();
	}

	zval_ptr_dtor(&task);
	zend_atomic_int_inc(&pool->base.pending_count);

	/* 4. Return Future PHP object */
	ZEND_FUTURE_SET_USED(&remote->future);
	zend_object *future_obj = async_new_future_obj(&remote->future);
	RETURN_OBJ(future_obj);
}

METHOD(map)
{
	zval *items;
	zend_fcall_info fci;
	zend_fcall_info_cache fcc;

	ZEND_PARSE_PARAMETERS_START(2, 2)
		Z_PARAM_ARRAY(items)
		Z_PARAM_FUNC(fci, fcc)
	ZEND_PARSE_PARAMETERS_END();

	async_thread_pool_t *pool = THIS_POOL();

	if (UNEXPECTED(pool == NULL)) {
		zend_throw_exception(async_ce_thread_pool_exception, "ThreadPool not initialized", 0);
		RETURN_THROWS();
	}

	if (UNEXPECTED(zend_atomic_int_load(&pool->base.closed))) {
		thread_pool_throw_closed(pool, "ThreadPool is closed");
		RETURN_THROWS();
	}

	if (UNEXPECTED(thread_pool_throw_if_no_workers(pool))) {
		RETURN_THROWS();
	}

	/* See submit() — channel.send may suspend on backpressure. */
	ZEND_ASYNC_SCHEDULER_INIT();

	if (UNEXPECTED(EG(exception) != NULL)) {
		RETURN_THROWS();
	}

	HashTable *ht = Z_ARRVAL_P(items);
	uint32_t count = zend_hash_num_elements(ht);

	if (count == 0) {
		array_init(return_value);
		return;
	}

	/* Submit a task for each item, collecting futures keyed by original keys */
	zval futures_arr;
	array_init_size(&futures_arr, count);

	zend_string *str_key;
	zend_ulong num_key;
	zval *item;

	ZEND_HASH_FOREACH_KEY_VAL(ht, num_key, str_key, item) {
		const zend_fcall_t fcall = { .fci = fci, .fci_cache = fcc };
		async_thread_snapshot_t *snapshot = async_thread_snapshot_create(&fcall, NULL, false);

		if (UNEXPECTED(snapshot == NULL)) {
			zval_ptr_dtor(&futures_arr);
			zend_throw_exception(async_ce_thread_pool_exception, "Failed to create task snapshot", 0);
			RETURN_THROWS();
		}

		zend_future_shared_state_t *state = async_future_shared_state_create();
		zend_future_remote_t *remote = async_new_remote_future(state);

		if (UNEXPECTED(remote == NULL)) {
			async_thread_snapshot_destroy(snapshot);
			async_future_shared_state_destroy(state);
			zval_ptr_dtor(&futures_arr);
			zend_throw_exception(async_ce_thread_pool_exception, "Failed to create future", 0);
			RETURN_THROWS();
		}

		async_future_shared_state_addref(state);

		/* Pack task: [kind=0, snapshot_ptr, args_array(1 item), state_ptr] */
		zval task;
		array_init_size(&task, 4);

		zval kind_zv;
		ZVAL_LONG(&kind_zv, TASK_KIND_CLOSURE);
		zend_hash_next_index_insert_new(Z_ARRVAL(task), &kind_zv);

		zval snapshot_zv;
		ZVAL_LONG(&snapshot_zv, (zend_long)(uintptr_t) snapshot);
		zend_hash_next_index_insert_new(Z_ARRVAL(task), &snapshot_zv);

		zval args_arr;
		array_init_size(&args_arr, 1);
		zval arg_copy;
		ZVAL_COPY(&arg_copy, item);
		zend_hash_next_index_insert_new(Z_ARRVAL(args_arr), &arg_copy);
		zend_hash_next_index_insert_new(Z_ARRVAL(task), &args_arr);

		zval state_zv;
		ZVAL_LONG(&state_zv, (zend_long)(uintptr_t) state);
		zend_hash_next_index_insert_new(Z_ARRVAL(task), &state_zv);

		if (!thread_pool_send_task(pool, &task)) {
			zval_ptr_dtor(&task);
			async_thread_snapshot_destroy(snapshot);
			async_future_shared_state_delref(state);
			ZEND_ASYNC_EVENT_RELEASE(&remote->future.event);
			zval_ptr_dtor(&futures_arr);
			thread_pool_throw_closed(pool, "ThreadPool is closed");
			RETURN_THROWS();
		}

		zval_ptr_dtor(&task);
		zend_atomic_int_inc(&pool->base.pending_count);

		ZEND_FUTURE_SET_USED(&remote->future);
		zend_object *future_obj = async_new_future_obj(&remote->future);

		zval future_zv;
		ZVAL_OBJ(&future_zv, future_obj);

		if (str_key) {
			zend_hash_add_new(Z_ARRVAL(futures_arr), str_key, &future_zv);
		} else {
			zend_hash_index_add_new(Z_ARRVAL(futures_arr), num_key, &future_zv);
		}
	} ZEND_HASH_FOREACH_END();

	/* Await all futures */
	HashTable *results = zend_new_array(count);

	async_await_futures(&futures_arr,
						(int) count,
						false,
						NULL,
						0,
						0,
						results,
						NULL,
						false,
						true);

	zval_ptr_dtor(&futures_arr);

	if (EG(exception)) {
		zend_array_release(results);
		RETURN_THROWS();
	}

	RETURN_ARR(results);
}

METHOD(close)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_thread_pool_t *pool = THIS_POOL();
	if (pool != NULL) {
		thread_pool_close(pool);
	}
}

METHOD(cancel)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_thread_pool_t *pool = THIS_POOL();
	if (pool == NULL) {
		return;
	}

	/* Order matters: flag before close so workers see it on wakeup. */
	zend_atomic_int_store(&pool->cancel_requested, 1);
	thread_pool_close(pool);
	/* Reject queued (not-yet-picked-up) tasks. In-flight: sync runs to
	 * completion (not preemptible), coroutine dies via scope cascade. */
	thread_pool_drain_tasks(pool, /*reject*/ true, NULL);
}

METHOD(isClosed)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_thread_pool_t *pool = THIS_POOL();
	RETURN_BOOL(pool == NULL || zend_atomic_int_load(&pool->base.closed));
}

METHOD(getPendingCount)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_thread_pool_t *pool = THIS_POOL();
	RETURN_LONG(pool ? zend_atomic_int_load(&pool->base.pending_count) : 0);
}

METHOD(getRunningCount)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_thread_pool_t *pool = THIS_POOL();
	RETURN_LONG(pool ? zend_atomic_int_load(&pool->base.running_count) : 0);
}

METHOD(getCompletedCount)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_thread_pool_t *pool = THIS_POOL();
	RETURN_LONG(pool ? zend_atomic_int_load(&pool->base.completed_count) : 0);
}

METHOD(getWorkerCount)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_thread_pool_t *pool = THIS_POOL();
	RETURN_LONG(pool ? zend_atomic_int_load(&pool->live_workers) : 0);
}

METHOD(reload)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_thread_pool_t *pool = THIS_POOL();

	if (UNEXPECTED(pool == NULL)) {
		zend_throw_exception(async_ce_thread_pool_exception, "ThreadPool not initialized", 0);
		RETURN_THROWS();
	}

	if (UNEXPECTED(pool->base.reload == NULL)) {
		zend_throw_exception(async_ce_thread_pool_exception,
				"This thread pool does not support reload()", 0);
		RETURN_THROWS();
	}

	pool->base.reload(&pool->base);
}

///////////////////////////////////////////////////////////
/// Class registration
///////////////////////////////////////////////////////////

void async_register_thread_pool_ce(void)
{
	async_ce_thread_pool = register_class_Async_ThreadPool();
	async_ce_thread_pool->create_object = thread_pool_create_object;

	memcpy(&thread_pool_handlers, &std_object_handlers, sizeof(zend_object_handlers));
	thread_pool_handlers.offset = offsetof(thread_pool_object_t, std);
	thread_pool_handlers.free_obj = thread_pool_free_object;
	async_ce_thread_pool->default_object_handlers = &thread_pool_handlers;

	async_ce_thread_pool_exception = register_class_Async_ThreadPoolException(zend_ce_exception);
}
