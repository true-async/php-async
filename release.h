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
#ifndef ASYNC_RELEASE_H
#define ASYNC_RELEASE_H

#include <Zend/zend_async_API.h>

/*
 * Releases of values whose destructors may wait.
 *
 * A destructor waits as any other code does: by suspending the coroutine it runs in. A coroutine that has finished,
 * the scheduler and a coroutine that is switching out cannot be suspended, and a destructor that waits there is never
 * resumed or corrupts the scheduler. Code that drops a value in such a place releases it through these functions.
 */

/* Whether a destructor called now may wait. */
bool async_can_wait(void);

/* Releases the `count` values, which the caller gives away. Where a destructor may wait it is a plain release, and the
 * destructors have ended on return. Elsewhere values that run no code when they go are released at once, and the others
 * by a coroutine of their own, ahead of everything queued: an exception of a destructor belongs to that coroutine.
 *
 * `scope` gets the coroutine and must have a coroutine in it still, so that it is alive; it may be closed. NULL is for
 * values that belong to no scope that is left: the main scope, or a new one. After a fatal error no coroutine starts,
 * and no destructor written in PHP runs. */
void async_release_values(const zval *values, uint32_t count, zend_async_scope_t *scope);

/* async_release_values() for one reference to an object. */
void async_release_object(zend_object *object, zend_async_scope_t *scope);

/* The entry of the coroutine that async_release_values() starts. One that is cancelled before it starts must run it
 * all the same. */
void async_release_coroutine_entry(void);

#endif // ASYNC_RELEASE_H
