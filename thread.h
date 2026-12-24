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
#ifndef ASYNC_THREAD_H
#define ASYNC_THREAD_H

#include "php_async_api.h"
#include <Zend/zend_async_API.h>

/* Set on op_array->fn_flags2 once async_thread_check_op_array() has cleared it
 * for snapshot transfer. Repeated transfers (ThreadPool, channel resends) skip
 * the rescan; invalid closures stay unflagged and re-throw with full detail. */
#define ASYNC_FN_FLAG_THREAD_TRANSFER_OK (1u << 0)

///////////////////////////////////////////////////////////
/// Snapshot — package transferred from parent to child
///////////////////////////////////////////////////////////

/**
 * Arena block for bump allocator — all op_array data lives here.
 * Freed as a whole on snapshot destroy (no individual pefree needed).
 */
typedef struct _thread_copy_arena_block_t {
	struct _thread_copy_arena_block_t *prev;
	size_t size;
	size_t offset;
	char data[];  /* flexible array member */
} thread_copy_arena_block_t;

/**
 * A deep-copied closure: arena-allocated op_array + transferred bound variables.
 */
typedef struct _async_thread_closure_copy_t {
	zend_op_array *func;
	HashTable *bound_vars;   /* NULL if no captured variables (pemalloc, not arena) */
	zval bound_this;         /* IS_UNDEF if closure has no $this binding (pemalloc) */
	zend_string *scope_name;        /* declaring class of the closure; NULL if unscoped (pemalloc) */
	zend_string *called_scope_name; /* late-static-binding scope; NULL if none (pemalloc) */
} async_thread_closure_copy_t;

typedef struct _async_thread_snapshot_t {
	/* Deep-copied entry closure */
	async_thread_closure_copy_t entry;
	/* Deep-copied bootloader closure (func == NULL if not provided) */
	async_thread_closure_copy_t bootloader;
	/* Arena block list head — all pemalloc'd op_array data */
	thread_copy_arena_block_t *arena_blocks;
} async_thread_snapshot_t;

/**
 * Create a snapshot: deep-copy entry closure + optional bootloader,
 * capture parent SAPI context.
 *
 * @param entry        The callable to execute in the child thread
 * @param bootloader   Optional bootloader callable (NULL if not provided)
 * @return Snapshot (caller owns, free with async_thread_snapshot_destroy)
 */
async_thread_snapshot_t *async_thread_snapshot_create(
	const zend_fcall_t *entry, const zend_fcall_t *bootloader, bool entry_is_bootloader);

/* As above, but joins a transfer already in progress: `parent_transfer` carries
 * the already-copied table, so a cycle running through this closure's captured
 * variables terminates instead of recursing. NULL == top-level.
 * A refusal at the top level returns NULL with an exception. Inside a transfer it sets the error of
 * parent_transfer and returns the half-built snapshot, to be released with the rest of the graph. */
async_thread_snapshot_t *async_thread_snapshot_create_ex(
	const zend_fcall_t *entry, const zend_fcall_t *bootloader, bool entry_is_bootloader,
	zend_async_thread_transfer_ctx_t *parent_transfer);

/**
 * Free a snapshot and all its resources.
 */
void async_thread_snapshot_destroy(async_thread_snapshot_t *snapshot);

/* Heap-copy the entry op_array's name strings so they outlive the snapshot
 * arena. Per-task snapshots only; idempotent. */
void async_thread_snapshot_materialize_entry(async_thread_snapshot_t *snapshot);

///////////////////////////////////////////////////////////
/// Thread lifecycle — PHP request in child thread
///////////////////////////////////////////////////////////

/**
 * Initialize TSRM for the child thread.
 * Must be called BEFORE any zend_try block (EG(bailout) is not available yet).
 * After this call, EG()/SG()/PG() macros work correctly.
 */
void async_thread_tsrm_init(void);

/**
 * Initialize PHP request in child thread.
 * Must be called after async_thread_tsrm_init().
 *
 * Performs: php_request_startup, post-startup fixups.
 *
 * @return SUCCESS or FAILURE
 */
int async_thread_request_startup(const async_thread_snapshot_t *snapshot);

/**
 * Shut down PHP request in child thread.
 * Performs php_request_shutdown only.
 * Caller must call ts_free_thread() separately after zend_end_try.
 */
void async_thread_request_shutdown(void);

/**
 * Create a callable Closure from a deep-copied closure.
 * Loads bound variables into current thread's emalloc.
 *
 * @param copy         The deep-copied closure (from snapshot)
 * @param closure_zv   Output: the created Closure zval
 */
/* As below, but joins a load already in progress — see async_thread_snapshot_create_ex. */
void async_thread_create_closure_ex(
	const async_thread_closure_copy_t *copy, zval *closure_zv,
	zend_async_thread_transfer_ctx_t *parent_ctx);

void async_thread_create_closure(
	const async_thread_closure_copy_t *copy, zval *closure_zv);

/**
 * Thread entry point: run the snapshot's closures in a new PHP request.
 *
 * Handles the full lifecycle: request startup, bootloader, entry closure,
 * result/exception transfer, request shutdown, and parent notification.
 * Called from the reactor's OS thread callback.
 *
 * @param arg  Pointer to zend_async_thread_event_t (cast from void* for
 *             compatibility with OS thread entry signatures)
 */
void async_thread_run(void *arg);

/**
 * Load thread result/exception from persistent memory into parent's emalloc.
 * Sets ZEND_THREAD_F_RESULT_LOADED flag.
 */
void async_thread_load_result(zend_async_thread_event_t *event);

/* API-compatible wrappers (opaque void* signatures for function pointers) */
void *async_thread_snapshot_create_api(
	const zend_fcall_t *entry, const zend_fcall_t *bootloader);
void async_thread_snapshot_destroy_api(void *snapshot);

///////////////////////////////////////////////////////////
/// Zval transfer — copy runtime values between threads
///////////////////////////////////////////////////////////

/* thread_transfer_ctx_t is an alias for the Zend-level type */
typedef zend_async_thread_transfer_ctx_t thread_transfer_ctx_t;

/**
 * Copy a zval into persistent memory for cross-thread transfer.
 * Deep copies strings, arrays, and objects. Preserves identity
 * (shared references → shared copies) and handles cycles.
 *
 * A value it cannot copy (resource, object with dynamic properties) is refused:
 * the partial copy is released, *dst is left IS_UNDEF and an exception thrown.
 * Test *dst, not EG(exception): one may have been pending before the call.
 */
void async_thread_transfer_zval(zval *dst, const zval *src);

/**
 * Copy an exception for another thread: without the arguments in its trace when one of them is
 * refused, or else as a ThreadTransferException with its class and message. *dst is always set.
 * EG(exception) must be empty. Without an active execute_data, as at the end of a spawn_thread()
 * thread, a value refused by an exception still ends in a bailout.
 */
void async_thread_transfer_exception(zval *dst, zend_object *exception);

/**
 * Load what async_thread_transfer_exception() made. Never leaves an exception pending: one that
 * cannot be loaded comes back as a ThreadTransferException. The caller owns the reference.
 * For `exit_token` see async_thread_take_load_error().
 */
zend_object *async_thread_load_exception(zval *src, zend_object **exit_token);

/**
 * What those who wait for a value get when async_thread_load_zval() has left an exception: that one,
 * wrapped in a ThreadTransferException; the cancellation of the coroutine that loads; or a new
 * cancellation when the autoloader called exit(). NULL when there is no exception, and EG(exception)
 * is empty afterwards. The caller owns the reference.
 *
 * @param exit_token Set in the case of exit() to what unwinds the coroutine, with a reference. The
 *                   caller throws it with async_rethrow_exception() when the value is settled. Else untouched.
 */
zend_object *async_thread_take_load_error(const char *message, zend_object **exit_token);

/**
 * Whether async_thread_load_zval() may run code of the script for this value, and so wait: it has a
 * class that is not known here and that an autoloader may load. Marks what it has looked at, so that
 * only the thread that will load the value may ask, and once.
 */
bool async_thread_load_may_run_code(const zval *src);

/* async_thread_load_may_run_code() for async_thread_load_result() */
bool async_thread_result_may_run_code(const zend_async_thread_event_t *event);

typedef void (*async_thread_load_fn)(void *target);

/**
 * Loads a value in a coroutine of its own, for a caller that cannot wait, such as a callback of the event loop.
 *
 * @param settle  Loads the value and tells those who wait. May leave an exit() pending. Not called after a fatal
 *                error. Called outside of a coroutine, where waiting fails, when the coroutine is cancelled before
 *                it starts.
 * @param release Called once in the end, in any case
 * @return NULL when no coroutine can be started; nothing is called then, and no exception is left
 */
zend_coroutine_t *async_thread_spawn_load(async_thread_load_fn settle, async_thread_load_fn release, void *target);

/**
 * Load a persistent zval into the current thread's emalloc heap.
 * Creates proper refcounted copies owned by the calling thread.
 * May call an autoloader; where that may not wait, see async_thread_spawn_load().
 */
void async_thread_load_zval(zval *dst, const zval *src);

/**
 * Free a persistent zval created by async_thread_transfer_zval().
 */
void async_thread_release_transferred_zval(zval *z);
void async_thread_release_transferred_zvals(zval **roots, size_t count);

/* Recursion helpers passed to zend_async_thread_pool_register() — expose
 * thread_transfer_zval_inner / thread_load_zval_inner / xlat_put / a lazy
 * defer-release list. Used by transfer_obj handlers in Zend core classes
 * (e.g. WeakReference, WeakMap) that need to deep-copy child zvals within
 * an existing ctx, share the xlat table with their caller, and defer the
 * release of locally-created temporaries until the load ctx is torn down. */
void async_thread_transfer_zval_ctx(
	zend_async_thread_transfer_ctx_t *ctx, zval *dst, const zval *src);
void async_thread_load_zval_ctx(
	zend_async_thread_transfer_ctx_t *ctx, zval *dst, const zval *src);
void async_thread_xlat_put_ctx(
	zend_async_thread_transfer_ctx_t *ctx, const void *src, void *dst);
void async_thread_defer_release_ctx(
	zend_async_thread_transfer_ctx_t *ctx, zval *z);

///////////////////////////////////////////////////////////
/// Thread exceptions
///////////////////////////////////////////////////////////

PHP_ASYNC_API extern zend_class_entry *async_ce_remote_exception;
PHP_ASYNC_API extern zend_class_entry *async_ce_thread_transfer_exception;

///////////////////////////////////////////////////////////
/// Thread PHP object — Async\Thread class
///////////////////////////////////////////////////////////

typedef struct _async_thread_object_s async_thread_object_t;

PHP_ASYNC_API extern zend_class_entry *async_ce_thread;

struct _async_thread_object_s
{
	/* Event reference — allows ZEND_ASYNC_OBJECT_TO_EVENT() to
	 * resolve from this object to the thread event pointer.
	 * Must be at offset 0 from the struct start (= handlers->offset from zend_object). */
	ZEND_ASYNC_EVENT_REF_FIELDS

	/* Pointer to the underlying thread event */
	zend_async_thread_event_t *thread_event;

	/* Scope active at the moment spawn_thread() was called. The finally handlers
	 * run in it, or in a new one in its place when it is gone: the Thread does
	 * not keep it. NULL if spawn happened outside of any scope (defensive). */
	struct _async_scope_weak_s *parent_scope;

	/* Finally handlers array (zval callables) - lazy initialization */
	HashTable *finally_handlers;

	/* PHP object handle — must be last */
	zend_object std;
};

void async_register_thread_ce(void);

static zend_always_inline async_thread_object_t *async_thread_object_from_obj(zend_object *obj)
{
	return (async_thread_object_t *) ((char *) obj - offsetof(async_thread_object_t, std));
}

#define Z_ASYNC_THREAD_P(zv) async_thread_object_from_obj(Z_OBJ_P(zv))

#endif /* ASYNC_THREAD_H */
