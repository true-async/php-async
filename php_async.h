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
#ifndef PHP_ASYNC_H
#define PHP_ASYNC_H

#include <php.h>
#include <Zend/zend_atomic.h>

#ifdef PHP_WIN32
#include "libuv/uv.h"
#else
#include <uv.h>
#endif

#include "coroutine.h"
#include "internal/circular_buffer.h"

#ifdef PHP_WIN32

#else

#endif

extern zend_module_entry async_module_entry;
#define phpext_async_ptr &async_module_entry

#include "php_async_api.h"

PHP_ASYNC_API extern zend_class_entry *async_ce_awaitable;
PHP_ASYNC_API extern zend_class_entry *async_ce_completable;
PHP_ASYNC_API extern zend_class_entry *async_ce_timeout;
PHP_ASYNC_API extern zend_class_entry *async_ce_signal;
PHP_ASYNC_API extern zend_class_entry *async_ce_circuit_breaker_state;
PHP_ASYNC_API extern zend_class_entry *async_ce_circuit_breaker;
PHP_ASYNC_API extern zend_class_entry *async_ce_filesystem_event;
PHP_ASYNC_API extern zend_class_entry *async_ce_fs_watcher;
PHP_ASYNC_API extern zend_class_entry *async_ce_circuit_breaker_strategy;

#define PHP_ASYNC_NAME "true_async"
#define PHP_ASYNC_VERSION "1.1.6"
#define PHP_ASYNC_NAME_VERSION "true async v1.1.6"

#define REACTOR_CHECK_INTERVAL (100 * 1000000) // ms in nanoseconds

typedef struct
{
	// The first field must be a reference to a Zend object.
	zend_object *std;
	zend_async_event_dispose_t prev_dispose;
} async_timeout_ext_t;

/**
 * Structure of an Awaitable interface object that holds a reference to an event object.
 */
typedef struct
{
	ZEND_ASYNC_EVENT_REF_PROLOG
	// Pointer to the event object, which is a timer event.
	zend_async_timer_event_t *event;
	zend_object std;
} async_timeout_object_t;

#define ASYNC_TIMEOUT_FROM_EVENT(ev) ((async_timeout_ext_t *) ((char *) (ev) + (ev)->extra_offset))
#define ASYNC_TIMEOUT_FROM_OBJ(obj) ((async_timeout_object_t *) ((char *) (obj) - (obj)->handlers->offset))

#ifdef ZEND_ASYNC_FUZZ
#include "internal/fuzz.h"
#endif

ZEND_BEGIN_MODULE_GLOBALS(async)
// Microtask queue
circular_buffer_t microtasks;
/* Queue of coroutine_queue */
circular_buffer_t coroutine_queue;
/* Queue of resumed coroutines for event cleanup */
circular_buffer_t resumed_coroutines;
/* List of coroutines  */
HashTable coroutines;
/* Finished coroutines whose exception waits for await() while the handle is kept; no reference.
 * Reported at shutdown, when PHP code still runs, if nobody observed them. */
HashTable unobserved_exceptions;
/* Coroutines of `coroutines` that are background work (async_coroutine_t.background):
 * the scheduler does not wait for them, and cancels them once only they are left. */
uint32_t background_coroutines;
/* exit() was called in this thread: the graceful shutdown that follows is its doing. */
bool exit_called;
/* A fatal error or an uncaught exception was reported. The script is over, unless its host goes on after it. */
bool fatal_error;
/* The script was told to end: a graceful shutdown has begun, which ZEND_ASYNC_GRACEFUL_SHUTDOWN forgets with its
 * scheduler. Shutdown functions and destructors may start another one. */
bool told_to_end;
/* The transfer structure is used to return to the main execution context. */
zend_fiber_transfer *main_transfer;
/* The main flow stack */
zend_vm_stack main_vm_stack;
/* The default concurrency */
int default_concurrency;

/* Fiber context pool for performance optimization */
circular_buffer_t fiber_context_pool;

/* The reactor */
uv_loop_t uvloop;
bool reactor_started;
HashTable active_io_handles; /* tracks all IO handles issued by the reactor */

/* Global signal management for all platforms */
HashTable *signal_handlers; /* signum -> uv_signal_t* */
HashTable *signal_events;   /* signum -> HashTable* (signal events) */
HashTable *process_events;  /* pid -> process event */

#ifdef PHP_WIN32
uv_thread_t *watcherThread;
HANDLE ioCompletionPort;
unsigned int countWaitingDescriptors;
/* Read by the watcher thread on every turn of its loop and written by the reactor
 * thread that retires it, with no lock between them: the store has to reach the
 * watcher, or the join in libuv_stop_process_watcher (libuv_reactor.c) waits for
 * a thread that never leaves. */
zend_atomic_bool isRunning;
uv_async_t *uvloop_wakeup;
/* Circular buffer of libuv_process_t ptr */
circular_buffer_t *pid_queue;
#endif

/* Reactor execution optimization */
uint64_t last_reactor_tick;

/* Debug: print coroutine wait info on deadlock detection */
bool debug_deadlock;

/* async.shutdown_grace: milliseconds a coroutine may outlive the cancellation of a
 * graceful shutdown, a scope drain or a process left with only zombies before it is
 * terminated; 0 or less waits without limit. */
zend_long shutdown_grace;

/* The same for the threads that still run when the process ends after an exit() or a fatal
 * error, set at the end of the request; 0 waits without limit. */
zend_long threads_grace;

/* Unfinished coroutines with async_coroutine_t.orphan_cancelled set. */
uint32_t orphan_cancelled_count;

/* Periodic timer that terminates what outlives the grace of a graceful shutdown or of
 * cancelled zombies; NULL while neither waits. Started and stopped by scheduler.c;
 * async_coroutine_finalize() stops it when the last coroutine it waits for ends. */
zend_async_timer_event_t *shutdown_timer;
/* The cancellation given to graceful_shutdown(), for those the shutdown cancels later. Goes with the timer. */
zend_object *shutdown_cancellation;
/* The grace of a graceful shutdown has ended once. */
bool shutdown_grace_over;

/* Soft-timer channels currently in potential-deadlock state.
 * Closed in bulk by async_channel_resolve_deadlocks() when the scheduler
 * sees the loop empty, so deadlocks surface as ChannelException with
 * reason "deadlock_resolved" rather than as a generic Deadlock error. */
HashTable deadlock_channels;

/* See class_load.h: the lookups that call an autoloader or that a class being linked needs, in all coroutines. */
struct _async_class_load_s *class_loads;

/* See once.h: the wait for the work of another coroutine that a coroutine is in, by the address of the coroutine. */
HashTable once_waits;

/* Thread channels created on THIS thread (holds a ref each). Closed at this
 * thread's shutdown so workers parked on recv()/send() of a channel whose owner
 * finished without close() wake and exit. Thread-local — no cross-thread lock. */
HashTable thread_channels;
/* Entries of thread_channels at which those nobody else holds are dropped */
uint32_t thread_channels_sweep_at;
/* Channels waiting for thread_channel_destroy(), and whether it is at work */
struct _async_thread_channel_s *dead_channels;
bool destroying_channels;

#ifdef PHP_WIN32
#endif

#ifdef ZEND_ASYNC_FUZZ
async_fuzz_state_t fuzz;
#endif
ZEND_END_MODULE_GLOBALS(async)

ZEND_EXTERN_MODULE_GLOBALS(async)

#define ASYNC_G(v) ZEND_MODULE_GLOBALS_ACCESSOR(async, v)
#define ASYNC_GLOBALS ZEND_MODULE_GLOBALS_BULK(async)

#if defined(ZTS) && defined(COMPILE_DL_ASYNC)
ZEND_TSRMLS_CACHE_EXTERN()
#endif

#endif // ASYNC_H