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
#ifndef ASYNC_CLASS_LOAD_H
#define ASYNC_CLASS_LOAD_H

#include "php_async_api.h"
#include <Zend/zend_async_API.h>

/*
 * Class loading by several coroutines.
 *
 * The engine keeps a set of the classes whose autoloader is running and answers "no such class" to a second lookup,
 * which ends a recursion. While an autoloader waits, that would hit every other coroutine. Here the set knows its
 * coroutines: a recursion is answered as before, and a lookup of another coroutine waits for the autoloader and looks
 * again. The same goes for a class that is declared but not linked yet, because the autoloader of its parent waits.
 *
 * A lookup is answered as a recursion when it cannot wait (see async_can_wait()), in a Fiber, for an autoloader called
 * in a Fiber, and when the other coroutine waits for this one, directly or through others.
 */

/* Takes over the autoloader call of the engine. */
void async_class_load_startup(void);

/* A coroutine starts to wait, with its events in the waker. If a class lookup and it wait for each other now, the lookup
 * is resumed and answered as a recursion. Called in the scheduler context. */
void async_class_load_break_cycles(zend_coroutine_t *coroutine);

/* Nothing is left that could wake a coroutine. Ends one wait of a lookup, which waits for the others in a way that
 * async_class_load_break_cycles() does not see, a channel for one. Returns false when no lookup waits. */
bool async_class_load_break_deadlock(void);

/* What the engine keeps per thread for the class it is linking. A coroutine that waits meanwhile takes it along. It is
 * empty while no lookup is under way, see ASYNC_G(class_loads). */
typedef struct
{
	HashTable *delayed_autoloads;
	zend_class_entry *linking_class;
} async_class_linking_t;

void async_class_linking_park(async_class_linking_t *linking);
void async_class_linking_unpark(const async_class_linking_t *linking);

#endif // ASYNC_CLASS_LOAD_H
