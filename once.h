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
#ifndef ASYNC_ONCE_H
#define ASYNC_ONCE_H

#include "php_async_api.h"
#include <Zend/zend_async_API.h>

/*
 * Work that one coroutine does for all of them: it autoloads or links a class, initialises a lazy object, runs a file
 * of require_once. Another coroutine that needs the result waits until the work ends and looks again.
 *
 * It does not wait when the engine has to answer at once, as in a recursion: when the coroutine does the work itself,
 * cannot wait (see async_can_wait()), when one of the two is a Fiber, and when the one at work waits for this one,
 * directly or through others.
 */

typedef enum
{
	ASYNC_ONCE_ENDED,
	/* The two would wait for each other. */
	ASYNC_ONCE_CYCLE,
	/* It is this coroutine that does the work, waiting is not possible, or it was cancelled. */
	ASYNC_ONCE_REFUSED
} async_once_result_t;

typedef struct _async_once_wait_s async_once_wait_t;

/* How well a wait bears to be ended in place of the others of its cycle: the one with the highest rank is. */
#define ASYNC_ONCE_RANK_FATAL 0
#define ASYNC_ONCE_RANK_BEARABLE 1
#define ASYNC_ONCE_RANK_HARMLESS 2

/* A wait of a coroutine, on its stack. */
struct _async_once_wait_s
{
	/* Set by the caller; NULL stands for ASYNC_ONCE_RANK_BEARABLE. */
	int (*rank)(const async_once_wait_t *wait);
	zend_coroutine_t *coroutine;
	const zend_async_once_t *awaited;
	/* Resumed without `awaited` having ended: it would never end. */
	bool is_cycle;
};

/* The coroutine at work. The main flow has none until the scheduler starts. */
static zend_always_inline zend_coroutine_t *async_once_coroutine(const zend_async_once_t *once)
{
	return once->coroutine != NULL ? once->coroutine : ZEND_ASYNC_MAIN_COROUTINE;
}

/* Gives both functions to the engine. */
void async_once_startup(void);

/* The current coroutine waits until the work ends. A bailout leaves no trace of the wait. */
async_once_result_t async_once_wait(zend_async_once_t *once, async_once_wait_t *wait);

/* The work is over, whether well or not: whoever waits goes on. */
void async_once_end(zend_async_once_t *once);

/* A coroutine starts to wait, with its events in the waker. If a wait for work and it wait for each other now, that
 * wait is ended with ASYNC_ONCE_CYCLE. Called in the scheduler context. */
void async_once_break_cycles(zend_coroutine_t *coroutine);

/* Nothing is left that could wake a coroutine. Ends one wait for work, which waits for the others in a way that
 * async_once_break_cycles() does not see, a channel for one. Returns false when there is none. */
bool async_once_break_deadlock(void);

#endif // ASYNC_ONCE_H
