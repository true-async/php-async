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
#ifndef ASYNC_API_H
#define ASYNC_API_H

#include <stdbool.h>

#include "coroutine.h"
#include "iterator.h"
#include <Zend/zend_async_API.h>

typedef struct _async_await_context_t async_await_context_t;
typedef void (*async_await_context_dtor_t)(async_await_context_t *context);

struct _async_await_context_t
{
	unsigned int ref_count;
	/* The total number of futures to wait for */
	unsigned int total;
	/* The number of futures taken from a zend_iterator so far: the total, once it has ended. */
	unsigned int accepted_count;
	/* The number of futures that are currently waiting */
	unsigned int waiting_count;
	/* The number of futures that have been resolved */
	unsigned int resolved_count;
	/* The number of futures that have been successfully resolved */
	unsigned int success_count;
	/* If errors should be ignored */
	bool ignore_errors;
	/* If the coroutines that have not ended carry the mark of await_ignore_late_errors() */
	bool late_errors_ignored;
	/* An item has failed, and the wait has ended with that failure. */
	bool item_failed;
	/* If we need to fill missing results with null */
	bool fill_missing_with_null;
	/* If we need to preserve key order in results */
	bool preserve_key_order;
	/* Number of concurrent coroutines that can be executed */
	unsigned int concurrency;
	async_await_context_dtor_t dtor;
	/* The awaited array, borrowed from the caller until the wait ends; NULL for a Traversable. */
	HashTable *futures;
	// Scope for the new coroutines
	zend_async_scope_t *scope;
	HashTable *results;
	HashTable *errors;
	/* The iteration that collects the futures of a Traversable, while it lives. It holds a reference here. */
	struct _async_await_iterator_t *await_iterator;
};

typedef struct
{
	zend_coroutine_event_callback_t callback;
	async_await_context_t *await_context;
	// The key index for the result
	zval key;
	zend_async_event_callback_dispose_fn prev_dispose;
} async_await_callback_t;

typedef struct _async_await_iterator_t
{
	zend_object_iterator *zend_iterator;
	HashTable *futures;
	zend_coroutine_t *iterator_coroutine;
	zend_coroutine_t *waiting_coroutine;
	async_await_context_t *await_context;
} async_await_iterator_t;

typedef struct
{
	async_iterator_t iterator;
	async_await_iterator_t *await_iterator;
} async_await_iterator_iterator_t;

void async_api_register(void);
void async_pool_api_register(void);

/* Spawns a coroutine in the scope that the provider returns and calls its hooks when it is a SpawnStrategy.
 * Takes over fcall, also on failure. Returns the coroutine with a reference for the caller; it may have ended
 * already, since a hook may cancel it or wait. Returns NULL with an exception when the coroutine was not spawned
 * or a hook threw, which cancels it. An exception may also come with a coroutine: from a destructor that the
 * release of the Scope object ran. */
async_coroutine_t *async_spawn_with_provider(zend_object *scope_provider, zend_fcall_t *fcall, int32_t priority);

bool async_resolve_cancel_token(zend_object *token);

/* A cancelled Timeout keeps its object but no event: as a token it is a disarmed
 * timer, so callers treat it as no token at all. */
static zend_always_inline zend_object *async_armed_cancel_token(zend_object *token)
{
	return token != NULL && ZEND_ASYNC_OBJECT_TO_EVENT(token) == NULL ? NULL : token;
}

void async_await_futures(zval *iterable,
						 int count,
						 bool ignore_errors,
						 zend_async_event_t *cancellation,
						 zend_ulong timeout,
						 unsigned int concurrency,
						 HashTable *results,
						 HashTable *errors,
						 bool fill_missing_with_null,
						 bool preserve_key_order);

#endif // ASYNC_API_H
