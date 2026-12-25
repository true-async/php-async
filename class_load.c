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
#include "class_load.h"

#include "coroutine.h"
#include "exceptions.h"
#include "future.h"
#include "php_async.h"
#include "release.h"
#include "scheduler.h"
#include "scope.h"
#include "task_group.h"
#include "zend_autoload.h"
#include "zend_exceptions.h"

#if ZEND_ASYNC_API_VERSION_NUMBER < ((0 << 16) | (30 << 8))
#error "this php-async needs php-src with the async ABI 0.30 or later"
#endif

typedef struct _async_class_load_s async_class_load_t;

/* A lookup that calls the autoloader or waits. It lives on the stack of its coroutine. */
struct _async_class_load_s
{
	/* In ASYNC_G(class_loads), while `autoloads` or `links` is set. */
	async_class_load_t *prev;
	async_class_load_t *next;
	bool is_listed;
	/* NULL for the main flow while there is no scheduler yet */
	zend_coroutine_t *coroutine;
	/* The class whose autoloader runs, NULL while the lookup only waits. */
	const zend_string *autoloads;
	/* The class that is being linked and needs this lookup, or NULL. */
	const zend_string *links;
	/* The class it waits for and the lookup of another coroutine that is busy with it, or NULL. */
	const zend_string *awaited_class;
	const async_class_load_t *awaited;
	/* The wait is over without `awaited` having ended: it would never end. */
	bool is_cycle;
	/* Completed when this lookup ends; NULL while nobody waits for that. */
	zend_future_t *ended;
};

typedef enum
{
	CLASS_WAIT_ENDED,
	/* The answer is that of a recursion. */
	CLASS_WAIT_CYCLE,
	/* It is this coroutine that loads the class, waiting is not possible, or it was cancelled. */
	CLASS_WAIT_REFUSED
} class_wait_result_t;

/* The autoloader call of the engine, or of an extension that took it over earlier. */
static zend_class_entry *(*call_autoloader)(zend_string *name, zend_string *lc_name) = NULL;

static zend_always_inline zend_coroutine_t *class_load_coroutine(const async_class_load_t *load)
{
	return load->coroutine != NULL ? load->coroutine : ZEND_ASYNC_MAIN_COROUTINE;
}

/* The class that the running opcode links. An autoloader called for a parent runs in a frame of its own. */
static const zend_string *running_link(void)
{
	const zend_execute_data *const frame = EG(current_execute_data);

	if (frame == NULL || frame->func == NULL || false == ZEND_USER_CODE(frame->func->type)) {
		return NULL;
	}

	const zend_op *const opline = frame->opline;

	if (opline == NULL) {
		return NULL;
	}

	if (opline->opcode != ZEND_DECLARE_CLASS && opline->opcode != ZEND_DECLARE_CLASS_DELAYED
		&& opline->opcode != ZEND_DECLARE_ANON_CLASS) {
		return NULL;
	}

	return Z_STR_P(RT_CONSTANT(opline, opline->op1));
}

static void class_load_enlist(async_class_load_t *load)
{
	if (load->is_listed) {
		return;
	}

	load->is_listed = true;
	load->next = ASYNC_G(class_loads);

	if (load->next != NULL) {
		load->next->prev = load;
	}

	ASYNC_G(class_loads) = load;
}

/* `links` is the class that needs the lookup, or NULL. */
static void class_load_begin(async_class_load_t *load, const zend_string *links)
{
	*load = (async_class_load_t) {
		.coroutine = ZEND_ASYNC_CURRENT_COROUTINE,
		.links = links,
	};

	if (links != NULL) {
		class_load_enlist(load);
	}
}

static zend_always_inline zend_ulong class_wait_key(const zend_coroutine_t *coroutine)
{
	return (zend_ulong) (uintptr_t) coroutine;
}

static void class_load_end(const async_class_load_t *load)
{
	if (load->is_listed) {
		if (load->prev != NULL) {
			load->prev->next = load->next;
		} else {
			ASYNC_G(class_loads) = load->next;
		}

		if (load->next != NULL) {
			load->next->prev = load->prev;
		}
	}

	/* A bailout has ended the wait. */
	if (UNEXPECTED(load->awaited != NULL)) {
		zend_hash_index_del(&ASYNC_G(class_waits), class_wait_key(load->coroutine));
	}

	if (EXPECTED(load->ended == NULL)) {
		return;
	}

	/* With the exception of the autoloader pending only the first one would be told. */
	async_exception_stash_t stash;
	async_exception_stash(&stash);

	zval nothing;
	ZVAL_NULL(&nothing);

	const bool was_in_scheduler_context = async_scheduler_notify_begin();
	ZEND_FUTURE_COMPLETE(load->ended, &nothing);
	async_scheduler_notify_end(was_in_scheduler_context);
	ZEND_ASYNC_EVENT_RELEASE(&load->ended->event);

	async_exception_unstash(&stash);
}

/* The lookup that is busy with the class: it autoloads or links it. One of this coroutine goes first. */
static async_class_load_t *class_load_find(const zend_string *name)
{
	const zend_coroutine_t *const current = ZEND_ASYNC_CURRENT_COROUTINE;
	async_class_load_t *found = NULL;

	for (async_class_load_t *load = ASYNC_G(class_loads); load != NULL; load = load->next) {
		if ((load->autoloads != NULL && zend_string_equals(load->autoloads, name))
			|| (load->links != NULL && zend_string_equals(load->links, name))) {
			if (class_load_coroutine(load) == current) {
				return load;
			}

			found = load;
		}
	}

	return found;
}

static class_wait_result_t class_load_wait(async_class_load_t *load, async_class_load_t *other, const zend_string *name)
{
	zend_coroutine_t *const coroutine = ZEND_ASYNC_CURRENT_COROUTINE;
	const zend_coroutine_t *const owner = class_load_coroutine(other);

	/* Whoever resumes a Fiber may be the one it would wait for. */
	if (coroutine == NULL || coroutine == owner || EG(exception) != NULL || false == async_can_wait()
		|| ZEND_COROUTINE_IS_FIBER(coroutine) || ZEND_COROUTINE_IS_FIBER(owner)) {
		return CLASS_WAIT_REFUSED;
	}

	if (other->ended == NULL) {
		other->ended = async_new_future(false, 0);
		ZEND_FUTURE_SET_IGNORED(other->ended);
	}

	zend_async_event_t *const ended = &other->ended->event;
	ZEND_ASYNC_EVENT_ADD_REF(ended);
	ZEND_ASYNC_WAKER_NEW(coroutine);

	/* Set while a constant expression is evaluated, for this coroutine only. */
	zend_string *const filename = EG(filename_override);
	const zend_long lineno = EG(lineno_override);
	EG(filename_override) = NULL;
	EG(lineno_override) = -1;

	load->awaited_class = name;
	load->awaited = other;
	load->is_cycle = false;
	zend_hash_index_add_new_ptr(&ASYNC_G(class_waits), class_wait_key(coroutine), load);

	if (EXPECTED(EG(exception) == NULL)
		&& EXPECTED(zend_async_resume_when(coroutine, ended, false, zend_async_waker_callback_resolve, NULL))) {
		ZEND_ASYNC_SUSPEND();
	}

	zend_hash_index_del(&ASYNC_G(class_waits), class_wait_key(coroutine));
	load->awaited = NULL;

	EG(filename_override) = filename;
	EG(lineno_override) = lineno;

	ZEND_ASYNC_WAKER_DESTROY(coroutine);
	ZEND_ASYNC_EVENT_RELEASE(ended);

	if (UNEXPECTED(EG(exception) != NULL)) {
		return CLASS_WAIT_REFUSED;
	}

	return UNEXPECTED(load->is_cycle) ? CLASS_WAIT_CYCLE : CLASS_WAIT_ENDED;
}

static zend_class_entry *class_load_run(async_class_load_t *load, zend_string *name, zend_string *lc_name)
{
	/* A class can extend one whose types are not all checked yet, as in a recursion. */
	const uint32_t flags = ZEND_FETCH_CLASS_NO_AUTOLOAD
		| (load->links != NULL ? ZEND_FETCH_CLASS_ALLOW_NEARLY_LINKED : 0);
	async_class_load_t *other;
	bool waited = false;

	while (UNEXPECTED((other = class_load_find(lc_name)) != NULL)) {
		const class_wait_result_t result = class_load_wait(load, other, lc_name);

		if (result == CLASS_WAIT_REFUSED) {
			return NULL;
		}

		if (result == CLASS_WAIT_CYCLE) {
			return zend_lookup_class_ex(name, lc_name, flags);
		}

		zend_class_entry *const ce = zend_lookup_class_ex(name, lc_name, ZEND_FETCH_CLASS_NO_AUTOLOAD);

		if (EXPECTED(ce != NULL)) {
			return ce;
		}

		waited = true;
	}

	if (waited && UNEXPECTED(zend_hash_exists(EG(class_table), lc_name))) {
		return zend_lookup_class_ex(name, lc_name, flags);
	}

	/* The other autoloader has found nothing or has failed. This one may do better, and its exception is that of this
	 * coroutine. */
	load->autoloads = lc_name;
	class_load_enlist(load);

	return call_autoloader(name, lc_name);
}

static zend_class_entry *class_load_autoload(zend_string *name, zend_string *lc_name)
{
	/* From here on class_load_find() ends a recursion. The set of the engine would turn away other coroutines as well,
	 * and a bailout would leave the name in it. */
	zend_hash_del(&EG(autoload_current_classnames), lc_name);

	async_class_load_t load;
	class_load_begin(&load, running_link());

	zend_class_entry *ce = NULL;
	volatile bool bailed_out = false;

	zend_try
	{
		ce = class_load_run(&load, name, lc_name);
	}
	zend_catch
	{
		bailed_out = true;
	}
	zend_end_try();

	class_load_end(&load);

	if (UNEXPECTED(bailed_out)) {
		zend_bailout();
	}

	return ce;
}

static bool class_load_wait_for_link(const zend_string *key)
{
	async_class_load_t *const other = class_load_find(key);

	if (other == NULL || class_load_coroutine(other) == ZEND_ASYNC_CURRENT_COROUTINE) {
		return false;
	}

	const zend_string *links = running_link();

	/* An anonymous class that this coroutine is about to link: it has not begun. */
	if (links != NULL && zend_string_equals(links, key)) {
		links = NULL;
	}

	async_class_load_t load;
	class_load_begin(&load, links);

	volatile class_wait_result_t result = CLASS_WAIT_REFUSED;
	volatile bool bailed_out = false;

	zend_try
	{
		result = class_load_wait(&load, other, key);
	}
	zend_catch
	{
		bailed_out = true;
	}
	zend_end_try();

	class_load_end(&load);

	if (UNEXPECTED(bailed_out)) {
		zend_bailout();
	}

	return result == CLASS_WAIT_ENDED;
}

void async_class_load_startup(void)
{
	call_autoloader = zend_autoload;
	zend_autoload = class_load_autoload;
	zend_async_class_link_wait_fn = class_load_wait_for_link;
}

///////////////////////////////////////////////////////////
/// Cycles
///////////////////////////////////////////////////////////

static zend_always_inline async_class_load_t *class_load_waiting(const zend_coroutine_t *coroutine)
{
	return zend_hash_index_find_ptr(&ASYNC_G(class_waits), class_wait_key(coroutine));
}

/* How well a lookup bears to be answered as a recursion: the one of a cycle that bears it best is. */
static int class_load_rank(const async_class_load_t *load)
{
	/* class_exists() for one, where the script may go on. */
	if (load->links == NULL) {
		return 1;
	}

	/* With the flags of class_load_run() the lookup gets the class. */
	const zend_class_entry *const ce = zend_hash_find_ptr(EG(class_table), (zend_string *) load->awaited_class);

	if (ce != NULL && (ce->ce_flags & (ZEND_ACC_LINKED | ZEND_ACC_NEARLY_LINKED)) != 0) {
		return 2;
	}

	/* The class that needs it could not be declared. */
	return 0;
}

/* The coroutines reached, each with the one that waits for it. */
typedef struct
{
	HashTable reached;
	const zend_coroutine_t *from;
} class_cycle_search_t;

static void search_add(const zend_coroutine_t *coroutine, void *arg)
{
	class_cycle_search_t *const search = arg;

	zend_hash_index_add_ptr(&search->reached, (zend_ulong) (uintptr_t) coroutine, (void *) search->from);
}

static void search_add_scope(class_cycle_search_t *search, const async_scope_t *scope)
{
	for (uint32_t i = 0; i < scope->coroutines.length; i++) {
		search_add(&scope->coroutines.data[i]->coroutine, search);
	}

	for (uint32_t i = 0; i < scope->scope.scopes.length; i++) {
		search_add_scope(search, (const async_scope_t *) scope->scope.scopes.data[i]);
	}
}

static void search_add_awaited(class_cycle_search_t *search, const zend_coroutine_t *coroutine)
{
	const zend_async_waker_t *const waker = coroutine->waker;

	/* One that is in the queue runs on. */
	if (waker == NULL || waker->status != ZEND_ASYNC_WAKER_WAITING) {
		return;
	}

	search->from = coroutine;

	const async_class_load_t *const load = class_load_waiting(coroutine);

	if (load != NULL) {
		search_add(class_load_coroutine(load->awaited), search);
		return;
	}

	const zend_async_waker_trigger_t *trigger;

	ZEND_HASH_FOREACH_PTR(&waker->events, trigger)
	{
		const zend_async_event_t *const event = trigger->event;

		if (async_event_is_coroutine(event)) {
			search_add((const zend_coroutine_t *) event, search);
		} else if (async_event_is_scope(event)) {
			search_add_scope(search, (const async_scope_t *) event);
		} else {
			async_task_group_each_running(event, search_add, search);
		}
	}
	ZEND_HASH_FOREACH_END();
}

/* A lookup that waits in the cycle through the coroutine, or NULL. */
static async_class_load_t *class_load_find_cycle(const zend_coroutine_t *coroutine)
{
	const zend_ulong start = (zend_ulong) (uintptr_t) coroutine;
	class_cycle_search_t search;
	async_class_load_t *found = NULL;

	zend_hash_init(&search.reached, 8, NULL, NULL, 0);
	search_add_awaited(&search, coroutine);

	/* The table grows meanwhile. */
	for (uint32_t i = 0; i < search.reached.nNumUsed; i++) {
		const zend_ulong reached = search.reached.arData[i].h;

		if (reached != start) {
			search_add_awaited(&search, (const zend_coroutine_t *) (uintptr_t) reached);
			continue;
		}

		const zend_coroutine_t *member = coroutine;

		do {
			member = zend_hash_index_find_ptr(&search.reached, (zend_ulong) (uintptr_t) member);
			async_class_load_t *const load = class_load_waiting(member);

			if (load != NULL && (found == NULL || class_load_rank(load) > class_load_rank(found))) {
				found = load;
			}
		} while (member != coroutine);

		break;
	}

	zend_hash_destroy(&search.reached);

	return found;
}

static void class_load_resume(async_class_load_t *load)
{
	load->is_cycle = true;
	ZEND_ASYNC_RESUME(class_load_coroutine(load));
}

void async_class_load_break_cycles(zend_coroutine_t *coroutine)
{
	async_class_load_t *load;

	while (UNEXPECTED((load = class_load_find_cycle(coroutine)) != NULL)) {
		class_load_resume(load);
	}
}

bool async_class_load_break_deadlock(void)
{
	async_class_load_t *found = NULL;
	async_class_load_t *load;

	ZEND_HASH_FOREACH_PTR(&ASYNC_G(class_waits), load)
	{
		if (class_load_coroutine(load)->waker->status == ZEND_ASYNC_WAKER_WAITING
			&& (found == NULL || class_load_rank(load) > class_load_rank(found))) {
			found = load;
		}
	}
	ZEND_HASH_FOREACH_END();

	if (EXPECTED(found == NULL)) {
		return false;
	}

	class_load_resume(found);

	return true;
}

///////////////////////////////////////////////////////////
/// Linking
///////////////////////////////////////////////////////////

void async_class_linking_park(async_class_linking_t *linking)
{
	linking->delayed_autoloads = CG(delayed_autoloads);
	linking->linking_class = CG(current_linking_class);
	CG(delayed_autoloads) = NULL;
	CG(current_linking_class) = NULL;
}

void async_class_linking_unpark(const async_class_linking_t *linking)
{
	if (UNEXPECTED(linking->delayed_autoloads != NULL)) {
		/* Left by a coroutine that has linked a class meanwhile, and empty. */
		if (CG(delayed_autoloads) != NULL) {
			zend_hash_destroy(CG(delayed_autoloads));
			FREE_HASHTABLE(CG(delayed_autoloads));
		}

		CG(delayed_autoloads) = linking->delayed_autoloads;
	}

	CG(current_linking_class) = linking->linking_class;
}
