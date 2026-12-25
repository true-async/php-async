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

#include "once.h"
#include "php_async.h"
#include "zend_autoload.h"
#include "zend_exceptions.h"

#if ZEND_ASYNC_API_VERSION_NUMBER < ((0 << 16) | (31 << 8))
#error "this php-async needs php-src with the async ABI 0.31 or later"
#endif

typedef struct _async_class_load_s async_class_load_t;

/* A lookup that calls the autoloader or waits. It lives on the stack of its coroutine. */
struct _async_class_load_s
{
	/* In ASYNC_G(class_loads), while `autoloads` or `links` is set. */
	async_class_load_t *prev;
	async_class_load_t *next;
	bool is_listed;
	zend_async_once_t once;
	/* The class whose autoloader runs, NULL while the lookup only waits. */
	const zend_string *autoloads;
	/* The class that is being linked and needs this lookup, or NULL. */
	const zend_string *links;
	/* The class it waits for: another coroutine is busy with it. */
	const zend_string *awaited_class;
	async_once_wait_t wait;
};

/* The autoloader call of the engine, or of an extension that took it over earlier. */
static zend_class_entry *(*call_autoloader)(zend_string *name, zend_string *lc_name) = NULL;

static zend_always_inline zend_coroutine_t *class_load_coroutine(const async_class_load_t *load)
{
	return async_once_coroutine(&load->once);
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
		.once.coroutine = ZEND_ASYNC_CURRENT_COROUTINE,
		.links = links,
	};

	if (links != NULL) {
		class_load_enlist(load);
	}
}

static void class_load_end(async_class_load_t *load)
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

	async_once_end(&load->once);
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

/* How well a lookup bears to be answered as a recursion. */
static int class_load_rank(const async_once_wait_t *wait)
{
	const async_class_load_t *const load =
			(const async_class_load_t *) ((const char *) wait - offsetof(async_class_load_t, wait));

	/* class_exists() for one, where the script may go on. */
	if (load->links == NULL) {
		return ASYNC_ONCE_RANK_BEARABLE;
	}

	/* With the flags of class_load_run() the lookup gets the class. */
	const zend_class_entry *const ce = zend_hash_find_ptr(EG(class_table), (zend_string *) load->awaited_class);

	if (ce != NULL && (ce->ce_flags & (ZEND_ACC_LINKED | ZEND_ACC_NEARLY_LINKED)) != 0) {
		return ASYNC_ONCE_RANK_HARMLESS;
	}

	/* The class that needs it could not be declared. */
	return ASYNC_ONCE_RANK_FATAL;
}

static async_once_result_t class_load_wait(async_class_load_t *load, async_class_load_t *other, const zend_string *name)
{
	load->awaited_class = name;
	load->wait.rank = class_load_rank;

	return async_once_wait(&other->once, &load->wait);
}

static zend_class_entry *class_load_run(async_class_load_t *load, zend_string *name, zend_string *lc_name)
{
	/* A class can extend one whose types are not all checked yet, as in a recursion. */
	const uint32_t flags = ZEND_FETCH_CLASS_NO_AUTOLOAD
		| (load->links != NULL ? ZEND_FETCH_CLASS_ALLOW_NEARLY_LINKED : 0);
	async_class_load_t *other;
	bool waited = false;

	while (UNEXPECTED((other = class_load_find(lc_name)) != NULL)) {
		const async_once_result_t result = class_load_wait(load, other, lc_name);

		if (result == ASYNC_ONCE_REFUSED) {
			return NULL;
		}

		if (result == ASYNC_ONCE_CYCLE) {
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

	volatile async_once_result_t result = ASYNC_ONCE_REFUSED;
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

	return result == ASYNC_ONCE_ENDED;
}

void async_class_load_startup(void)
{
	call_autoloader = zend_autoload;
	zend_autoload = class_load_autoload;
	zend_async_class_link_wait_fn = class_load_wait_for_link;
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
