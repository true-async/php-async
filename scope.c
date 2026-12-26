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
#include "release.h"
#include "scope.h"
#include "async_API.h"
#include "context.h"
#include "zend_attributes.h"
#include "scope_arginfo.h"
#include "zend_common.h"
#include "php_async.h"
#include "exceptions.h"
#include "iterator.h"

#define METHOD(name) PHP_METHOD(Async_Scope, name)

zend_class_entry *async_ce_scope = NULL;
zend_class_entry *async_ce_scope_provider = NULL;
zend_class_entry *async_ce_spawn_strategy = NULL;

static zend_object_handlers async_scope_handlers;

static zend_always_inline void async_scope_add_coroutine(async_scope_t *scope, async_coroutine_t *coroutine)
{
	async_coroutines_vector_t *vector = &scope->coroutines;

	if (vector->data == NULL) {
		vector->data = safe_emalloc(4, sizeof(async_coroutine_t *), 0);
		vector->capacity = 4;
	}

	if (vector->length == vector->capacity) {
		vector->capacity *= 2;
		vector->data = safe_erealloc(vector->data, vector->capacity, sizeof(async_coroutine_t *), 0);
	}

	vector->data[vector->length++] = coroutine;
	coroutine->coroutine.scope = &scope->scope;

	if (ZEND_ASYNC_SCOPE_FAILS_ALONE(&scope->scope)) {
		ZEND_COROUTINE_SET_FAILS_ALONE(&coroutine->coroutine);
	}

	// Increment active coroutines count if coroutine is not zombie
	if (ZEND_COROUTINE_IS_ZOMBIE(&coroutine->coroutine)) {
		scope->zombie_coroutines_count++;
	} else {
		scope->active_coroutines_count++;
	}
}

static zend_always_inline void async_scope_remove_coroutine(async_scope_t *scope, async_coroutine_t *coroutine)
{
	async_coroutines_vector_t *vector = &scope->coroutines;
	for (uint32_t i = 0; i < vector->length; ++i) {
		if (vector->data[i] == coroutine) {
			// Decrement active coroutines count if coroutine was active
			if (false == ZEND_COROUTINE_IS_ZOMBIE(&coroutine->coroutine) && scope->active_coroutines_count > 0) {
				scope->active_coroutines_count--;
			} else if (scope->zombie_coroutines_count > 0) {
				scope->zombie_coroutines_count--;
			}

			vector->data[i] = vector->data[--vector->length];
			return;
		}
	}
}

static zend_always_inline void async_scope_free_coroutines(async_scope_t *scope)
{
	async_coroutines_vector_t *vector = &scope->coroutines;

	if (vector->data != NULL) {
		efree(vector->data);
	}

	vector->data = NULL;
	vector->length = 0;
	vector->capacity = 0;
}

//////////////////////////////////////////////////////////
/// Scope methods
//////////////////////////////////////////////////////////

static void callback_resolve_when_zombie_completed(zend_async_event_t *event,
												   zend_async_event_callback_t *callback,
												   void *result,
												   zend_object *exception);

static bool scope_can_be_disposed(zend_async_scope_t *scope, bool with_zombies, bool can_be_disposed);
static void scope_check_completion_and_notify(async_scope_t *scope, bool with_zombies);

// Finally handlers execution functions
static bool async_scope_call_finally_handlers(async_scope_t *scope);

// Structure for scope finally handlers context
typedef struct
{
	async_scope_t *scope;
	zend_object *composite_exception;
} scope_finally_handlers_context_t;

#define SCOPE_IS_COMPLETED(_scope) ZEND_ASYNC_SCOPE_IS_COMPLETED(&(_scope)->scope)
#define SCOPE_IS_COMPLETELY_DONE(_scope) ZEND_ASYNC_SCOPE_IS_COMPLETELY_DONE(&(_scope)->scope)
#define SCOPE_CAN_BE_DISPOSED(_scope) ZEND_ASYNC_SCOPE_CAN_BE_DISPOSED(&(_scope)->scope)

// Event method forward declarations
static bool scope_event_start(zend_async_event_t *event);
static bool scope_event_stop(zend_async_event_t *event);
static bool scope_add_callback(zend_async_event_t *event, zend_async_event_callback_t *callback);
static bool scope_del_callback(zend_async_event_t *event, zend_async_event_callback_t *callback);
static bool
scope_replay(zend_async_event_t *event, zend_async_event_callback_t *callback, zval *result, zend_object **exception);
static zend_string *scope_info(zend_async_event_t *event);
static bool scope_dispose(zend_async_event_t *scope_event);
static void scope_cancel_by_user(zend_async_scope_t *scope, zend_object *cancellation, bool transfer_error);
static bool scope_is_usable(const zend_async_scope_t *scope);
static bool scope_must_stay_open(const async_scope_t *scope);
static void scope_close_those_over(async_scope_t *scope);

#define THROW_IF_SCHEDULER_CONTEXT \
	if (UNEXPECTED(ZEND_ASYNC_IS_SCHEDULER_CONTEXT)) { \
		async_throw_error("The operation cannot be executed in the scheduler context"); \
		RETURN_THROWS(); \
	}

#define THROW_IF_ASYNC_OFF \
	if (UNEXPECTED(ZEND_ASYNC_OFF)) { \
		async_throw_error("The operation cannot be executed while async is off"); \
		RETURN_THROWS(); \
	}

#define SCHEDULER_LAUNCH \
	if (UNEXPECTED(ZEND_ASYNC_CURRENT_COROUTINE == NULL)) { \
		async_scheduler_launch(); \
		if (UNEXPECTED(EG(exception) != NULL)) { \
			RETURN_THROWS(); \
		} \
	}

#define THIS_SCOPE ((async_scope_object_t *) Z_OBJ_P(ZEND_THIS))

METHOD(inherit)
{
	zend_object *parent_scope_obj = NULL;

	ZEND_PARSE_PARAMETERS_START(0, 1)
	Z_PARAM_OPTIONAL
	Z_PARAM_OBJ_OF_CLASS_OR_NULL(parent_scope_obj, async_ce_scope)
	ZEND_PARSE_PARAMETERS_END();

	zend_async_scope_t *base_parent_scope = NULL;

	if (parent_scope_obj != NULL) {
		async_scope_object_t *parent_obj = (async_scope_object_t *) parent_scope_obj;

		if (UNEXPECTED(parent_obj->scope == NULL)) {
			async_throw_error("Cannot inherit a Scope from a parent Scope that has already been disposed.");
			RETURN_THROWS();
		}

		base_parent_scope = &parent_obj->scope->scope;
	} else {
		base_parent_scope = ZEND_ASYNC_CURRENT_SCOPE;

		// At the top level (no current coroutine yet) fall back to the main
		// scope so an inherited scope still inherits — otherwise it would
		// be treated as a root and pick up the user-facing Not-Safe default
		// of `new Scope()`.
		if (base_parent_scope == NULL && ZEND_ASYNC_MAIN_SCOPE != NULL) {
			base_parent_scope = ZEND_ASYNC_MAIN_SCOPE;
		}
	}

	zend_async_scope_t *new_scope = async_new_scope(base_parent_scope, true);
	if (UNEXPECTED(new_scope == NULL)) {
		RETURN_THROWS();
	}

	// If neither a current scope nor a main scope existed, the new scope is
	// still effectively inherited from the (yet-to-exist) main scope, which
	// is always Safe — preserve that by setting the flag explicitly.
	if (base_parent_scope == NULL) {
		ZEND_ASYNC_SCOPE_SET_DISPOSE_SAFELY(new_scope);
	}

	RETURN_OBJ(new_scope->scope_object);
}

METHOD(provideScope)
{
	ZEND_PARSE_PARAMETERS_NONE();

	RETURN_ZVAL(ZEND_THIS, 1, 0);
}

METHOD(__construct)
{
	ZEND_PARSE_PARAMETERS_NONE();

	// Constructor is called when object is created
	// Main initialization is handled in scope_object_create
}

METHOD(asNotSafely)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_scope_object_t *scope_object = THIS_SCOPE;
	if (UNEXPECTED(scope_object->scope == NULL)) {
		async_throw_error("Scope object has been disposed");
		RETURN_THROWS();
	}

	// Opt out of safe disposal: coroutines outliving the scope are cancelled
	// rather than turned into zombies.
	ZEND_ASYNC_SCOPE_CLR_DISPOSE_SAFELY(&scope_object->scope->scope);

	RETURN_ZVAL(ZEND_THIS, 1, 0);
}

METHOD(allowZombies)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_scope_object_t *scope_object = THIS_SCOPE;
	if (UNEXPECTED(scope_object->scope == NULL)) {
		async_throw_error("Scope object has been disposed");
		RETURN_THROWS();
	}

	// Opt into safe disposal: coroutines outliving the scope become zombies
	// instead of being cancelled.
	ZEND_ASYNC_SCOPE_SET_DISPOSE_SAFELY(&scope_object->scope->scope);

	RETURN_ZVAL(ZEND_THIS, 1, 0);
}

METHOD(spawn)
{
	THROW_IF_ASYNC_OFF;
	THROW_IF_SCHEDULER_CONTEXT;

	zval *args = NULL;
	int args_count = 0;
	HashTable *named_args = NULL;

	zend_fcall_info fci;
	zend_fcall_info_cache fcc;

	ZEND_PARSE_PARAMETERS_START(1, -1)
	Z_PARAM_FUNC(fci, fcc);
	Z_PARAM_VARIADIC_WITH_NAMED(args, args_count, named_args);
	ZEND_PARSE_PARAMETERS_END();

	async_scope_object_t *scope_object = THIS_SCOPE;
	if (UNEXPECTED(scope_object->scope == NULL)) {
		async_throw_error("Scope object has been disposed");
		RETURN_THROWS();
	}

	if (UNEXPECTED(ZEND_ASYNC_SCOPE_IS_CLOSED(&scope_object->scope->scope))) {
		async_throw_error("Cannot spawn a coroutine in a closed scope");
		RETURN_THROWS();
	}

	async_coroutine_t *coroutine = (async_coroutine_t *) ZEND_ASYNC_SPAWN_WITH(&scope_object->scope->scope);
	if (UNEXPECTED(EG(exception))) {
		return;
	}

	ZEND_ASYNC_FCALL_DEFINE(fcall, fci, fcc, args, args_count, named_args);

	coroutine->coroutine.fcall = fcall;
	RETURN_OBJ_COPY(&coroutine->std);
}

METHOD(cancel)
{
	zend_object *cancellation = NULL;

	ZEND_PARSE_PARAMETERS_START(0, 1)
	Z_PARAM_OPTIONAL
	Z_PARAM_OBJ_OF_CLASS_OR_NULL(cancellation, async_ce_cancellation_exception)
	ZEND_PARSE_PARAMETERS_END();

	async_scope_object_t *scope_object = THIS_SCOPE;
	if (UNEXPECTED(scope_object->scope == NULL)) {
		return;
	}

	zend_async_scope_t *scope = &scope_object->scope->scope;

	scope_cancel_by_user(scope, cancellation, false);
}

METHOD(awaitCompletion)
{
	zend_object *cancellation_obj;

	ZEND_PARSE_PARAMETERS_START(1, 1)
	Z_PARAM_OBJ_OF_CLASS(cancellation_obj, async_ce_awaitable)
	ZEND_PARSE_PARAMETERS_END();
	cancellation_obj = async_armed_cancel_token(cancellation_obj);

	// Mark cancellation token as used immediately, before any early returns
	zend_async_event_t *cancellation_event = NULL;
	if (cancellation_obj != NULL) {
		cancellation_event = ZEND_ASYNC_OBJECT_TO_EVENT(cancellation_obj);
		ZEND_ASYNC_EVENT_SET_RESULT_USED(cancellation_event);
		ZEND_ASYNC_EVENT_SET_EXC_CAUGHT(cancellation_event);
	}

	zend_coroutine_t *current_coroutine = ZEND_ASYNC_CURRENT_COROUTINE;
	if (UNEXPECTED(current_coroutine == NULL)) {
		return;
	}

	async_scope_object_t *scope_object = THIS_SCOPE;

	// If the Scope has already been destroyed or closed,
	// we immediately return.
	if (UNEXPECTED(scope_object->scope == NULL || ZEND_ASYNC_SCOPE_IS_CLOSED(&scope_object->scope->scope))) {
		return;
	}

	// If the scope is cancelled, throw cancellation exception
	if (UNEXPECTED(ZEND_ASYNC_SCOPE_IS_CANCELLED(&scope_object->scope->scope))) {
		async_throw_cancellation("The scope has been cancelled");
		RETURN_THROWS();
	}

	// Check for deadlock: current coroutine belongs to this scope or its children
	if (async_scope_contains_coroutine(scope_object->scope, current_coroutine, 0)) {
		async_throw_error(
				"Cannot await completion of scope from a coroutine that belongs to the same scope or its children");
		RETURN_THROWS();
	}
	if (UNEXPECTED(EG(exception))) {
		RETURN_THROWS();
	}

	// Check if scope is already finished (no active coroutines and no child scopes)
	if (scope_object->scope->active_coroutines_count == 0 && scope_object->scope->scope.scopes.length == 0) {
		return;
	}

	ZEND_ASYNC_WAKER_NEW(current_coroutine);
	if (UNEXPECTED(EG(exception))) {
		RETURN_THROWS();
	}

	zend_async_resume_when(
			current_coroutine, &scope_object->scope->scope.event, false, zend_async_waker_callback_resolve, NULL);
	if (UNEXPECTED(EG(exception))) {
		zend_async_waker_clean(current_coroutine);
		RETURN_THROWS();
	}

	if (cancellation_event != NULL) {
		zend_async_resume_when(
				current_coroutine, cancellation_event, false, zend_async_waker_callback_cancel, NULL);
		if (UNEXPECTED(EG(exception))) {
			zend_async_waker_clean(current_coroutine);
			RETURN_THROWS();
		}
	}

	ZEND_ASYNC_SUSPEND();
	zend_async_waker_clean(current_coroutine);
}

/* No coroutine, active or zombie, is left anywhere in the scope tree. The completion
 * predicates cannot answer this: a cancelled scope reports itself completed while its
 * coroutines still run. */
static bool scope_is_empty(const async_scope_t *scope)
{
	if (scope->coroutines.length > 0) {
		return false;
	}

	for (uint32_t i = 0; i < scope->scope.scopes.length; i++) {
		if (false == scope_is_empty((const async_scope_t *) scope->scope.scopes.data[i])) {
			return false;
		}
	}

	return true;
}

static void scope_terminate_coroutines(async_scope_t *scope, zend_object *exit_token)
{
	for (uint32_t i = 0; i < scope->scope.scopes.length; i++) {
		scope_terminate_coroutines((async_scope_t *) scope->scope.scopes.data[i], exit_token);
	}

	for (uint32_t i = 0; i < scope->coroutines.length; i++) {
		async_coroutine_terminate(&scope->coroutines.data[i]->coroutine, exit_token);

		if (UNEXPECTED(EG(exception))) {
			zend_clear_exception();
		}
	}
}

bool async_scope_await_empty(
		zend_async_scope_t *zend_scope, zend_coroutine_t *awaiter,
		zend_fcall_info *error_fci, zend_fcall_info_cache *error_fci_cache,
		zend_async_event_t *cancellation, const zend_ulong timeout_ms)
{
	if (UNEXPECTED(awaiter == NULL || zend_scope == NULL || ZEND_ASYNC_SCOPE_IS_CLOSED(zend_scope))) {
		return false;
	}

	async_scope_t *scope = (async_scope_t *) zend_scope;

	// Deadlock guard: the awaiter must not belong to this scope or its children.
	if (async_scope_contains_coroutine(scope, awaiter, 0)) {
		async_throw_error(
				"Cannot await completion of scope from a coroutine that belongs to the same scope or its children");
		return false;
	}
	if (UNEXPECTED(EG(exception))) {
		return false;
	}

	if (scope_is_empty(scope)) {
		return false;
	}

	// The timer only resumes the awaiter: running out of time is not an error here.
	zend_async_waker_new_with_timeout(awaiter, timeout_ms, NULL);
	if (UNEXPECTED(EG(exception))) {
		return false;
	}

	// Resumes only when the scope tree is empty; routes any child error through the handler.
	scope_coroutine_callback_t *scope_callback = (scope_coroutine_callback_t *) zend_async_coroutine_callback_new(
			awaiter, callback_resolve_when_zombie_completed, sizeof(scope_coroutine_callback_t));
	if (UNEXPECTED(scope_callback == NULL)) {
		ZEND_ASYNC_WAKER_DESTROY(awaiter);
		return false;
	}

	if (error_fci != NULL && error_fci->size != 0) {
		scope_callback->error_fci = error_fci;
		scope_callback->error_fci_cache = error_fci_cache;
	} else {
		scope_callback->error_fci = NULL;
		scope_callback->error_fci_cache = NULL;
	}

	if (UNEXPECTED(!zend_async_resume_when(
			awaiter, &zend_scope->event, false, NULL, &scope_callback->callback))) {
		ZEND_ASYNC_WAKER_DESTROY(awaiter);
		return false;
	}

	if (cancellation != NULL) {
		zend_async_resume_when(awaiter, cancellation, false, zend_async_waker_callback_cancel, NULL);
		if (UNEXPECTED(EG(exception))) {
			zend_async_waker_clean(awaiter);
			return false;
		}
	}

	// A suspend that fails returns at once: reporting a wait would make a drain spin.
	const bool suspended = ZEND_ASYNC_SUSPEND();
	zend_async_waker_clean(awaiter);
	return suspended;
}

/* C core of Scope::awaitAfterCancellation. Suspends `awaiter` until no coroutine, active or
 * zombie, is left in the scope tree. `awaiter` must not belong to `scope`.
 * `error_fci`/`cancellation` are optional. Terminates nothing. */
void async_scope_await_after_cancellation(
		zend_async_scope_t *zend_scope, zend_coroutine_t *awaiter,
		zend_fcall_info *error_fci, zend_fcall_info_cache *error_fci_cache,
		zend_async_event_t *cancellation)
{
	async_scope_await_empty(zend_scope, awaiter, error_fci, error_fci_cache, cancellation, 0);
}

/* The await of a cancelled scope behind the C API (ZEND_ASYNC_SCOPE_AWAIT_AFTER_CANCELLATION).
 * A caller with a cancellation token of its own waits as Scope::awaitAfterCancellation() does.
 * A caller without one drains the scope for good, as the pool's task nursery and the server's
 * handler scope do: whatever outlives each async.shutdown_grace is terminated, and the call
 * returns once the scope is empty. A cancellation the awaiter receives meanwhile does not stop
 * the drain; it is rethrown at the end. */
void async_scope_drain_after_cancellation(
		zend_async_scope_t *zend_scope, zend_coroutine_t *awaiter,
		zend_fcall_info *error_fci, zend_fcall_info_cache *error_fci_cache,
		zend_async_event_t *cancellation)
{
	const zend_long grace_ms = ASYNC_G(shutdown_grace);

	if (cancellation != NULL || grace_ms <= 0) {
		async_scope_await_empty(zend_scope, awaiter, error_fci, error_fci_cache, cancellation, 0);
		return;
	}

	zend_object *received = NULL;

	while (async_scope_await_empty(zend_scope, awaiter, error_fci, error_fci_cache, NULL, (zend_ulong) grace_ms)) {
		if (UNEXPECTED(EG(exception))) {
			if (received == NULL) {
				received = EG(exception);
				GC_ADDREF(received);
			}

			zend_clear_exception();
		}

		async_scope_t *scope = (async_scope_t *) zend_scope;

		if (ZEND_ASYNC_SCOPE_IS_CLOSED(zend_scope) || scope_is_empty(scope)) {
			break;
		}

		zend_object *exit_token = zend_create_unwind_exit();
		scope_terminate_coroutines(scope, exit_token);
		OBJ_RELEASE(exit_token);
	}

	if (received != NULL) {
		if (EG(exception) == NULL) {
			async_rethrow_exception(received);
		} else {
			OBJ_RELEASE(received);
		}
	}
}

METHOD(awaitAfterCancellation)
{
	zend_fcall_info error_handler_fci = { 0 };
	zend_fcall_info_cache error_handler_fcc = { 0 };
	zend_object *cancellation_obj = NULL;

	ZEND_PARSE_PARAMETERS_START(0, 2)
	Z_PARAM_OPTIONAL
	Z_PARAM_FUNC_OR_NULL(error_handler_fci, error_handler_fcc)
	Z_PARAM_OBJ_OF_CLASS_OR_NULL(cancellation_obj, async_ce_awaitable)
	ZEND_PARSE_PARAMETERS_END();
	cancellation_obj = async_armed_cancel_token(cancellation_obj);

	// Mark cancellation token as used immediately, before any early returns
	zend_async_event_t *cancellation_event = NULL;
	if (cancellation_obj != NULL) {
		cancellation_event = ZEND_ASYNC_OBJECT_TO_EVENT(cancellation_obj);
		ZEND_ASYNC_EVENT_SET_RESULT_USED(cancellation_event);
		ZEND_ASYNC_EVENT_SET_EXC_CAUGHT(cancellation_event);
	}

	zend_coroutine_t *current_coroutine = ZEND_ASYNC_CURRENT_COROUTINE;
	if (UNEXPECTED(current_coroutine == NULL)) {
		return;
	}

	async_scope_object_t *scope_object = THIS_SCOPE;
	if (UNEXPECTED(scope_object->scope == NULL || ZEND_ASYNC_SCOPE_IS_CLOSED(&scope_object->scope->scope))) {
		return;
	}

	if (false == ZEND_ASYNC_SCOPE_IS_CANCELLED(&scope_object->scope->scope)) {
		async_throw_error("Attempt to await a Scope that has not been cancelled");
		RETURN_THROWS();
	}

	async_scope_await_after_cancellation(
			&scope_object->scope->scope, current_coroutine,
			error_handler_fci.size != 0 ? &error_handler_fci : NULL,
			error_handler_fci.size != 0 ? &error_handler_fcc : NULL,
			cancellation_event);
}

METHOD(isFinished)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_scope_object_t *scope_object = THIS_SCOPE;
	if (UNEXPECTED(scope_object->scope == NULL)) {
		RETURN_TRUE;
	}

	RETURN_BOOL(SCOPE_IS_COMPLETED(scope_object->scope));
}

METHOD(isClosed)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_scope_object_t *scope_object = THIS_SCOPE;
	if (UNEXPECTED(scope_object->scope == NULL)) {
		RETURN_TRUE;
	}

	RETURN_BOOL(ZEND_ASYNC_SCOPE_IS_CLOSED(&scope_object->scope->scope));
}

METHOD(isCancelled)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_scope_object_t *scope_object = THIS_SCOPE;
	if (UNEXPECTED(scope_object->scope == NULL)) {
		RETURN_BOOL(scope_object->is_cancelled);
	}

	RETURN_BOOL(ZEND_ASYNC_SCOPE_IS_CANCELLED(&scope_object->scope->scope));
}

METHOD(setExceptionHandler)
{
	zend_fcall_info fci;
	zend_fcall_info_cache fcc;

	ZEND_PARSE_PARAMETERS_START(1, 1)
	Z_PARAM_FUNC(fci, fcc)
	ZEND_PARSE_PARAMETERS_END();

	async_scope_object_t *scope_object = THIS_SCOPE;
	if (UNEXPECTED(scope_object->scope == NULL)) {
		async_throw_error("Scope object has been disposed");
		RETURN_THROWS();
	}

	async_scope_t *scope = scope_object->scope;

	// Free existing exception handler if any
	if (scope->exception_fci != NULL || scope->exception_fcc != NULL) {
		zend_free_fci(scope->exception_fci, scope->exception_fcc);
		scope->exception_fci = NULL;
		scope->exception_fcc = NULL;
	}

	// Allocate and copy new handler
	scope->exception_fci = emalloc(sizeof(zend_fcall_info));
	scope->exception_fcc = emalloc(sizeof(zend_fcall_info_cache));
	zend_copy_fci(scope->exception_fci, scope->exception_fcc, &fci, &fcc);
}

METHOD(setChildScopeExceptionHandler)
{
	zend_fcall_info fci;
	zend_fcall_info_cache fcc;

	ZEND_PARSE_PARAMETERS_START(1, 1)
	Z_PARAM_FUNC(fci, fcc)
	ZEND_PARSE_PARAMETERS_END();

	async_scope_object_t *scope_object = THIS_SCOPE;
	if (UNEXPECTED(scope_object->scope == NULL)) {
		async_throw_error("Scope object has been disposed");
		RETURN_THROWS();
	}

	async_scope_t *scope = scope_object->scope;

	// Free existing child exception handler if any
	if (scope->child_exception_fci != NULL || scope->child_exception_fcc != NULL) {
		zend_free_fci(scope->child_exception_fci, scope->child_exception_fcc);
		scope->child_exception_fci = NULL;
		scope->child_exception_fcc = NULL;
	}

	// Allocate and copy new handler
	scope->child_exception_fci = emalloc(sizeof(zend_fcall_info));
	scope->child_exception_fcc = emalloc(sizeof(zend_fcall_info_cache));
	zend_copy_fci(scope->child_exception_fci, scope->child_exception_fcc, &fci, &fcc);
}

METHOD(finally)
{
	zval *callable;

	ZEND_PARSE_PARAMETERS_START(1, 1)
	Z_PARAM_ZVAL(callable)
	ZEND_PARSE_PARAMETERS_END();

	// Validate callable
	if (UNEXPECTED(false == zend_is_callable(callable, 0, NULL))) {
		zend_argument_type_error(1, "argument must be callable");
		RETURN_THROWS();
	}

	async_scope_object_t *scope_object = THIS_SCOPE;
	if (UNEXPECTED(scope_object->scope == NULL)) {
		// Execute callable immediately with scope as parameter
		zval result, param;
		ZVAL_UNDEF(&result);
		ZVAL_OBJ(&param, &scope_object->std);

		if (UNEXPECTED(call_user_function(NULL, NULL, callable, &result, 1, &param) == FAILURE)) {
			zend_throw_error(NULL, "Failed to call finally handler in finished scope");
			zval_ptr_dtor(&result);
			RETURN_THROWS();
		}
		zval_ptr_dtor(&result);
		return;
	}

	async_scope_t *scope = scope_object->scope;

	// Lazy initialization of finally_handlers
	if (scope->finally_handlers == NULL) {
		scope->finally_handlers = zend_new_array(0);
	}

	// Add to queue
	if (UNEXPECTED(zend_hash_next_index_insert(scope->finally_handlers, callable) == NULL)) {
		async_throw_error("Failed to add finally handler to scope");
		RETURN_THROWS();
	}

	Z_TRY_ADDREF_P(callable);
}

METHOD(dispose)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_scope_object_t *scope_object = THIS_SCOPE;
	if (scope_object->scope != NULL) {
		scope_cancel_by_user(&scope_object->scope->scope, NULL, false);
	}
}

METHOD(disposeSafely)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_scope_object_t *scope_object = THIS_SCOPE;
	if (scope_object->scope != NULL) {
		ZEND_ASYNC_SCOPE_CLOSE(&scope_object->scope->scope, true);
	}
}

typedef struct
{
	zend_async_event_callback_t callback;
	async_scope_t *scope;
} scope_timeout_callback_t;

static void scope_timeout_callback_dispose(zend_async_event_callback_t *callback, zend_async_event_t *event)
{
	if (callback->ref_count > 1) {
		callback->ref_count--;
		return;
	}

	callback->ref_count = 0;
	efree(callback);
}

/* Stops and frees the scope's disposeAfterTimeout() timer, if one is pending. */
static void scope_stop_dispose_timer(async_scope_t *scope)
{
	zend_async_event_t *const timer = scope->dispose_timer;

	if (timer == NULL) {
		return;
	}

	scope->dispose_timer = NULL;
	timer->stop(timer);
	timer->dispose(timer);
}

static void scope_timeout_coroutine_entry(void)
{
	zend_coroutine_t *coroutine = ZEND_ASYNC_CURRENT_COROUTINE;
	const async_scope_weak_t *weak = (const async_scope_weak_t *) coroutine->extended_data;
	zend_async_scope_t *scope = weak->scope;

	// Other coroutines ran since the timer fired: the scope may have ended by itself.
	if (false == scope_is_usable(scope) || false == ((async_scope_t *) scope)->dispose_timeout_fired) {
		return;
	}

	zend_object *exception =
			async_new_exception(async_ce_cancellation_exception, "Scope has been disposed due to timeout");

	/* transfer_error = true: this exception is freshly created and owned here;
	 * hand ownership to the cancel path so it is not leaked. */
	scope_cancel_by_user(scope, exception, true);
}

/* Also runs for a coroutine that was cancelled before it started. */
static void scope_timeout_coroutine_dispose(zend_coroutine_t *coroutine)
{
	async_scope_weak_t *weak = (async_scope_weak_t *) coroutine->extended_data;

	coroutine->extended_data = NULL;
	async_scope_weak_release(weak);
}

static void scope_timeout_callback(zend_async_event_t *event,
								   zend_async_event_callback_t *callback,
								   void *result,
								   zend_object *exception)
{
	scope_timeout_callback_t *scope_callback = (scope_timeout_callback_t *) callback;
	async_scope_t *scope = scope_callback->scope;

	/* A pending timer means a live scope: it stops the timer when freed. */
	scope->dispose_timer = NULL;
	event->dispose(event);

	// The main scope is freed with its last coroutine, which can happen before this timer fires.
	if (UNEXPECTED(ZEND_ASYNC_MAIN_SCOPE == NULL)) {
		// A graceful shutdown has cancelled every coroutine already.
		if (ZEND_ASYNC_GRACEFUL_SHUTDOWN) {
			return;
		}

		ZEND_ASYNC_MAIN_SCOPE = ZEND_ASYNC_NEW_SCOPE(NULL);

		if (UNEXPECTED(ZEND_ASYNC_MAIN_SCOPE == NULL)) {
			return;
		}
	}

	zend_coroutine_t *coroutine = ZEND_ASYNC_SPAWN_WITH(ZEND_ASYNC_MAIN_SCOPE);
	if (UNEXPECTED(coroutine == NULL)) {
		return;
	}

	/* Weak: a scope that ends before the coroutine runs must end as it does without a timer. */
	coroutine->internal_entry = scope_timeout_coroutine_entry;
	ZEND_COROUTINE_SET_ANY_STACK(coroutine);
	coroutine->extended_dispose = scope_timeout_coroutine_dispose;
	coroutine->extended_data = async_scope_weak_get(&scope->scope);
	scope->dispose_timeout_fired = true;
}

/* Starts the scope's dispose timer for timeout_ms, replacing a running one.
 * Throws only if the timer cannot be created. */
static void scope_start_dispose_timer(async_scope_t *scope, zend_long timeout_ms)
{
	zend_async_timer_event_t *timer_event = ZEND_ASYNC_NEW_TIMER_EVENT(timeout_ms, false);
	if (UNEXPECTED(timer_event == NULL)) {
		return;
	}

	scope_timeout_callback_t *callback = (scope_timeout_callback_t *) zend_async_event_callback_new(
			scope_timeout_callback, sizeof(scope_timeout_callback_t));
	if (UNEXPECTED(callback == NULL)) {
		timer_event->base.dispose(&timer_event->base);
		return;
	}

	callback->callback.dispose = scope_timeout_callback_dispose;
	callback->scope = scope;

	if (!timer_event->base.add_callback(&timer_event->base, &callback->callback)) {
		/* Not taken by the event, so its dispose won't free the callback. */
		efree(callback);
		timer_event->base.dispose(&timer_event->base);
		return;
	}

	if (!timer_event->base.start(&timer_event->base)) {
		timer_event->base.dispose(&timer_event->base);
		return;
	}

	scope_stop_dispose_timer(scope);
	scope->dispose_timer = &timer_event->base;
}

METHOD(disposeAfterTimeout)
{
	zend_long timeout;

	ZEND_PARSE_PARAMETERS_START(1, 1)
	Z_PARAM_LONG(timeout)
	ZEND_PARSE_PARAMETERS_END();

	if (UNEXPECTED(timeout < 0)) {
		zend_argument_value_error(1, "must be greater than or equal to 0");
		RETURN_THROWS();
	}

	async_scope_object_t *scope_object = THIS_SCOPE;
	if (scope_object->scope == NULL) {
		return;
	}

	if (ZEND_ASYNC_SCOPE_IS_CLOSED(&scope_object->scope->scope)) {
		return;
	}

	async_scope_t *const scope = scope_object->scope;

	if (scope_is_empty(scope)) {
		return;
	}

	scope_start_dispose_timer(scope, timeout);
}

METHOD(getChildScopes)
{
	ZEND_PARSE_PARAMETERS_NONE();

	async_scope_object_t *scope_object = THIS_SCOPE;
	if (UNEXPECTED(scope_object->scope == NULL)) {
		array_init(return_value);
		return;
	}

	array_init_size(return_value, scope_object->scope->scope.scopes.length);

	for (uint32_t i = 0; i < scope_object->scope->scope.scopes.length; i++) {
		zend_async_scope_t *child_scope = scope_object->scope->scope.scopes.data[i];
		if (child_scope->scope_object != NULL) {
			add_next_index_object(return_value, child_scope->scope_object);
			GC_ADDREF(child_scope->scope_object);
		}
	}
}

//////////////////////////////////////////////////////////
/// Scope methods end
//////////////////////////////////////////////////////////
static void callback_resolve_when_zombie_completed(zend_async_event_t *event,
												   zend_async_event_callback_t *callback,
												   void *result,
												   zend_object *exception)
{
	async_scope_t *scope = (async_scope_t *) event;
	scope_coroutine_callback_t *scope_callback = (scope_coroutine_callback_t *) callback;
	zend_coroutine_t *coroutine = scope_callback->callback.coroutine;

	if (UNEXPECTED(exception != NULL && scope_callback->error_fci == NULL)) {
		// No error handler - resume with exception
		ZEND_ASYNC_EVENT_SET_EXCEPTION_HANDLED(event);
		ZEND_ASYNC_RESUME_WITH_ERROR(coroutine, exception, false);
		return;
	}

	if (UNEXPECTED(exception != NULL && scope_callback->error_fci != NULL)) {
		ZEND_ASYNC_EVENT_SET_EXCEPTION_HANDLED(event);

		// Prepare parameters for handler(\Throwable $error, Scope $scope)
		zval params[2];
		ZVAL_OBJ(&params[0], exception);
		ZVAL_OBJ(&params[1], scope->scope.scope_object);

		// Setup function call
		scope_callback->error_fci->param_count = 2;
		scope_callback->error_fci->params = params;

		zval retval;
		ZVAL_UNDEF(&retval);
		scope_callback->error_fci->retval = &retval;

		if (UNEXPECTED(zend_call_function(scope_callback->error_fci, scope_callback->error_fci_cache) == FAILURE)) {
			zval_ptr_dtor(&retval);
			ZEND_ASYNC_RESUME_WITH_ERROR(
					coroutine,
					async_new_exception(async_ce_async_exception, "Failed to call error handler in scope completion"),
					true);

			return;
		}

		if (UNEXPECTED(EG(exception))) {
			ZEND_ASYNC_RESUME_WITH_ERROR(coroutine, EG(exception), false);
			zend_clear_exception();
			return;
		}

		zval_ptr_dtor(&retval);
	}

	if (scope_is_empty(scope)) {
		ZEND_ASYNC_RESUME(coroutine);
	}
}

bool async_scope_contains_coroutine(async_scope_t *scope, zend_coroutine_t *coroutine, uint32_t depth)
{
	// Protect against stack overflow
	if (UNEXPECTED(depth > ASYNC_SCOPE_MAX_RECURSION_DEPTH)) {
		async_throw_error("Maximum recursion depth exceeded while checking coroutine containment");
		return false;
	}

	// Check if coroutine belongs directly to this scope
	for (uint32_t i = 0; i < scope->coroutines.length; i++) {
		if (&scope->coroutines.data[i]->coroutine == coroutine) {
			return true;
		}
	}

	// Recursively check child scopes
	for (uint32_t i = 0; i < scope->scope.scopes.length; i++) {
		async_scope_t *child_scope = (async_scope_t *) scope->scope.scopes.data[i];
		// Skip recursion if child scope has no coroutines
		if (child_scope->coroutines.length == 0 && child_scope->scope.scopes.length == 0) {
			continue;
		}
		if (async_scope_contains_coroutine(child_scope, coroutine, depth + 1)) {
			return true;
		}
	}

	return false;
}

void async_scope_notify_coroutine_finished(async_coroutine_t *coroutine)
{
	async_scope_t *scope = (async_scope_t *) coroutine->coroutine.scope;

	ZEND_ASSERT(scope != NULL && "Coroutine must belong to a valid scope");

	async_scope_remove_coroutine(scope, coroutine);
	scope_check_completion_and_notify(scope, true);
	scope->scope.try_to_dispose(&scope->scope);
}

void async_scope_forget_coroutine(async_coroutine_t *coroutine)
{
	async_scope_remove_coroutine((async_scope_t *) coroutine->coroutine.scope, coroutine);
	coroutine->coroutine.scope = NULL;
}

void async_scope_mark_closed(zend_async_scope_t *zend_scope)
{
	const async_scope_t *scope = (async_scope_t *) zend_scope;

	for (uint32_t i = 0; i < scope->scope.scopes.length; i++) {
		async_scope_mark_closed(scope->scope.scopes.data[i]);
	}

	for (uint32_t i = 0; i < scope->coroutines.length; i++) {
		scope->coroutines.data[i]->scope_closed = true;
	}
}

void async_scope_mark_coroutine_zombie(async_coroutine_t *coroutine)
{
	async_scope_t *scope = (async_scope_t *) coroutine->coroutine.scope;

	// Check if coroutine was active before becoming zombie
	if (false == ZEND_COROUTINE_IS_ZOMBIE(&coroutine->coroutine)) {
		// Mark as zombie and decrement active count
		ZEND_COROUTINE_SET_ZOMBIE(&coroutine->coroutine);
		if (scope->active_coroutines_count > 0) {
			scope->active_coroutines_count--;
			scope->zombie_coroutines_count++;
		}

		// Check if scope and its parents are completed and notify
		scope_check_completion_and_notify(scope, false);
	}
}

static bool scope_before_coroutine_enqueue(zend_coroutine_t *coroutine, zend_async_scope_t *zend_scope, zval *result)
{
	async_scope_t *scope = (async_scope_t *) zend_scope;

	async_scope_add_coroutine(scope, (async_coroutine_t *) coroutine);
	return true;
}

static void scope_after_coroutine_enqueue(zend_coroutine_t *coroutine, zend_async_scope_t *scope)
{
}

static zend_always_inline bool try_to_handle_exception(async_scope_t *current_scope,
													   async_scope_t *from_scope,
													   zend_object *exception,
													   async_coroutine_t *coroutine);

static void scope_mark_cancelled(async_scope_t *scope)
{
	ZEND_ASYNC_SCOPE_SET_CANCELLED(&scope->scope);

	if (scope->scope.scope_object != NULL) {
		((async_scope_object_t *) scope->scope.scope_object)->is_cancelled = true;
	}
}

/* disposeSafely() lets the running coroutines go on as zombies; a cancel() or dispose() after it is
 * meant for them. The coroutines the first cancel() met have got their cancellation; one spawned after
 * it is not cancelled by the next, nor are the finally handlers. */
static void scope_cancel_zombies(async_scope_t *scope)
{
	for (uint32_t i = 0; i < scope->scope.scopes.length; i++) {
		scope_cancel_zombies((async_scope_t *) scope->scope.scopes.data[i]);
	}

	for (uint32_t i = 0; i < scope->coroutines.length; i++) {
		async_coroutine_t *coroutine = scope->coroutines.data[i];

		if (ZEND_COROUTINE_IS_ZOMBIE(&coroutine->coroutine) && false == coroutine->cancellation_thrown) {
			ZEND_ASYNC_CANCEL(&coroutine->coroutine, NULL, false);
		}
	}
}

/* A cancellation asked for by the user, by a method or a timeout. */
static void scope_cancel_by_user(zend_async_scope_t *scope, zend_object *cancellation, const bool transfer_error)
{
	const bool is_safely = ZEND_ASYNC_SCOPE_IS_DISPOSE_SAFELY(scope);

	if (false == is_safely) {
		scope_cancel_zombies((async_scope_t *) scope);
	}

	async_scope_mark_closed(scope);
	ZEND_ASYNC_SCOPE_CANCEL(scope, cancellation, transfer_error, is_safely);
}

/* The finally handlers of what has ended run whatever becomes of the scope, as in a shutdown. Once they run, they are
 * cancelled like any code. */
static zend_always_inline bool is_finally_to_come(const async_coroutine_t *coroutine)
{
	return coroutine->runs_finally_handlers && coroutine->coroutine.internal_entry != NULL
		   && false == ZEND_COROUTINE_IS_STARTED(&coroutine->coroutine) && false == ASYNC_G(shutdown_grace_over)
		   && false == CG(unclean_shutdown);
}

static bool scope_catch_or_cancel(zend_async_scope_t *scope,
								  zend_coroutine_t *coroutine,
								  zend_async_scope_t *from_scope,
								  zend_object *exception,
								  bool transfer_error,
								  const bool is_safely,
								  const bool is_cancellation)
{
	async_scope_t *async_scope = (async_scope_t *) scope;
	transfer_error = exception != NULL ? transfer_error : false;

	// Only ZEND_ASYNC_SCOPE_CLOSE() and a cancel without an exception come here with neither: a request
	// to close, also from extensions such as curl. A failure that spreads names the scope it comes from.
	if (is_cancellation && exception == NULL && from_scope == NULL) {
		async_scope_mark_closed(scope);
	}

	// If this is a user action rather than an error propagated from a coroutine,
	// and the Scope is already closed, exit immediately.
	if (UNEXPECTED(is_cancellation && ZEND_ASYNC_SCOPE_IS_CLOSED(&async_scope->scope))) {
		if (transfer_error) {
			OBJ_RELEASE(exception);
		}

		return true; // Already closed
	}

	// If the Scope::dispose() method was called by the user, and the Scope has fully completed execution at this point,
	// we can transition it to the CLOSED status and invoke the finalizing handlers right here.
	if (is_cancellation && SCOPE_IS_COMPLETELY_DONE(async_scope)) {
		if (transfer_error) {
			OBJ_RELEASE(exception);
		}

		if (scope_is_empty(async_scope) &&
			false == (async_scope->close_when_empty && scope_must_stay_open(async_scope))) {
			ZEND_ASYNC_SCOPE_SET_CLOSED(&async_scope->scope);
			async_scope_call_finally_handlers(async_scope);
			return true;
		}

		// A cancelled scope counts as done while its coroutines still end, and so does the parent of
		// one. Nobody can wait for a closed scope, so scope_close_if_over() closes it after the last
		// of them.
		scope_mark_cancelled(async_scope);
		async_scope->close_when_empty = true;

		return true;
	}

	if (is_cancellation && exception == NULL) {
		exception = async_new_exception(async_ce_cancellation_exception, "Scope was cancelled");
		transfer_error = true;
		if (UNEXPECTED(EG(exception))) {
			return false;
		}
	}

	if (UNEXPECTED(exception == NULL)) {
		return true;
	}

	bool result = true;
	const zend_object *const caught = exception;

	//
	// Exception propagation algorithm through the Scope hierarchy:
	//
	// 1. If the current Scope is a parent of the original one, and it has a child_exception_fcc handler, we use it.
	// 2. Otherwise, we try to use the exception_fci handler.
	// 3. Otherwise, we cancel the Scope.
	// 4. We invoke all callback functions. If they absorb the exception, we stop unwinding the Scope hierarchy.
	// 5. Otherwise, we move to the next parent or exit.
	//
	// What a handler throws goes on instead, with the exception it was called for as the previous one. If nobody takes that
	// either, it is left in EG(exception).
	//

	if (false == is_cancellation && (async_scope->exception_fci != NULL || async_scope->child_exception_fci != NULL) &&
		try_to_handle_exception(
				async_scope, (async_scope_t *) from_scope, exception, (async_coroutine_t *) coroutine)) {
		goto exit_true;
	}

	scope_mark_cancelled(async_scope);

	// If an unexpected exception occurs during the function's execution, we combine them into one.
	if (EG(exception)) {
		exception = zend_exception_merge(exception, true, transfer_error);
		transfer_error = true; // Because we owned the exception
	}

	zend_object *critical_exception = NULL;
	zend_async_scope_t *this_scope = &async_scope->scope;
	zend_async_scopes_vector_t *scopes = &this_scope->scopes;

	// First cancel all children scopes
	for (uint32_t i = 0; i < scopes->length; ++i) {
		async_scope_t *child_scope = (async_scope_t *) scopes->data[i];
		child_scope->scope.catch_or_cancel(&child_scope->scope,
										   coroutine,
										   this_scope,
										   // In CATCH mode, we don’t pass the exception that caused the cancellation
										   // to the child Scopes; instead, a new cancellation exception is generated.
										   is_cancellation ? exception : NULL,
										   false,
										   is_safely,
										   true);

		if (UNEXPECTED(EG(exception))) {
			critical_exception = zend_exception_merge(critical_exception, true, true);
		}
	}

	// Then cancel all coroutines
	for (uint32_t i = 0; i < async_scope->coroutines.length; ++i) {
		async_coroutine_t *scope_coroutine = async_scope->coroutines.data[i];

		if (UNEXPECTED(is_finally_to_come(scope_coroutine))) {
			continue;
		}

		ZEND_ASYNC_CANCEL_EX(&scope_coroutine->coroutine, is_cancellation ? exception : NULL, false, is_safely);
		if (UNEXPECTED(EG(exception))) {
			critical_exception = zend_exception_merge(critical_exception, true, true);
		}
	}

	// When the Scope is already in a cancelled state,
	// we now notify all listeners about it, passing them the error.
	ZEND_ASYNC_CALLBACKS_NOTIFY(&async_scope->scope.event, NULL, exception);
	if (UNEXPECTED(EG(exception))) {
		critical_exception = zend_exception_merge(critical_exception, true, true);
	}

	if (UNEXPECTED(critical_exception)) {
		async_rethrow_exception(critical_exception);
		goto exit_false;
	}

	if (ZEND_ASYNC_EVENT_IS_EXCEPTION_HANDLED(&async_scope->scope.event)) {
		goto exit_true;
	}

	// If it’s the exception-catching mode, we keep moving up the hierarchy.
	if (false == is_cancellation && async_scope->scope.parent_scope != NULL) {
		zend_async_scope_t *parent_scope = async_scope->scope.parent_scope;

		if (parent_scope->catch_or_cancel(
					parent_scope, coroutine, &async_scope->scope, exception, false, is_safely, false)) {
			goto exit_true;
		}
	}

	/* A handler has thrown it and none above has taken it. The caller knows only of the one it was called for. */
	if (exception != caught && EG(exception) == NULL) {
		EG(exception) = exception;
		transfer_error = false;
	}

exit_false:
	result = false;
exit_true:

	if (transfer_error) {
		OBJ_RELEASE(exception);
	}

	return result;
}

static bool scope_try_to_dispose(zend_async_scope_t *scope)
{
	async_scope_t *async_scope = (async_scope_t *) scope;

	if (ZEND_ASYNC_SCOPE_IS_DISPOSING(scope)) {
		return true;
	}

	if (false == SCOPE_CAN_BE_DISPOSED(async_scope)) {
		// Whoever held the scope and lets it go comes here.
		scope_close_those_over(async_scope);
		return false;
	}

	ZEND_ASYNC_SCOPE_SET_DISPOSING(scope);

	// Dispose all child scopes
	for (uint32_t i = 0; i < async_scope->scope.scopes.length; ++i) {
		async_scope_t *child_scope = (async_scope_t *) async_scope->scope.scopes.data[i];
		child_scope->scope.event.dispose(&child_scope->scope.event);
		if (UNEXPECTED(EG(exception))) {
			ZEND_ASYNC_SCOPE_CLR_DISPOSING(scope);
			// If an exception occurs during child scope disposal, we stop further processing
			return false;
		}
	}

	ZEND_ASYNC_SCOPE_CLR_DISPOSING(scope);

	// Dispose the scope
	async_scope->scope.event.dispose(&async_scope->scope.event);
	return true;
}

static bool scope_event_start(zend_async_event_t *event)
{
	// Empty implementation - scopes don't need explicit start
	return true;
}

static bool scope_event_stop(zend_async_event_t *event)
{
	// Empty implementation - scopes don't need explicit stop
	return true;
}

static bool scope_add_callback(zend_async_event_t *event, zend_async_event_callback_t *callback)
{
	return zend_async_callbacks_push(event, callback);
}

static bool scope_del_callback(zend_async_event_t *event, zend_async_event_callback_t *callback)
{
	return zend_async_callbacks_remove(event, callback);
}

static bool
scope_replay(zend_async_event_t *event, zend_async_event_callback_t *callback, zval *result, zend_object **exception)
{
	async_scope_t *scope = (async_scope_t *) event;

	// Scope can only be replayed if it's finished (no active coroutines or child scopes)
	if (UNEXPECTED(scope->coroutines.length > 0 || scope->scope.scopes.length > 0)) {
		ZEND_ASSERT("Cannot replay scope, because the scope is not finished");
		return false;
	}

	if (callback != NULL) {
		// For finished scopes, we don't have a specific result, so pass UNDEF
		zval undef_result;
		ZVAL_UNDEF(&undef_result);
		callback->callback(event, callback, &undef_result, NULL);
		return true;
	}

	if (result != NULL) {
		// Finished scope has no meaningful result
		ZVAL_NULL(result);
	}

	// No exception to propagate from finished scope
	if (exception != NULL) {
		*exception = NULL;
	}

	return true;
}

bool async_event_is_scope(const zend_async_event_t *event)
{
	return event->info == scope_info;
}

static zend_string *scope_info(zend_async_event_t *event)
{
	async_scope_t *scope = (async_scope_t *) event;
	uint32_t scope_id = 0;

	if (scope->scope.scope_object != NULL) {
		scope_id = scope->scope.scope_object->handle;
	}

	if (scope->filename != NULL) {
		return zend_strpprintf(0, "Scope #%d created at %s:%d", scope_id, ZSTR_VAL(scope->filename), scope->lineno);
	} else {
		return zend_strpprintf(0, "Scope #%d", scope_id);
	}
}

async_scope_weak_t *async_scope_weak_get(zend_async_scope_t *zend_scope)
{
	async_scope_t *scope = (async_scope_t *) zend_scope;

	if (scope->weak == NULL) {
		async_scope_weak_t *weak = emalloc(sizeof(async_scope_weak_t));
		weak->ref_count = 1; // the scope's own
		weak->scope = zend_scope;
		weak->outer = zend_scope->parent_scope != NULL ? async_scope_weak_get(zend_scope->parent_scope) : NULL;
		scope->weak = weak;
	}

	scope->weak->ref_count++;
	return scope->weak;
}

void async_scope_weak_release(async_scope_weak_t *weak)
{
	while (weak != NULL && --weak->ref_count == 0) {
		async_scope_weak_t *outer = weak->outer;
		efree(weak);
		weak = outer;
	}
}

static bool scope_is_usable(const zend_async_scope_t *scope)
{
	return scope != NULL && false == ZEND_ASYNC_SCOPE_IS_DISPOSING(scope) && false == ZEND_ASYNC_SCOPE_IS_CLOSED(scope) &&
		false == ((const async_scope_t *) scope)->is_over;
}

zend_async_scope_t *async_scope_weak_resolve(const async_scope_weak_t *weak)
{
	if (weak == NULL) {
		/* As in spawn_default_scope(): the main scope appears with the first use of the scheduler. */
		if (ZEND_ASYNC_MAIN_SCOPE == NULL) {
			ZEND_ASYNC_MAIN_SCOPE = ZEND_ASYNC_NEW_SCOPE(NULL);
		}

		return scope_is_usable(ZEND_ASYNC_MAIN_SCOPE) ? ZEND_ASYNC_MAIN_SCOPE : ZEND_ASYNC_NEW_SCOPE(NULL);
	}

	if (scope_is_usable(weak->scope)) {
		return weak->scope;
	}

	const async_scope_weak_t *outer = weak->outer;

	while (outer != NULL && false == scope_is_usable(outer->scope)) {
		outer = outer->outer;
	}

	zend_async_scope_t *parent_scope = outer != NULL ? outer->scope : ZEND_ASYNC_MAIN_SCOPE;

	// The main scope goes with its last coroutine, before the last objects do.
	return ZEND_ASYNC_NEW_SCOPE(scope_is_usable(parent_scope) ? parent_scope : NULL);
}

static bool scope_dispose(zend_async_event_t *scope_event)
{
	async_scope_t *scope = (async_scope_t *) scope_event;

	if (ZEND_ASYNC_SCOPE_IS_DISPOSING(&scope->scope)) {
		return true;
	}

	if (ZEND_ASYNC_EVENT_REFCOUNT(scope_event) > 1) {
		// Callbacks drop references of their own: with the last of them the scope must not go from under
		// the loop, so this reference is given back after it.
		ZEND_ASYNC_SCOPE_SET_DISPOSING(&scope->scope);
		ZEND_ASYNC_CALLBACKS_NOTIFY(scope_event, NULL, NULL);
		zend_async_callbacks_free(&scope->scope.event);
		ZEND_ASYNC_SCOPE_CLR_DISPOSING(&scope->scope);

		if (EXPECTED(ZEND_ASYNC_EVENT_REFCOUNT(scope_event) > 1)) {
			ZEND_ASYNC_EVENT_DEL_REF(scope_event);
			scope->is_over = true;
		} else {
			scope->scope.try_to_dispose(&scope->scope);
		}

		return true;
	}

	// Keep ref_count=1 as a guard during disposal.
	// Callbacks, child scope disposal, and finally handlers may create new child scopes
	// that reference this scope as parent. They must not see ref_count=0.
	// The DISPOSING flag prevents re-entrant calls to scope_dispose.
	if (ZEND_ASYNC_EVENT_REFCOUNT(scope_event) == 0) {
		ZEND_ASYNC_EVENT_ADD_REF(scope_event);
	}

	ZEND_ASYNC_SCOPE_SET_DISPOSING(&scope->scope);

	ZEND_ASSERT(scope->coroutines.length == 0 && "Scope should be empty before disposal");

	// Dispose all child scopes
	for (uint32_t i = 0; i < scope->scope.scopes.length; ++i) {
		async_scope_t *child_scope = (async_scope_t *) scope->scope.scopes.data[i];
		// We are breaking the link between the parent and the child; it is no longer needed.
		child_scope->scope.parent_scope = NULL;
		child_scope->scope.event.dispose(&child_scope->scope.event);
		if (UNEXPECTED(EG(exception))) {
			ZEND_ASYNC_SCOPE_CLR_DISPOSING(&scope->scope);
			return false;
		}
	}

	zend_object *critical_exception = NULL;

	//
	// Notifying subscribers one last time that the scope has been definitively completed.
	//
	ZEND_ASYNC_CALLBACKS_NOTIFY(scope_event, NULL, NULL);
	zend_async_callbacks_free(&scope->scope.event);
	if (UNEXPECTED(EG(exception))) {
		critical_exception = zend_exception_merge(critical_exception, true, true);
	}

	if (scope->finally_handlers != NULL && zend_hash_num_elements(scope->finally_handlers) > 0 &&
		async_scope_call_finally_handlers(scope)) {
		// Finally handlers spawned coroutines — scope stays alive.
		// Guard ref is already in place (ref_count was kept at 1).
		scope->dispose_timeout_fired = false;

		if (critical_exception) {
			async_spawn_and_throw(critical_exception, &scope->scope, 0);
		}
		ZEND_ASYNC_SCOPE_CLR_DISPOSING(&scope->scope);
		return true;
	}

	// Drop the guard ref before freeing.
	ZEND_ASYNC_EVENT_DEL_REF(scope_event);
	if (ZEND_ASYNC_EVENT_REFCOUNT(scope_event) > 0) {
		// Someone added refs during dispose — scope stays alive.
		ZEND_ASYNC_SCOPE_CLR_DISPOSING(&scope->scope);
		return true;
	}

	// The timer holds no reference: it must not fire into a freed scope.
	scope_stop_dispose_timer(scope);
	zend_async_time_limit_forget(&scope->scope);

	if (scope->scope.parent_scope) {
		zend_async_scope_t *parent_scope = scope->scope.parent_scope;
		// With no child left the parent is disposed there, if nothing else keeps it.
		const bool has_other_children = parent_scope->scopes.length > 1;

		zend_async_scope_remove_child(parent_scope, &scope->scope);

		if (has_other_children) {
			scope_close_those_over((async_scope_t *) parent_scope);
		}
	}

	if (scope->scope.context != NULL) {
		async_context_t *context = (async_context_t *) scope->scope.context;
		context->scope = NULL;
		async_release_object(&context->std, NULL);
	}

	if (scope->scope.scope_object != NULL) {
		((async_scope_object_t *) scope->scope.scope_object)->scope = NULL;
		scope->scope.scope_object = NULL;
	}

	// Free spawn location filename
	if (scope->filename != NULL) {
		zend_string_release(scope->filename);
		scope->filename = NULL;
	}

	// Free exception handlers
	if (scope->exception_fci != NULL || scope->exception_fcc != NULL) {
		zend_free_fci(scope->exception_fci, scope->exception_fcc);
		scope->exception_fci = NULL;
		scope->exception_fcc = NULL;
	}
	if (scope->child_exception_fci != NULL || scope->child_exception_fcc != NULL) {
		zend_free_fci(scope->child_exception_fci, scope->child_exception_fcc);
		scope->child_exception_fci = NULL;
		scope->child_exception_fcc = NULL;
	}

	// Free finally handlers
	if (scope->finally_handlers != NULL) {
		zend_hash_destroy(scope->finally_handlers);
		FREE_HASHTABLE(scope->finally_handlers);
		scope->finally_handlers = NULL;
	}

	zend_async_callbacks_free(&scope->scope.event);
	async_scope_free_coroutines(scope);
	zend_async_scope_free_children(&scope->scope);

	// Code that runs after the main scope is gone (a timer, a late spawn) reads this global.
	if (ZEND_ASYNC_MAIN_SCOPE == &scope->scope) {
		ZEND_ASYNC_MAIN_SCOPE = NULL;
	}

	// Last: a destructor that ran above may have asked for the reference.
	if (scope->weak != NULL) {
		scope->weak->scope = NULL;
		async_scope_weak_release(scope->weak);
		scope->weak = NULL;
	}

	efree(scope);

	if (critical_exception != NULL) {
		async_rethrow_exception(critical_exception);
	}
	return true;
}

zend_async_scope_t *async_new_scope(zend_async_scope_t *parent_scope, const bool with_zend_object)
{
	async_scope_t *scope = ecalloc(1, sizeof(async_scope_t));
	async_scope_object_t *scope_object = NULL;
	scope->scope.scope_object = NULL;

	if (with_zend_object) {
		scope_object = ZEND_OBJECT_ALLOC_EX(sizeof(async_scope_object_t), async_ce_scope);

		zend_object_std_init(&scope_object->std, async_ce_scope);
		object_properties_init(&scope_object->std, async_ce_scope);

		if (UNEXPECTED(EG(exception))) {
			efree(scope);
			OBJ_RELEASE(&scope_object->std);
			return NULL;
		}

		scope_object->scope = scope;
		scope_object->is_cancelled = false;
		scope->scope.scope_object = &scope_object->std;
	}

	scope->scope.parent_scope = parent_scope;
	scope->scope.request_scope = parent_scope != NULL ? parent_scope->request_scope : NULL;
	zend_async_event_t *event = &scope->scope.event;

	// Inherit DISPOSE_SAFELY from parent. For root scopes without parent:
	//   - internal/main scope (no zend object) defaults to Safe (zombie-friendly).
	//   - user-created `new Scope()` (with zend object) defaults to Not-Safe;
	//     callers opt back in via Scope::allowZombies().
	if (parent_scope != NULL) {
		if (ZEND_ASYNC_SCOPE_IS_DISPOSE_SAFELY(parent_scope)) {
			ZEND_ASYNC_SCOPE_SET_DISPOSE_SAFELY(&scope->scope);
		}

		if (ZEND_ASYNC_SCOPE_FAILS_ALONE(parent_scope)) {
			ZEND_ASYNC_SCOPE_SET_FAILS_ALONE(&scope->scope);
		}
	} else if (!with_zend_object) {
		ZEND_ASYNC_SCOPE_SET_DISPOSE_SAFELY(&scope->scope);
	}

	event->ref_count = 1; // Initialize reference count

	scope->scope.before_coroutine_enqueue = scope_before_coroutine_enqueue;
	scope->scope.after_coroutine_enqueue = scope_after_coroutine_enqueue;
	scope->scope.can_be_disposed = scope_can_be_disposed;
	scope->scope.catch_or_cancel = scope_catch_or_cancel;
	scope->scope.try_to_dispose = scope_try_to_dispose;
	scope->coroutines.length = 0;
	scope->coroutines.capacity = 0;
	scope->coroutines.data = NULL;
	scope->active_coroutines_count = 0;

	// Initialize spawn location
	scope->filename = NULL;
	scope->lineno = 0;
	zend_apply_current_filename_and_line(&scope->filename, &scope->lineno);

	// Initialize exception handlers
	scope->exception_fci = NULL;
	scope->exception_fcc = NULL;
	scope->child_exception_fci = NULL;
	scope->child_exception_fcc = NULL;

	// Initialize finally handlers
	scope->finally_handlers = NULL;

	event->start = scope_event_start;
	event->stop = scope_event_stop;
	event->add_callback = scope_add_callback;
	event->del_callback = scope_del_callback;
	event->replay = scope_replay;
	event->info = scope_info;
	event->dispose = scope_dispose;

	if (parent_scope != NULL) {
		zend_async_scope_add_child(parent_scope, &scope->scope);
	}

	return &scope->scope;
}

zend_object *scope_object_create(zend_class_entry *class_entry)
{
	zend_async_scope_t *scope = async_new_scope(NULL, true);

	if (UNEXPECTED(scope == NULL)) {
		return NULL;
	}

	return scope->scope_object;
}

/* The object may go while an exception unwinds the stack: the exception belongs to the code that threw it, not to
 * the scope, and goes on after the call. */
static void scope_dispose_with_object(async_scope_t *scope)
{
	async_exception_stash_t stash;
	async_exception_stash(&stash);
	async_coroutine_disposal_t disposal;
	async_coroutine_disposal_begin(&disposal);

	// At this point, the user-defined Scope object is about to be destroyed.
	// This means we are obligated to cancel the Scope and all its child Scopes along with their coroutines.
	// However, the Scope itself will not be destroyed.
	if (false == scope->scope.try_to_dispose(&scope->scope)) {
		zend_object *exception = async_new_exception(async_ce_cancellation_exception,
													 "Scope is being disposed due to object destruction");

		async_scope_mark_closed(&scope->scope);
		ZEND_ASYNC_SCOPE_CANCEL(&scope->scope, exception, true, ZEND_ASYNC_SCOPE_IS_DISPOSE_SAFELY(&scope->scope));
	}

	async_coroutine_disposal_end(&disposal);
	async_exception_unstash(&stash);
}

static void scope_destroy(zend_object *object)
{
	async_scope_object_t *scope_object = (async_scope_object_t *) object;

	if (scope_object->scope == NULL) {
		return;
	}

	async_scope_t *scope = scope_object->scope;
	scope_object->scope = NULL;
	scope->scope.scope_object = NULL;

	scope_dispose_with_object(scope);
}

static HashTable *scope_object_gc(zend_object *object, zval **table, int *num)
{
	async_scope_object_t *scope_obj = (async_scope_object_t *) object;
	async_scope_t *scope = scope_obj->scope;

	if (scope == NULL) {
		*table = NULL;
		*num = 0;
		return NULL; // No scope to collect
	}

	zend_get_gc_buffer *buf = zend_get_gc_buffer_create();

	/* Add exception handler ZVALs if present */
	if (scope->exception_fci) {
		zend_get_gc_buffer_add_zval(buf, &scope->exception_fci->function_name);
	}

	/* Add child exception handler ZVALs if present */
	if (scope->child_exception_fci) {
		zend_get_gc_buffer_add_zval(buf, &scope->child_exception_fci->function_name);
	}

	/* Add finally handlers if present */
	if (scope->finally_handlers) {
		zval *val;
		ZEND_HASH_FOREACH_VAL(scope->finally_handlers, val)
		{
			zend_get_gc_buffer_add_zval(buf, val);
		}
		ZEND_HASH_FOREACH_END();
	}

	/* The scope owns the Context object, which exposes its values and keys to GC. */
	if (scope->scope.context) {
		async_context_t *context = (async_context_t *) scope->scope.context;
		zend_get_gc_buffer_add_obj(buf, &context->std);
	}

	zend_get_gc_buffer_use(buf, table, num);
	return NULL;
}

static void scope_object_free(zend_object *object)
{
	async_scope_object_t *scope_object = (async_scope_object_t *) object;
	async_scope_t *scope = scope_object->scope;

	if (scope != NULL) {
		scope_object->scope = NULL;
		scope->scope.scope_object = NULL;
	}

	zend_object_std_dtor(object);

	/* The destructor has done it, unless a fatal error has kept it from running. */
	if (scope != NULL) {
		scope_dispose_with_object(scope);
	}
}

void async_register_scope_ce(void)
{
	async_ce_scope_provider = register_class_Async_ScopeProvider();
	async_ce_spawn_strategy = register_class_Async_SpawnStrategy(async_ce_scope_provider);
	async_ce_scope = register_class_Async_Scope(async_ce_scope_provider);

	async_ce_scope->create_object = scope_object_create;
	async_ce_scope->default_object_handlers = &async_scope_handlers;

	async_scope_handlers = std_object_handlers;

	async_scope_handlers.clone_obj = NULL;
	async_scope_handlers.dtor_obj = scope_destroy;
	async_scope_handlers.get_gc = scope_object_gc;
	async_scope_handlers.free_obj = scope_object_free;
}

/**
 * Recursively checks if a scope and all its children are completed.
 * A scope is considered completed when:
 * - It is closed OR
 * - It has no active coroutines AND all child scopes are also completed
 */
static bool scope_can_be_disposed(zend_async_scope_t *zend_scope, bool with_zombies, bool can_be_disposed)
{
	async_scope_t *scope = (async_scope_t *) zend_scope;

	if (scope == NULL) {
		return true;
	}

	// If scope is closed or cancelled, it's considered completed
	if (false == can_be_disposed &&
		(ZEND_ASYNC_SCOPE_IS_CLOSED(&scope->scope) || ZEND_ASYNC_SCOPE_IS_CANCELLED(&scope->scope))) {
		return true;
	}

	// If scope has active coroutines, it's not completed
	if ((with_zombies ? (scope->active_coroutines_count + scope->zombie_coroutines_count)
					  : scope->active_coroutines_count) > 0) {
		return false;
	}

	// Owner-pinned scopes (TaskGroup, curl event, etc.) refuse disposal while
	// ZEND_ASYNC_SCOPE_F_OWNER_PINNED is set. The owner clears the flag in its
	// dtor to release the pin. This prevents parent-cascade disposal from
	// freeing a scope while the C-level owner still holds a raw pointer.
	if (can_be_disposed && (ZEND_ASYNC_SCOPE_IS_OWNER_PINNED(&scope->scope) || scope->borrowers > 0 || scope->finally_iterators > 0)) {
		return false;
	}

	// If a Scope has no active coroutines,
	// it can be disposed provided that it is either cancelled or
	// its Zend object has already been destroyed.
	if (can_be_disposed &&
		false == (ZEND_ASYNC_SCOPE_IS_CANCELLED(&scope->scope) || scope->scope.scope_object == NULL)) {
		return false;
	}

	// Check if all child scopes are completed
	for (uint32_t i = 0; i < scope->scope.scopes.length; i++) {
		if (false == scope_can_be_disposed(scope->scope.scopes.data[i], with_zombies, can_be_disposed)) {
			return false;
		}
	}

	return true;
}

/* Something still holds a scope of the tree. A TaskGroup or a finally iterator that ends may still report an
 * error to its scope, which cancels everything around it, finally handlers that wait to run included.
 * by_owner: a TaskGroup or another owner of a scope counts too. */
static bool scope_is_held(const async_scope_t *scope, const bool by_owner)
{
	if (scope->finally_iterators > 0) {
		return true;
	}

	if (by_owner && (ZEND_ASYNC_SCOPE_IS_OWNER_PINNED(&scope->scope) || scope->borrowers > 0)) {
		return true;
	}

	for (uint32_t i = 0; i < scope->scope.scopes.length; i++) {
		async_scope_t *child = (async_scope_t *) scope->scope.scopes.data[i];

		// A child that is about to be disposed has yet to start its finally handlers.
		if (child->finally_handlers != NULL && zend_hash_num_elements(child->finally_handlers) > 0 &&
			SCOPE_CAN_BE_DISPOSED(child)) {
			return true;
		}

		if (scope_is_held(child, by_owner)) {
			return true;
		}
	}

	return false;
}

/* A finally handler of the scope may be what keeps a TaskGroup alive, and it goes only when the scope is
 * closed. With the Scope object gone nobody else would end that, so the group is not waited for then. */
static bool scope_must_stay_open(const async_scope_t *scope)
{
	return scope_is_held(scope, scope->scope.scope_object != NULL);
}

/* Closes a scope that was cancelled again while its coroutines still ended, once all of it is over. */
static void scope_close_if_over(async_scope_t *scope)
{
	if (EXPECTED(false == scope->close_when_empty) || ZEND_ASYNC_SCOPE_IS_DISPOSING(&scope->scope) ||
		false == scope_is_empty(scope) || scope_must_stay_open(scope)) {
		return;
	}

	zend_object *prev_exception = NULL;
	zend_exception_save_fast(&EG(exception), &prev_exception);

	// Handlers that start fill the scope again: it is closed after them.
	if (false == async_scope_call_finally_handlers(scope)) {
		scope->close_when_empty = false;
		ZEND_ASYNC_SCOPE_SET_CLOSED(&scope->scope);
	}

	zend_exception_restore_fast(&EG(exception), &prev_exception);
}

/* A hold on the scope has ended: the scope and those above it may have waited for that. */
static void scope_close_those_over(async_scope_t *scope)
{
	for (; scope != NULL; scope = (async_scope_t *) scope->scope.parent_scope) {
		scope_close_if_over(scope);
	}
}

/**
 * Checks if scope is completed and notifies waiting callbacks.
 * If scope is completed, also recursively checks parent scopes
 * to handle cascade completion events up the hierarchy.
 */
static void scope_check_completion_and_notify(async_scope_t *scope, bool with_zombies)
{
	if (scope == NULL) {
		return;
	}

	// Check if current scope is completed
	if (scope->scope.can_be_disposed(&scope->scope, with_zombies, false)) {
		// A closed or cancelled scope counts as completed with coroutines still
		// running: those are what a disposeAfterTimeout() is for.
		if (scope_is_empty(scope)) {
			scope_stop_dispose_timer(scope);

			scope_close_if_over(scope);
		}

		// Notify waiting callbacks for this scope
		ZEND_ASYNC_CALLBACKS_NOTIFY(&scope->scope.event, NULL, NULL);

		// Recursively check parent scope
		if (scope->scope.parent_scope != NULL) {
			async_scope_t *parent_scope = (async_scope_t *) scope->scope.parent_scope;
			scope_check_completion_and_notify(parent_scope, with_zombies);
		}
	}
}

/* Whether the handler that runs in the current coroutine was told to end while it waited. */
static zend_always_inline bool is_handler_told_to_end(void)
{
	const async_coroutine_t *const coroutine = (async_coroutine_t *) ZEND_ASYNC_CURRENT_COROUTINE;

	if (UNEXPECTED(coroutine == NULL)) {
		return false;
	}

	return ZEND_COROUTINE_IS_FINISHED(&coroutine->coroutine) ? coroutine->end_cancelled
															 : async_coroutine_is_told_to_end(&coroutine->coroutine);
}

/* Calls an exception handler of a scope. Returns whether it has taken the exception; one that has thrown has not, and what
 * it threw stays in EG(exception). An exit() in it does take it: the token stays too and unwinds the coroutine, whose end
 * tells an exit() from the memory limit and a forced termination. So does a handler that ends by the cancellation it was
 * told to end with: as with finally() handlers, that is no failure of it. */
static bool call_exception_handler(const zend_fcall_info *handler, zend_fcall_info_cache *handler_cache, zval *parameters)
{
	zend_coroutine_t *const coroutine = ZEND_ASYNC_CURRENT_COROUTINE;
	const bool is_finished = coroutine != NULL && ZEND_COROUTINE_IS_FINISHED(coroutine);
	zval retval;

	/* A copy: the handler may wait, and another coroutine may call it meanwhile. */
	zend_fcall_info fci = *handler;
	fci.retval = &retval;
	fci.param_count = 3;
	fci.params = parameters;

	if (is_finished) {
		ZEND_COROUTINE_SET_IN_HANDLER(coroutine);
	}

	const zend_result result = zend_call_function(&fci, handler_cache);
	zval_ptr_dtor(&retval);

	if (is_finished) {
		ZEND_COROUTINE_CLR_IN_HANDLER(coroutine);
	}

	if (EXPECTED(EG(exception) == NULL)) {
		return result == SUCCESS;
	}

	if (zend_is_unwind_exit(EG(exception)) || zend_is_graceful_exit(EG(exception))) {
		return true;
	}

	if (is_handler_told_to_end() && async_find_only_cancellation(EG(exception)) != NULL) {
		zend_clear_exception();
		return true;
	}

	return false;
}

/* An object to give to a handler when the script has dropped the one of the scope. It is not tied to the scope. */
static async_scope_object_t *scope_object_stand_in(const async_scope_t *scope)
{
	async_scope_object_t *const scope_object = ZEND_OBJECT_ALLOC_EX(sizeof(async_scope_object_t), async_ce_scope);
	zend_object_std_init(&scope_object->std, async_ce_scope);
	object_properties_init(&scope_object->std, async_ce_scope);
	scope_object->is_cancelled = ZEND_ASYNC_SCOPE_IS_CANCELLED(&scope->scope);

	return scope_object;
}

/* Returns false when no handler of the scope has taken the exception. If one has thrown, EG(exception) is then what the last
 * of them threw, with what it was called for as the previous one. */
static zend_always_inline bool try_to_handle_exception(async_scope_t *current_scope,
													   async_scope_t *from_scope,
													   zend_object *exception,
													   async_coroutine_t *coroutine)
{
	// Fast return:
	if (current_scope->exception_fci == NULL && current_scope->child_exception_fci == NULL) {
		return false; // No exception handlers defined
	}

	if (UNEXPECTED(ZEND_ASYNC_SCOPE_IS_BAILOUT(&current_scope->scope))) {
		return false;
	}

	if (ZEND_ASYNC_IS_SCHEDULER_CONTEXT || coroutine == NULL) {

		// Handlers from userland PHP can’t be invoked from the microtask context,
		// only from within a coroutine.
		// So if we need to handle an exception,
		// we’ll have to create a special coroutine where the exception is thrown,
		// and only then handle it…
		if (ZEND_ASYNC_SPAWN_AND_THROW(exception, from_scope ? &from_scope->scope : &current_scope->scope, 1)) {
			return true;
		}

		if (UNEXPECTED(coroutine == NULL)) {
			return false;
		}
	}

	async_scope_object_t *scope_object = NULL;

	if (UNEXPECTED(current_scope->scope.scope_object == NULL)) {
		// The PHP Scope object might already be destroyed by the time the internal Scope still exists.
		// To normalize this situation, we’ll create a fake Scope object that will serve as a bridge.
		scope_object = scope_object_stand_in(current_scope);
		GC_ADDREF(&scope_object->std);
		scope_object->scope = current_scope;
	}

	// Prototype: function (Async\Scope $scope, Async\Coroutine $coroutine, Throwable $e)
	zval parameters[3];
	ZVAL_OBJ(&parameters[0], scope_object != NULL ? &scope_object->std : current_scope->scope.scope_object);
	ZVAL_OBJ(&parameters[1], &coroutine->std);
	ZVAL_OBJ(&parameters[2], exception);

	bool is_taken = false;
	zend_object *thrown = NULL;

	// If the exception came from another child Scope,
	// we first try to handle it using the child Scope exception handler.
	if (from_scope != NULL && current_scope->child_exception_fci != NULL &&
		current_scope->child_exception_fcc != NULL) {
		is_taken = call_exception_handler(
				current_scope->child_exception_fci, current_scope->child_exception_fcc, parameters);

		if (UNEXPECTED(false == is_taken && EG(exception) != NULL)) {
			thrown = zend_exception_merge(exception, true, false);
			ZVAL_OBJ(&parameters[2], thrown);
		}
	}

	// Second attempt is to handle the exception using the current Scope's exception handler.
	if (false == is_taken && current_scope->exception_fci != NULL && current_scope->exception_fcc != NULL) {
		is_taken = call_exception_handler(current_scope->exception_fci, current_scope->exception_fcc, parameters);
	}

	if (UNEXPECTED(thrown != NULL)) {
		if (is_taken) {
			OBJ_RELEASE(thrown);
		} else {
			EG(exception) = zend_exception_merge(thrown, true, true);
		}
	}

	if (UNEXPECTED(scope_object != NULL)) {
		scope_object->scope = NULL; // Clear reference to avoid double release
		scope_object->is_cancelled = ZEND_ASYNC_SCOPE_IS_CANCELLED(&current_scope->scope);
		if (GC_REFCOUNT(&scope_object->std) > 1) {
			GC_DELREF(&scope_object->std);
		}
		OBJ_RELEASE(&scope_object->std);
	}

	return is_taken;
}

static void async_scope_call_finally_handlers_dtor(finally_handlers_context_t *context)
{
	context->target = NULL;
	zval_ptr_dtor(&context->params[0]);
	ZVAL_UNDEF(&context->params[0]);
}

static bool async_scope_call_finally_handlers(async_scope_t *scope)
{
	if (scope->finally_handlers == NULL || zend_hash_num_elements(scope->finally_handlers) == 0) {
		return false;
	}

	HashTable *finally_handlers = scope->finally_handlers;
	scope->finally_handlers = NULL;

	// During bailout, don't call finally handlers — just destroy them
	if (UNEXPECTED(ZEND_ASYNC_SCOPE_IS_BAILOUT(&scope->scope))) {
		zend_array_destroy(finally_handlers);
		return false;
	}

	finally_handlers_context_t *finally_context = ecalloc(1, sizeof(finally_handlers_context_t));
	finally_context->target = scope;
	finally_context->scope = &scope->scope;
	finally_context->dtor = async_scope_call_finally_handlers_dtor;
	finally_context->params_count = 1;

	if (scope->scope.scope_object != NULL) {
		// The user may drop the object before the handlers run.
		ZVAL_OBJ_COPY(&finally_context->params[0], scope->scope.scope_object);
	} else {
		/* It has dropped it already, with the last reference or while the coroutines were ending. */
		ZVAL_OBJ(&finally_context->params[0], &scope_object_stand_in(scope)->std);
	}

	if (false == async_call_finally_handlers(finally_handlers, finally_context, 1)) {
		zval_ptr_dtor(&finally_context->params[0]);
		efree(finally_context);
		zend_array_destroy(finally_handlers);
		return false;
	} else {
		return true;
	}
}
