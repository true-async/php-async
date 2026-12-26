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
#ifndef PHP_SCHEDULER_H
#define PHP_SCHEDULER_H

#include <Zend/zend_fibers.h>

/* Fiber context pool configuration */
#define ASYNC_FIBER_POOL_SIZE 4

BEGIN_EXTERN_C()

void async_scheduler_startup(void);
void async_scheduler_shutdown(void);

bool start_graceful_shutdown(void);

/**
 * Start the graceful shutdown with a caller-supplied cancellation.
 *
 * Every running coroutine is cancelled with `cancellation`, an instance of
 * Async\AsyncCancellation owned by the caller; NULL selects the default
 * "Graceful shutdown" exception. A shutdown already in progress keeps its
 * own cancellation and the argument is ignored.
 */
bool start_graceful_shutdown_with(zend_object *cancellation);

/* Whether the frame is the one below the function of a coroutine. */
bool async_is_root_frame(const zend_execute_data *execute_data);

bool async_scheduler_launch(void);

/**
 * Coroutines that are resumed between these two calls wake in the order in which they began to wait, as those that the
 * event loop resumes do: their events are cleaned up afterwards, not under the loop over the callbacks. Nothing that
 * may wait runs in between.
 *
 * @return For async_scheduler_notify_end()
 */
bool async_scheduler_notify_begin(void);
void async_scheduler_notify_end(bool was_in_scheduler_context);
/**
 * A function that is called when control needs to be transferred from a coroutine to the Scheduler.
 * In reality, no context switch occurs.
 * The Scheduler's logic runs directly within the coroutine that called suspend.
 */
bool async_scheduler_coroutine_suspend(void);
bool async_scheduler_main_coroutine_suspend(bool with_bailout);
bool async_coroutine_flush_output(void);
bool async_scheduler_flush_output_at_shutdown(void);
bool async_scheduler_coroutine_enqueue(zend_coroutine_t *coroutine);
void bailout_all_coroutines(void);

/* Stops the grace timer of the graceful shutdown, if one runs. */
void async_shutdown_timer_stop(void);

/* Fiber context creation */
async_fiber_context_t *async_fiber_context_create(void);

/* Run fn(arg) on the main coroutine's (OS thread) stack. Registered as
 * zend_async_call_on_main_stack_fn so foreign calls (JNI/FFI) made from a
 * coroutine execute on the stack the OS/runtime knows about. */
void async_call_on_main_stack(void (*fn)(void *), void *arg);

END_EXTERN_C()

#endif // PHP_SCHEDULER_H
