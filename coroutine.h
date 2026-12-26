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
#ifndef COROUTINE_H
#define COROUTINE_H

#include "php_async_api.h"
#include <Zend/zend_fibers.h>
#include <Zend/zend_async_API.h>

/* Fiber context structure for pooling */
typedef struct _async_fiber_context_s async_fiber_context_t;

struct _async_fiber_context_s
{
	/* Native C fiber context (stack + registers) for child/pooled fibers.
	 * Must remain the first member because fiber_context_cleanup() casts
	 * zend_fiber_context * back to async_fiber_context_t *. */
	zend_fiber_context context;

	/* Zend fiber context used for switching and observer identity.
	 * Points to &this->context for child/pooled fibers, or directly to
	 * EG(main_fiber_context) for the main coroutine so the main execution
	 * thread keeps a single stable observer identity across scheduler
	 * activation and shutdown. */
	zend_fiber_context *zend_context;

	/* What fiber.stack_size was when the stack was made */
	size_t stack_size;

	/* Active fiber VM stack */
	zend_vm_stack vm_stack;

	/* Current Zend VM execute data */
	zend_execute_data *execute_data;

	/* Flags from enum zend_fiber_flag */
	uint8_t flags;
};

typedef struct _async_coroutine_s async_coroutine_t;

ZEND_STACK_ALIGNED void async_coroutine_execute(async_coroutine_t *coroutine);
PHP_ASYNC_API extern zend_class_entry *async_ce_coroutine;

struct _async_coroutine_s
{

	/* Basic structure for coroutine. */
	zend_coroutine_t coroutine;

	/* Embedded waker (always allocated, no malloc needed) */
	zend_async_waker_t waker;

	/* Reference to fiber context */
	async_fiber_context_t *fiber_context;

	/* deferred cancellation object. */
	zend_object *deferred_cancellation;

	/* Finally handlers array (zval callables) - lazy initialization */
	HashTable *finally_handlers;

	/* Background work set by C code (async_coroutine_set_background()): the script does not
	 * wait for it, and it is cancelled once no other coroutine is left. */
	bool background;

	/* Resumed with the exit token by async_coroutine_terminate(): its unwind is not an exit(). */
	bool terminated;

	/* A cancellation was thrown into the started coroutine. ZEND_COROUTINE_F_CANCELLED does not tell:
	 * a safe cancellation, which only makes a zombie, sets it too. */
	bool cancellation_thrown;

	/* Its scope was cancelled or disposed on request while it ran. A zombie without this flag is a
	 * neighbour of a coroutine that failed: nobody closed its scope, and it still counts as work the
	 * process waits for. */
	bool scope_closed;

	/* A zombie the scheduler has told to end because no active coroutine was left: it is told once,
	 * and terminated if it outlives async.shutdown_grace. */
	bool orphan_cancelled;

	/* Listed in ASYNC_G(unobserved_exceptions): finished with an exception that waits for await()
	 * while the handle is kept. */
	bool exception_unobserved;

	/* Runs finally() handlers, or was started in a graceful shutdown by a coroutine that does. The shutdown lets it
	 * start and gives it async.shutdown_grace before it is cancelled: the code that queued the handlers may be the
	 * very code whose exception or exit() began the shutdown. */
	bool runs_finally_handlers;

	/* An object went while an exception unwound the coroutine, and cancelled it: a Scope or a TaskGroup. The
	 * cancellation this left in `coroutine.exception` counts only if the exception is caught. */
	bool cancelled_while_unwinding;

	/* The handlers of its scope have had the exception it ends with, and none has taken it: they are not called again. */
	bool exception_refused;

	/* The end of the script has told the code to end that waits in this finished coroutine: see
	 * async_coroutine_is_end_waiting(). */
	bool end_cancelled;

	/* How many await functions that collect errors instead of throwing them were given this coroutine and had
	 * enough results before it ended: an exception it still throws counts as handled if there is one. */
	uint32_t late_error_ignored;

	/* PHP object handle. */
	zend_object std;
};

typedef struct _finally_handlers_context_s finally_handlers_context_t;

// Structure for finally handlers context
struct _finally_handlers_context_s
{
	/* What the handlers belong to when it is not a coroutine: a scope, a TaskGroup, a thread. */
	void *target;
	/* The coroutine the handlers belong to, or NULL. */
	async_coroutine_t *coroutine;

	zend_async_scope_t *scope;
	HashTable *finally_handlers;
	zend_object *composite_exception;
	void (*dtor)(finally_handlers_context_t *context);
	uint32_t params_count;
	zval params[1];
};

zend_async_waker_t *async_waker_new(zend_coroutine_t *coroutine);
void async_waker_destroy(zend_coroutine_t *coroutine);
void async_register_coroutine_ce(void);
zend_coroutine_t *async_new_coroutine(zend_async_scope_t *scope);
void async_coroutine_cleanup(zend_fiber_context *context);
void async_coroutine_finalize(async_coroutine_t *coroutine);
void async_coroutine_set_background(async_coroutine_t *coroutine);
void async_coroutine_finalize_from_scheduler(async_coroutine_t *coroutine);
bool async_coroutine_suspend(const bool from_main, const bool is_bailout);
void async_coroutine_report_unobserved_exceptions(bool use_handler);
void async_coroutine_unobserved_exceptions_dtor(void);
/* Lists a finished coroutine or Future whose exception nobody has taken yet: the end of the request reports it.
 * The list has no reference: the event leaves it before it is freed. */
void async_track_unobserved_exception(zend_async_event_t *event);
void async_untrack_unobserved_exception(zend_async_event_t *event);
/* Whether a PHP handler can still be called. */
bool async_can_report_exception(void);
/* Reports as an uncaught exception, outside of any PHP code: set_exception_handler(), else a fatal error. Takes the
 * reference. */
void async_report_unobserved_exception(zend_object *exception, bool use_handler);
/* Whether the coroutine was told to end. One that a safe cancellation has left running was not. */
static zend_always_inline bool async_coroutine_is_told_to_end(const zend_coroutine_t *coroutine)
{
	return ZEND_COROUTINE_IS_CANCELLED(coroutine)
			&& (false == ZEND_COROUTINE_IS_ZOMBIE(coroutine) || ((const async_coroutine_t *) coroutine)->cancellation_thrown);
}

/* Whether code of the script still waits in a finished coroutine: an exception handler of its scope, an output callback. */
static zend_always_inline bool async_coroutine_is_end_waiting(const zend_coroutine_t *coroutine)
{
	return ZEND_COROUTINE_IS_FINISHED(coroutine)
			&& (coroutine->waker->status == ZEND_ASYNC_WAKER_WAITING || coroutine->waker->status == ZEND_ASYNC_WAKER_QUEUED);
}

bool async_event_is_coroutine(const zend_async_event_t *event);
bool async_coroutine_resume(zend_coroutine_t *coroutine, zend_object *error, const bool transfer_error);
bool async_coroutine_cancel(zend_coroutine_t *zend_coroutine,
							zend_object *error,
							bool transfer_error,
							const bool is_safely);

/* Throws the cancellation that came while the coroutine was protected from it, if there was one. */
void async_coroutine_throw_deferred_cancellation(async_coroutine_t *coroutine);

/* See zend_async_hold_cancellation_t. */
bool async_hold_cancellation(bool hold);

/**
 * End `coroutine` although it catches its cancellation.
 *
 * A coroutine that never ran is cancelled. A started one loses its cancellation
 * protection and is resumed with `exit_token`, an UnwindExit object the caller
 * owns: catch blocks do not take it and finally blocks do not run; destructors
 * do. Its awaiters see an AsyncCancellation. In a finished one that ends the
 * code of the script that still waits in it.
 * Nothing ends inside this call: the coroutine unwinds when the scheduler next resumes it,
 * and a destructor that suspends keeps it alive until it is terminated again.
 */
void async_coroutine_terminate(zend_coroutine_t *coroutine, zend_object *exit_token);

bool async_coroutine_context_set(zend_coroutine_t *z_coroutine, zval *key, zval *value);
bool async_coroutine_context_get(zend_coroutine_t *z_coroutine, zval *key, zval *result);
bool async_coroutine_context_has(zend_coroutine_t *z_coroutine, zval *key);
bool async_coroutine_context_delete(zend_coroutine_t *z_coroutine, zval *key);
/* Whether what the current coroutine starts belongs to finally() handlers that a graceful shutdown lets run. Not once
 * the grace is over: a chain of coroutines that start one another would never end. */
bool async_in_finally_handlers(void);

/* A scope that goes with its Scope object cancels the running coroutine too when that runs in the scope. The two calls
 * enclose the disposal. The cancellation is dropped when the function of the coroutine is over or the coroutine has
 * been cancelled before. */
typedef struct
{
	zend_coroutine_t *coroutine;
	zend_object *exception;
	bool was_cancelled;
	/* async_coroutine_t::cancelled_while_unwinding, which belongs to `exception`. */
	bool was_marked;
} async_coroutine_disposal_t;

void async_coroutine_disposal_begin(async_coroutine_disposal_t *disposal);
void async_coroutine_disposal_end(const async_coroutine_disposal_t *disposal);

bool async_call_finally_handlers(HashTable *finally_handlers, finally_handlers_context_t *context, int32_t priority);

#endif // COROUTINE_H
