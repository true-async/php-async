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
#ifndef ASYNC_THREAD_CHANNEL_H
#define ASYNC_THREAD_CHANNEL_H

#include "php_async_api.h"
#include <Zend/zend_async_API.h>
#include "internal/circular_buffer.h"

///////////////////////////////////////////////////////////
/// Thread-safe channel (persistent memory)
///////////////////////////////////////////////////////////

typedef struct _async_thread_channel_s async_thread_channel_t;

/* See thread_channel_registry_add() */
#define THREAD_CHANNELS_SWEEP_MIN 64

struct _async_thread_channel_s {
	/* ABI base (must be first) — provides event + send/receive pointers */
	zend_async_channel_t channel;

	/* Buffered data storage (pemalloc allocator) */
	circular_buffer_t buffer;

	/* Mutex protecting buffer and trigger mappings.
	 * Present only in ZTS builds — threading is ZTS-only. */
#ifdef ZTS
	MUTEX_T mutex;
#endif

	/* Channel capacity (always >= 1) */
	int32_t capacity;

	/* Per-wrapper trigger registrations.
	 * HashTable: wrapper_ptr (zend_ulong) → zend_async_trigger_event_t*
	 * Wrappers register their trigger when waiting for send/recv.
	 * Other threads fire all registered triggers to wake waiters. */
	HashTable receiver_triggers;  /* triggers from wrappers waiting to receive */
	HashTable sender_triggers;    /* triggers from wrappers waiting to send */

	/* Reference count for cross-thread sharing */
	zend_atomic_int ref_count;

	/* At zero references: the next channel this thread has to destroy */
	async_thread_channel_t *next_dead;
};

///////////////////////////////////////////////////////////
/// PHP object wrapper (emalloc, per-thread)
///////////////////////////////////////////////////////////

typedef struct _thread_channel_object_s {
	ZEND_ASYNC_EVENT_REF_FIELDS                /* flags, zend_object_offset, *event → trigger */
	async_thread_channel_t *channel;           /* pemalloc'd, shared */
	zend_object std;                           /* must be last */
} thread_channel_object_t;

/* Class entries */
extern zend_class_entry *async_ce_thread_channel;
extern zend_class_entry *async_ce_thread_channel_exception;

/* Convert zend_object to thread_channel_object_t */
#define ASYNC_THREAD_CHANNEL_FROM_OBJ(obj) \
	((thread_channel_object_t *)((char *)(obj) - offsetof(thread_channel_object_t, std)))

/* Get trigger event from wrapper (stored via ZEND_ASYNC_EVENT_REF_FIELDS) */
#define ASYNC_THREAD_CHANNEL_TRIGGER(obj) \
	((zend_async_trigger_event_t *)(obj)->event)

/* Create shared channel (C-level, no PHP wrapper) */
async_thread_channel_t *async_thread_channel_create(int32_t capacity);

/* Close channel — wakes all waiters, rejects new send/recv */
void async_thread_channel_close(async_thread_channel_t *ch);

/* Put a value that needs no transfer, such as a bool, without waiting. Throws nothing, so it also
 * serves a thread that is past its last PHP frame. False when the channel is closed or full. */
bool async_thread_channel_post(async_thread_channel_t *channel, zval *value);

/* Wait for a message and take it unloaded: scalars can be read at once, the rest after
 * async_thread_load_zval(), which may run an autoloader. The caller owns the message and releases it
 * with async_thread_release_transferred_zval(). False with an exception when the channel is closed. */
bool async_thread_channel_take(async_thread_channel_t *channel, zval *message);

/* Close channels created on this thread (releasing the registry ref each).
 * Called at this thread's shutdown so parked workers wake and exit. */
void async_thread_channel_close_owned(void);

/* Addref shared channel */
void async_thread_channel_addref(async_thread_channel_t *ch);

bool async_thread_channel_has_messages(async_thread_channel_t *ch);

/* Moves the messages of `from` that `wanted` accepts to the end of `to`, in their order and as many
 * as there is room for; the others stay. Nothing may take the two mutexes in the other order.
 * `wanted` sees the persistent form of the message. */
void async_thread_channel_move(
	async_thread_channel_t *from, async_thread_channel_t *to, bool (*wanted)(const zval *message));

/* Registration function */
void async_register_thread_channel_ce(void);

#endif /* ASYNC_THREAD_CHANNEL_H */
