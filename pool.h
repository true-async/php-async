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
#ifndef ASYNC_POOL_H
#define ASYNC_POOL_H

#include "php_async_api.h"
#include <Zend/zend_async_API.h>
#include "internal/circular_buffer.h"

///////////////////////////////////////////////////////////////////////////////
// Internal pool implementation
// Note: Base types (zend_async_pool_t, zend_async_circuit_state_t,
//       handler function types, strategy struct) are in zend_async_API.h
///////////////////////////////////////////////////////////////////////////////

/* Pool waiter - coroutine waiting for resource */
typedef struct
{
	zend_coroutine_event_callback_t callback;
	/* An idle resource or free capacity is reserved for this waiter. A waiter
	 * that leaves without taking its place wakes the next one. */
	bool reserved;
} zend_async_pool_waiter_t;

/**
 * Extended pool structure with implementation details.
 * Contains zend_async_pool_t as first member for ABI compatibility.
 */
typedef struct _async_pool_s
{
	/* ABI structure (must be first) */
	zend_async_pool_t base;

	/* Storage */
	circular_buffer_t idle; /* idle resources (zval) */
	uint32_t active_count;  /* resources currently in use */
	/* The object resources acquire() handed out and release() has not taken back,
	 * weakly referenced (zend_weakrefs_hash_add), each entry a pointer to the pool.
	 * An object that is freed can never be released, whether its coroutine forgot
	 * it or a fatal error ended the coroutine: its place is free again. Scalars
	 * and resources cannot be told apart, so only active_count guards their
	 * release, and a place of one that is lost stays taken. */
	HashTable checked_out;
	/* Waiters holding a reservation that have not run yet. No other coroutine
	 * may take their places until they do. */
	uint32_t reserved_count;

	/* Waiters queue - like waiting_receivers in channel */
	zend_async_callbacks_vector_t waiters;

	/* Healthcheck timer, and the coroutine it wakes to check the idle resources. The coroutine holds
	 * the pool only during a check; each side clears the other's pointer when it goes. */
	zend_async_timer_event_t *healthcheck_timer;
	zend_coroutine_t *healthcheck_coroutine;
	/* The pass holds a pool reference, and healthcheck_resource is the resource inside the hook
	 * (UNDEF between hooks): the coroutine's dispose releases both if a bailout cut the pass. */
	bool healthcheck_in_pass;
	zval healthcheck_resource;
	uint32_t healthcheck_interval_ms;
} async_pool_t;

/* Helper macros */
#define ASYNC_POOL_TOTAL(pool) (circular_buffer_count(&(pool)->idle) + (pool)->active_count)

/* Places open to a caller right now — an idle resource or the capacity to
 * create one — with the reserved ones already subtracted. Since idle + active
 * never exceeds max_size, the places are max_size minus what is held. */
#define ASYNC_POOL_UNRESERVED(pool) \
	((pool)->base.max_size - (pool)->active_count - (pool)->reserved_count)

#define ZEND_ASYNC_POOL_IS_CLOSED(pool) ZEND_ASYNC_EVENT_IS_CLOSED(&(pool)->base.event)

///////////////////////////////////////////////////////////////////////////////
// C API functions
///////////////////////////////////////////////////////////////////////////////

/* Create a new pool with PHP callables */
async_pool_t *zend_async_pool_create(zend_fcall_t *factory,
									 zend_fcall_t *destructor,
									 zend_fcall_t *healthcheck,
									 zend_fcall_t *before_acquire,
									 zend_fcall_t *before_release,
									 uint32_t min_size,
									 uint32_t max_size,
									 uint32_t healthcheck_interval_ms);

/* Create a new pool with internal C handlers.
 * Slot values are opaque to PHP: the Async\Pool wrapper refuses acquire() and release()
 * on such a pool, so a factory here may store a raw pointer with ZVAL_PTR. */
async_pool_t *zend_async_pool_create_internal(zend_async_pool_factory_fn factory,
											  zend_async_pool_destructor_fn destructor,
											  zend_async_pool_healthcheck_fn healthcheck,
											  zend_async_pool_before_acquire_fn before_acquire,
											  zend_async_pool_before_release_fn before_release,
											  uint32_t min_size,
											  uint32_t max_size,
											  uint32_t healthcheck_interval_ms);

/* Acquire resource (blocking) */
bool zend_async_pool_acquire(async_pool_t *pool, zval *result, zend_long timeout_ms);

/* Try to acquire resource (non-blocking) */
bool zend_async_pool_try_acquire(async_pool_t *pool, zval *result);

/* Release resource back to pool */
void zend_async_pool_release(async_pool_t *pool, zval *resource);

/* Close pool (wake waiters with exception) */
void zend_async_pool_close(async_pool_t *pool);

/* Destroy pool (free memory) */
void zend_async_pool_destroy(async_pool_t *pool);

/* Statistics */
uint32_t zend_async_pool_count(async_pool_t *pool);
uint32_t zend_async_pool_idle_count(async_pool_t *pool);
uint32_t zend_async_pool_active_count(async_pool_t *pool);

///////////////////////////////////////////////////////////////////////////////
// PHP object wrapper
///////////////////////////////////////////////////////////////////////////////

typedef struct _async_pool_obj_s
{
	async_pool_t *pool; /* pointer to internal pool */
	zend_object std;    /* PHP object (must be last) */
} async_pool_obj_t;

/* Class entries */
extern zend_class_entry *async_ce_pool;
extern zend_class_entry *async_ce_pool_exception;

/* Convert macros */
#define ASYNC_POOL_OBJ_FROM_OBJ(obj) ((async_pool_obj_t *) ((char *) (obj) - offsetof(async_pool_obj_t, std)))

/* Create PHP object wrapper for existing pool */
zend_object *async_pool_create_object_for_pool(async_pool_t *pool);

/* Registration function */
void async_register_pool_ce(void);

#endif /* ASYNC_POOL_H */
