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
#include <Zend/zend_async_API.h>

#if defined(__linux__)
# include <time.h>   /* clock_gettime(CLOCK_MONOTONIC_COARSE) for cheap main-loop reactor throttle */
#endif

#ifdef PHP_WIN32
# include "win32/time.h" /* usleep() */
#else
# include <unistd.h>
#endif

#include "class_load.h"
#include "coroutine.h"
#include "internal/zval_circular_buffer.h"
#include "libuv_reactor.h"
#include "once.h"
#include "scheduler.h"
#include "php_async.h"
#include "exceptions.h"
#include "scope.h"
#include "channel.h"
#include "zend_call_marks.h"
#include "zend_common.h"
#include "zend_hrtime.h"
#include "zend_observer.h"
#include "main/php_output.h"
#include "ext/standard/basic_functions.h"

///////////////////////////////////////////////////////////
/// STATIC DECLARATIONS AND CONSTANTS
///////////////////////////////////////////////////////////

#define FIBER_DEBUG_LOG_ON false
#define FIBER_DEBUG_SWITCH false
#if FIBER_DEBUG_LOG_ON
#define FIBER_DEBUG(...) fprintf(stdout, __VA_ARGS__)
#else
#define FIBER_DEBUG(...) ((void) 0)
#endif

static zend_function root_function = { ZEND_INTERNAL_FUNCTION };

bool async_is_root_frame(const zend_execute_data *execute_data)
{
	return execute_data != NULL && execute_data->func == &root_function;
}

typedef enum
{
	COROUTINE_NOT_EXISTS,
	COROUTINE_SWITCHED,
	COROUTINE_FINISHED,
	COROUTINE_BAILOUT,
	SHOULD_BE_EXIT
} switch_status;

static ZEND_STACK_ALIGNED void fiber_entry(zend_fiber_transfer *transfer);
static void fiber_context_cleanup(zend_fiber_context *context);

/* Used in the loop of fiber_entry(): the scheduler goes on while coroutines are left, which may still
 * wait in their finally blocks; any other fiber leaves to it. */
#define TRY_HANDLE_EXCEPTION() \
	if (UNEXPECTED(EG(exception) != NULL)) { \
		if (ZEND_ASYNC_GRACEFUL_SHUTDOWN) { \
			if (finally_shutdown() && is_scheduler) { \
				continue; \
			} \
			break; \
		} \
		start_graceful_shutdown(); \
	}

#define TRY_HANDLE_SUSPEND_EXCEPTION() \
	if (UNEXPECTED(EG(exception) != NULL)) { \
		if (ZEND_ASYNC_GRACEFUL_SHUTDOWN) { \
			finally_shutdown(); \
			switch_to_scheduler(transfer); \
			zend_exception_restore_fast(exception_ptr, prev_exception_ptr); \
			return; \
		} \
		start_graceful_shutdown(); \
	}

#define TRY_HANDLE_SUSPEND_EXCEPTION_BOOL() \
	if (UNEXPECTED(EG(exception) != NULL)) { \
		if (ZEND_ASYNC_GRACEFUL_SHUTDOWN) { \
			finally_shutdown(); \
			if (UNEXPECTED(switch_to_scheduler(transfer))) { \
				return true; \
			} \
			zend_exception_restore_fast(exception_ptr, prev_exception_ptr); \
			return false; \
		} \
		start_graceful_shutdown(); \
	}

///////////////////////////////////////////////////////////
/// MODULE INIT/SHUTDOWN
///////////////////////////////////////////////////////////

static zend_always_inline void process_resumed_coroutines(void);
static void shutdown_timer_start(void);
static zend_object *new_shutdown_cancellation(zend_string *filename, zend_long lineno);

/* The end of the script, for one coroutine: protection from cancellation does not apply any more. In a finished one an
 * exception handler of its scope may still wait, or an output callback: it gets the cancellation there. ZEND_ASYNC_CANCEL()
 * leaves it alone, since the work of the coroutine is over, and the failure being handled cancels the scope too. Takes the
 * reference. */
static void tell_to_end(zend_coroutine_t *coroutine, zend_object *cancellation)
{
	ZEND_COROUTINE_CLR_PROTECTED(coroutine);

	if (EXPECTED(false == ZEND_COROUTINE_IS_FINISHED(coroutine))) {
		ZEND_ASYNC_CANCEL(coroutine, cancellation, true);
	} else if (async_coroutine_is_end_waiting(coroutine)) {
		((async_coroutine_t *) coroutine)->end_cancelled = true;
		ZEND_ASYNC_WAKER_APPLY_CANCELLATION(coroutine->waker, cancellation, true);
		async_scheduler_coroutine_enqueue(coroutine);
	} else {
		OBJ_RELEASE(cancellation);
	}
}

static void async_reactor_tick(void)
{
	ZEND_ASYNC_SCHEDULER_CONTEXT = true;
	ZEND_ASYNC_REACTOR_EXECUTE(true);
	ZEND_ASYNC_SCHEDULER_CONTEXT = false;

	if (circular_buffer_is_not_empty(&ASYNC_G(resumed_coroutines))) {
		process_resumed_coroutines();
	}
}

/* ---- run a foreign call (JNI/FFI) on the main coroutine's OS-thread stack ----
 * The main coroutine runs on the OS thread stack; spawned coroutines run on
 * their own fiber stacks. A runtime that validates the stack pointer against the
 * OS thread's recorded bounds — ART for JNI, some FFI — rejects calls made from
 * a fiber stack (ART throws StackOverflowError at the JNI->Java boundary before
 * any frame runs). We switch ONLY the stack pointer to the suspended main
 * coroutine's stack, run fn(arg) there as an ordinary C call (the ABI preserves
 * callee-saved registers — this is NOT a full context switch), then switch back.
 * Same idea as Go's cgo asmcgocall -> g0 system stack. */
#if defined(ZEND_FIBER_UCONTEXT)
/* The handle of a fiber context is no stack pointer: the call is made on the stack that runs. */
#elif defined(__aarch64__)
# define ASYNC_HAVE_STACK_SWITCH 1
__attribute__((naked)) static void async_asm_stack_call(void *newsp, void (*fn)(void *), void *arg)
{
	__asm__ volatile(
		"mov  x9, sp\n\t"               /* x9 = caller sp */
		"bic  x0, x0, #15\n\t"          /* 16-byte align newsp */
		"mov  sp, x0\n\t"               /* switch stack */
		"stp  x30, x9, [sp, #-16]!\n\t" /* save lr + caller sp on the new stack */
		"mov  x9, x1\n\t"               /* x9 = fn */
		"mov  x0, x2\n\t"               /* x0 = arg */
		"blr  x9\n\t"                   /* fn(arg) */
		"ldp  x30, x9, [sp], #16\n\t"   /* restore lr + caller sp */
		"mov  sp, x9\n\t"               /* switch back */
		"ret\n\t"
	);
}
#elif defined(__x86_64__)
# define ASYNC_HAVE_STACK_SWITCH 1
__attribute__((naked)) static void async_asm_stack_call(void *newsp, void (*fn)(void *), void *arg)
{
	/* SysV: rdi=newsp rsi=fn rdx=arg. The return address sits on the caller's
	 * stack, so we only need to preserve/restore rsp across the call. */
	__asm__ volatile(
		"movq %rsp, %rax\n\t"      /* rax = caller sp */
		"andq $-16, %rdi\n\t"      /* align newsp */
		"movq %rdi, %rsp\n\t"      /* switch stack */
		"pushq %rax\n\t"           /* [sp+8] = caller sp */
		"pushq %rax\n\t"           /* [sp]   = alignment pad (keep rsp%%16==0) */
		"movq %rsi, %r10\n\t"      /* r10 = fn */
		"movq %rdx, %rdi\n\t"      /* rdi = arg */
		"call *%r10\n\t"           /* fn(arg) */
		"movq 8(%rsp), %rsp\n\t"   /* restore caller sp (skip the pad) */
		"ret\n\t"
	);
}
#endif

void async_call_on_main_stack(void (*fn)(void *), void *arg)
{
#if defined(ASYNC_HAVE_STACK_SWITCH)
	/* While another fiber runs, the handle of the main one points at the registers that boost.context has saved near
	 * its SP on the OS stack: everything below is free. That holds for a coroutine that outlives the main one, too. */
	const zend_fiber_context *const main_context = EG(main_fiber_context);

	if (EG(current_fiber_context) != main_context && main_context->handle != NULL) {
		/* Redzone so we never overwrite those saved registers */
		async_asm_stack_call((char *) main_context->handle - 256, fn, arg);
		return;
	}
#endif

	/* Already on the OS thread stack, or no way to get there */
	fn(arg);
}

void async_scheduler_startup(void)
{
	zend_async_reactor_tick_fn = async_reactor_tick;
	zend_async_call_on_main_stack_fn = async_call_on_main_stack;
}

void async_scheduler_shutdown(void)
{
}

///////////////////////////////////////////////////////////
/// FIBER CONTEXT MANAGEMENT
///////////////////////////////////////////////////////////

static void fiber_context_cleanup(zend_fiber_context *context)
{
	async_fiber_context_t *fiber_context = (async_fiber_context_t *) context;

	// There's no need to destroy execute_data
	// because it's also located in the fiber's stack.
	efree(fiber_context);
}

async_fiber_context_t *async_fiber_context_create(void)
{
	async_fiber_context_t *context = ecalloc(1, sizeof(async_fiber_context_t));

	if (zend_fiber_init_context(&context->context, async_ce_coroutine, fiber_entry, EG(fiber_stack_size)) == FAILURE) {
		efree(context);
		return NULL;
	}

	context->zend_context = &context->context;
	context->stack_size = EG(fiber_stack_size);
	context->flags = ZEND_FIBER_STATUS_INIT;
	context->context.cleanup = fiber_context_cleanup;

	return context;
}

/* A free fiber of the pool, or a new one. A script may have changed fiber.stack_size since the pool got its fibers. */
static async_fiber_context_t *fiber_context_acquire(void)
{
	async_fiber_context_t *pooled = NULL;

	circular_buffer_pop_ptr(&ASYNC_G(fiber_context_pool), (void **) &pooled);

	if (EXPECTED(pooled != NULL && pooled->stack_size == EG(fiber_stack_size))) {
		return pooled;
	}

	async_fiber_context_t *fiber_context = async_fiber_context_create();

	if (UNEXPECTED(pooled != NULL)) {
		if (UNEXPECTED(fiber_context == NULL)) {
			/* No such stack can be made. */
			zend_clear_exception();
			return pooled;
		}

		/* It waits in fiber_entry() and holds nothing but its stack. */
		zend_fiber_destroy_context(&pooled->context);
	}

	return fiber_context;
}

static zend_always_inline void fiber_pool_init(void)
{
	circular_buffer_ctor(&ASYNC_G(fiber_context_pool), ASYNC_FIBER_POOL_SIZE, sizeof(async_fiber_context_t *), NULL);
}

static void fiber_pool_cleanup(void)
{
	async_fiber_context_t *fiber_context = NULL;

	zend_coroutine_t *coroutine = ZEND_ASYNC_CURRENT_COROUTINE;
	ZEND_ASYNC_CURRENT_COROUTINE = NULL;

	while (circular_buffer_pop_ptr(&ASYNC_G(fiber_context_pool), (void **) &fiber_context) == SUCCESS) {
		if (fiber_context != NULL) {
			zend_fiber_transfer transfer = { .context = &fiber_context->context, .flags = 0 };

			// If the current coroutine is NULL, this state explicitly tells the fiber to stop execution.
			// We set this value each time, since the switch_to_scheduler function may change it.
			ZEND_ASYNC_CURRENT_COROUTINE = NULL;
			zend_fiber_switch_context(&transfer);

			// Transfer the exception to the current coroutine.
			if (UNEXPECTED(transfer.flags & ZEND_FIBER_TRANSFER_FLAG_ERROR)) {
				async_rethrow_exception(Z_OBJ(transfer.value));
				ZVAL_NULL(&transfer.value);
			}
		}
	}

	ZEND_ASYNC_CURRENT_COROUTINE = coroutine;

	circular_buffer_dtor(&ASYNC_G(fiber_context_pool));
}

///////////////////////////////////////////////////////////
/// MICROTASK EXECUTION
///////////////////////////////////////////////////////////

zend_always_inline static void execute_microtasks(void)
{
	circular_buffer_t *buffer = &ASYNC_G(microtasks);
	zend_async_microtask_t *task = NULL;

	while (circular_buffer_is_not_empty(buffer)) {

		circular_buffer_pop(buffer, &task);

		if (EXPECTED(false == task->is_cancelled)) {
			task->handler(task);
		}

		if (task->ref_count > 0) {
			task->ref_count--;
		}

		if (task->ref_count <= 0) {
			task->dtor(task);
		}

		if (UNEXPECTED(EG(exception) != NULL)) {
			return;
		}
	}
}

///////////////////////////////////////////////////////////
/// FIBER CONTEXT SWITCHING UTILITIES
///////////////////////////////////////////////////////////

static zend_always_inline void fiber_context_update_before_suspend(void)
{
	async_coroutine_t *coroutine = (async_coroutine_t *) ZEND_ASYNC_CURRENT_COROUTINE;

	if (coroutine != NULL && coroutine->fiber_context != NULL) {
		coroutine->fiber_context->execute_data = EG(current_execute_data);
	}
}

/**
 * Transfers the current exception (EG(exception)) to the transfer object.
 *
 * @param transfer Transfer object that will hold the transfer information.
 */
static zend_always_inline void transfer_current_exception(zend_fiber_transfer *transfer)
{
	if (EXPECTED(EG(exception) == NULL)) {
		transfer->flags &= ~ZEND_FIBER_TRANSFER_FLAG_ERROR;
		return;
	}

	zend_object *exception = EG(exception);
	GC_ADDREF(exception);
	zend_clear_exception();

	transfer->flags |= ZEND_FIBER_TRANSFER_FLAG_ERROR;
	ZVAL_OBJ(&transfer->value, exception);
}

/**
 * Switches control from the current fiber to the coroutine's fiber.
 * The coroutine's fiber must be defined!
 *
 * @param coroutine The coroutine to switch to.
 * @param flags Flags for transferring control
 */
static zend_always_inline bool fiber_switch_context_ex(async_coroutine_t *coroutine, uint8_t flags)
{
	async_fiber_context_t *fiber_context = coroutine->fiber_context;

	ZEND_ASSERT(fiber_context != NULL && "Fiber context is NULL in fiber_switch_context");

	zend_fiber_transfer transfer = { .context = fiber_context->zend_context, .flags = flags };

#if FIBER_DEBUG_SWITCH
	zend_fiber_context *from = EG(current_fiber_context);
	zend_fiber_context *to = fiber_context->zend_context;

	if (ZEND_ASYNC_SCHEDULER == &coroutine->coroutine) {
		FIBER_DEBUG("Switch fiber: %p => %p for scheduler: %p\n", from, to, coroutine);
	} else {
		FIBER_DEBUG("Switch fiber: %p => %p for coroutine: %p\n", from, to, coroutine);
	}
#endif

	zend_fiber_switch_context(&transfer);

	// If we initiated the switch with bailout, don't forward it back
	if (UNEXPECTED(flags & ZEND_FIBER_TRANSFER_FLAG_BAILOUT)) {
		return false;
	}

	/* Signal bailout to the caller so it can do zend_bailout() after restoring the correct context. */
	if (UNEXPECTED(transfer.flags & ZEND_FIBER_TRANSFER_FLAG_BAILOUT)) {
		return true;
	}

	// Transfer the exception to the current coroutine.
	if (UNEXPECTED(transfer.flags & ZEND_FIBER_TRANSFER_FLAG_ERROR)) {
		async_rethrow_exception(Z_OBJ(transfer.value));
		ZVAL_NULL(&transfer.value);
	}

	return false;
}

static zend_always_inline bool fiber_switch_context(async_coroutine_t *coroutine)
{
	return fiber_switch_context_ex(coroutine, 0);
}

/**
 * Switches to the scheduler coroutine.
 *
 * This method is used to transfer control to the special internal Scheduler coroutine.
 * The transfer parameter can be NULL for temporary suspension.
 * However, if the current coroutine is losing control PERMANENTLY, you must provide transfer.
 *
 * If the transfer object is provided, it will define the transfer for the scheduler.
 * If no transfer is provided, it will switch to the scheduler context without defining a transfer.
 *
 * @param transfer The transfer object to define for the scheduler, or NULL if not needed.
 */
static zend_always_inline bool switch_to_scheduler(zend_fiber_transfer *transfer)
{
	async_coroutine_t *async_coroutine = (async_coroutine_t *) ZEND_ASYNC_SCHEDULER;

	ZEND_ASSERT(async_coroutine != NULL && "Scheduler coroutine is not initialized");

	if (transfer != NULL) {
		// In case the control is transferred to the Scheduler,
		// the bailout flag must be cleared so that the Scheduler continues to operate normally.
		// In other words, critical exceptions should not cause the Scheduler to terminate fatally.
		// Don't clear bailout flag — let it propagate to the scheduler fiber
		// so it can perform cleanup via bailout_all_coroutines().
		transfer->context = &async_coroutine->fiber_context->context;
		transfer_current_exception(transfer);
		ZEND_ASYNC_CURRENT_COROUTINE = &async_coroutine->coroutine;
		return false;
	} else {
		fiber_context_update_before_suspend();
		ZEND_ASYNC_CURRENT_COROUTINE = &async_coroutine->coroutine;
		return fiber_switch_context(async_coroutine);
	}
}

static zend_always_inline bool switch_to_scheduler_with_bailout(void)
{
	async_coroutine_t *async_coroutine = (async_coroutine_t *) ZEND_ASYNC_SCHEDULER;
	ZEND_ASSERT(async_coroutine != NULL && "Scheduler coroutine is not initialized");

	fiber_context_update_before_suspend();
	ZEND_ASYNC_CURRENT_COROUTINE = &async_coroutine->coroutine;
	return fiber_switch_context_ex(async_coroutine, ZEND_FIBER_FLAG_BAILOUT);
}

static zend_always_inline void return_to_main(zend_fiber_transfer *transfer)
{
	transfer->context = ASYNC_G(main_transfer)->context;
	transfer_current_exception(transfer);
}

///////////////////////////////////////////////////////////
/// COROUTINE QUEUE MANAGEMENT
///////////////////////////////////////////////////////////

static zend_always_inline void process_resumed_coroutines(void)
{
	circular_buffer_t *resumed_queue = &ASYNC_G(resumed_coroutines);
	zend_coroutine_t *coroutine = NULL;

	while (circular_buffer_pop_ptr(resumed_queue, (void **) &coroutine) == SUCCESS) {
		if (EXPECTED(coroutine != NULL && coroutine->waker != NULL)) {
			ZEND_ASYNC_WAKER_CLEAN_EVENTS(coroutine->waker);
		}
	}
}

bool async_scheduler_notify_begin(void)
{
	const bool was_in_scheduler_context = ZEND_ASYNC_SCHEDULER_CONTEXT;
	ZEND_ASYNC_SCHEDULER_CONTEXT = true;

	return was_in_scheduler_context;
}

void async_scheduler_notify_end(const bool was_in_scheduler_context)
{
	ZEND_ASYNC_SCHEDULER_CONTEXT = was_in_scheduler_context;

	/* Before one of them runs. The scheduler does this itself after its own notifications. */
	if (false == was_in_scheduler_context) {
		process_resumed_coroutines();
	}
}

static zend_always_inline async_coroutine_t *next_coroutine(void)
{
	async_coroutine_t *coroutine;

#ifdef ZEND_ASYNC_FUZZ
	{
		circular_buffer_t *q = &ASYNC_G(coroutine_queue);
		size_t q_count = circular_buffer_count(q);
		if (q_count > 1) {
			uint32_t j = async_fuzz_scheduler_pick(&ASYNC_G(fuzz), (uint32_t) q_count);
			if (j != 0) {
				circular_buffer_swap_ptr_at(q, 0, j);
			}
		}
	}
#endif

	if (UNEXPECTED(circular_buffer_pop_ptr(&ASYNC_G(coroutine_queue), (void **) &coroutine) == FAILURE)) {
		ZEND_ASSERT("Failed to pop the coroutine from the pending queue.");
		return NULL;
	}

	return coroutine;
}

static zend_always_inline bool return_fiber_to_pool(async_fiber_context_t *fiber_context)
{
	circular_buffer_t *pool = &ASYNC_G(fiber_context_pool);

	if (pool->capacity == 0) {
		return false;
	}

	const size_t pool_count = circular_buffer_count(pool);
	const size_t queue_count = circular_buffer_count(&ASYNC_G(coroutine_queue));

	/* Always keep minimum pool */
	if (pool_count < ASYNC_FIBER_POOL_SIZE) {
		return circular_buffer_push_ptr_with_resize(pool, fiber_context) == SUCCESS;
	}

	/* Grow: queue demands more fibers than pool has */
	if (pool_count < queue_count) {
		return circular_buffer_push_ptr_with_resize(pool, fiber_context) == SUCCESS;
	}

	/* Pool already covers the queue — destroy excess fiber */
	return false;
}

static zend_always_inline bool is_scheduler_fiber(void)
{
	const async_coroutine_t *scheduler = (async_coroutine_t *) ZEND_ASYNC_SCHEDULER;

	return EG(current_fiber_context) == &scheduler->fiber_context->context;
}

/* No fiber can be made for a coroutine: it fails with the exception instead of running, and the others go on. Its end,
 * which may run destructors and callbacks, is on the stack of the scheduler, where nothing can wait. The work of the
 * engine runs there, see ZEND_COROUTINE_F_ANY_STACK. */
static switch_status execute_without_fiber(async_coroutine_t *async_coroutine)
{
	zend_coroutine_t *const coroutine = &async_coroutine->coroutine;
	zend_async_waker_t *const waker = coroutine->waker;

	/* Another fiber leaves it to the scheduler, which tries again. */
	if (false == is_scheduler_fiber()) {
		zend_clear_exception();
		circular_buffer_push_ptr_with_resize(&ASYNC_G(coroutine_queue), coroutine);
		return COROUTINE_NOT_EXISTS;
	}

	/* One that is cancelled ends already. */
	if (waker->status != ZEND_ASYNC_WAKER_IGNORED && false == ZEND_COROUTINE_IS_ANY_STACK(coroutine)) {
		waker->status = ZEND_ASYNC_WAKER_IGNORED;
		waker->error = EG(exception);
		GC_ADDREF(waker->error);

		if (coroutine->filename != NULL) {
			zend_update_property_str(zend_ce_exception, waker->error, ZEND_STRL("file"), coroutine->filename);
			zend_update_property_long(zend_ce_exception, waker->error, ZEND_STRL("line"), coroutine->lineno);
		}
	}

	zend_clear_exception();
	ZEND_ASYNC_CURRENT_COROUTINE = coroutine;

	volatile switch_status status = COROUTINE_FINISHED;

	zend_try
	{
		async_coroutine_execute(async_coroutine);
	}
	zend_catch
	{
		status = COROUTINE_BAILOUT;
	}
	zend_end_try();

	ZEND_ASYNC_CURRENT_COROUTINE = ZEND_ASYNC_SCHEDULER;

	return status;
}

/**
 * Executes the next coroutine in the queue.
 *
 * The function is used when one Fiber switches to another.
 * The execute_next_coroutine_from_fiber function is used
 * when a Fiber is ready to execute another coroutine within itself.
 *
 * @return switch_status - status of the coroutine switching.
 */
static zend_always_inline switch_status execute_next_coroutine(void)
{
	async_coroutine_t *async_coroutine = next_coroutine();

	if (UNEXPECTED(async_coroutine == NULL)) {
		return COROUTINE_NOT_EXISTS;
	}

	zend_coroutine_t *coroutine = &async_coroutine->coroutine;

	// If the current coroutine is the same as the one we are trying to execute,
	if (UNEXPECTED(coroutine == ZEND_ASYNC_CURRENT_COROUTINE)) {
		return COROUTINE_SWITCHED;
	}

	/* A coroutine cancelled before it started takes a fiber like any other: its callbacks and the
	 * destructors of its arguments may suspend, throw or end in a fatal error. */
	if (async_coroutine->fiber_context != NULL) {
		fiber_context_update_before_suspend();
		ZEND_ASYNC_CURRENT_COROUTINE = coroutine;

		if (UNEXPECTED(fiber_switch_context(async_coroutine))) {
			return COROUTINE_BAILOUT;
		}

		return COROUTINE_SWITCHED;
	} else {

		// The coroutine doesn't have its own Fiber,
		// so we first need to allocate a Fiber context for it and then start it.
		async_coroutine->fiber_context = fiber_context_acquire();

		if (UNEXPECTED(async_coroutine->fiber_context == NULL)) {
			return execute_without_fiber(async_coroutine);
		}

		fiber_context_update_before_suspend();
		ZEND_ASYNC_CURRENT_COROUTINE = coroutine;

		if (UNEXPECTED(fiber_switch_context(async_coroutine))) {
			return COROUTINE_BAILOUT;
		}

		return COROUTINE_SWITCHED;
	}
}

/**
 * Executes the next coroutine in the queue.
 *
 * This function is used in two different cases:
 * Inside a Fiber that is free to run a coroutine, in which case transfer != NULL.
 * During a suspend operation, when the Fiber is occupied by the current
 * coroutine but needs to switch to another Fiber with a new one.
 *
 * @param transfer A transfer object that is not NULL if the current Fiber has no owning coroutine.
 * @param fiber_context The current Fiber context if available.
 * @return switch_status - status of the coroutine switching.
 */

#define AVAILABLE_FOR_COROUTINE (transfer != NULL)

static zend_always_inline switch_status execute_next_coroutine_from_fiber(zend_fiber_transfer *transfer,
																		  async_fiber_context_t *fiber_context)
{
	async_coroutine_t *async_coroutine = next_coroutine();

	if (UNEXPECTED(async_coroutine == NULL)) {
		return COROUTINE_NOT_EXISTS;
	}

	zend_coroutine_t *coroutine = &async_coroutine->coroutine;

next_coroutine:

	if (AVAILABLE_FOR_COROUTINE && async_coroutine->fiber_context == NULL
		&& UNEXPECTED(fiber_context->stack_size != EG(fiber_stack_size))) {
		async_coroutine->fiber_context = fiber_context_acquire();

		if (UNEXPECTED(async_coroutine->fiber_context == NULL)) {
			zend_clear_exception();
		}
	}

	if (AVAILABLE_FOR_COROUTINE && async_coroutine->fiber_context == fiber_context) {

		// Case: The current coroutine is assigned to this fiber.
		// Just execute it without switching.
		FIBER_DEBUG("Execute coroutine %p in Fiber %p\n", coroutine, EG(current_fiber_context));
		async_coroutine_execute(async_coroutine);
		return COROUTINE_FINISHED;

	} else if (AVAILABLE_FOR_COROUTINE && async_coroutine->fiber_context != NULL) {

		// Case: the current fiber has no coroutine to execute,
		// but the next coroutine in the queue is already in use.
		if (return_fiber_to_pool(fiber_context)) {
			fiber_context_update_before_suspend();
			ZEND_ASYNC_CURRENT_COROUTINE = coroutine;

			if (UNEXPECTED(fiber_switch_context(async_coroutine))) {
				return COROUTINE_BAILOUT;
			}

			// When control returns to us, we try to execute the coroutine that is currently active.
			coroutine = ZEND_ASYNC_CURRENT_COROUTINE;

			if (UNEXPECTED(coroutine == NULL)) {
				// There are no more coroutines to execute; we need to exit.
				return SHOULD_BE_EXIT;
			}

			async_coroutine = (async_coroutine_t *) coroutine;
			goto next_coroutine;
		} else {
			// The pool is already full, so the Fiber should be destroyed after the switch occurs.
			ZEND_ASYNC_CURRENT_COROUTINE = coroutine;
			transfer->context = async_coroutine->fiber_context->zend_context;
			transfer_current_exception(transfer);
			return SHOULD_BE_EXIT;
		}

	} else if (async_coroutine->fiber_context != NULL) {
		fiber_context_update_before_suspend();
		ZEND_ASYNC_CURRENT_COROUTINE = coroutine;

		if (UNEXPECTED(fiber_switch_context(async_coroutine))) {
			return COROUTINE_BAILOUT;
		}

		return COROUTINE_SWITCHED;
	} else if (AVAILABLE_FOR_COROUTINE && async_coroutine->fiber_context == NULL) {
		async_coroutine->fiber_context = fiber_context;
		ZEND_ASYNC_CURRENT_COROUTINE = coroutine;
		FIBER_DEBUG("Execute coroutine %p in Fiber %p\n", coroutine, EG(current_fiber_context));
		async_coroutine_execute(async_coroutine);
		return COROUTINE_FINISHED;
	} else {

		// (AVAILABLE_FOR_COROUTINE == false)
		// The coroutine doesn't have its own Fiber,
		// so we first need to allocate a Fiber context for it and then start it.
		async_coroutine->fiber_context = fiber_context_acquire();

		if (UNEXPECTED(async_coroutine->fiber_context == NULL)) {
			return execute_without_fiber(async_coroutine);
		}

		fiber_context_update_before_suspend();
		ZEND_ASYNC_CURRENT_COROUTINE = coroutine;

		if (UNEXPECTED(fiber_switch_context(async_coroutine))) {
			return COROUTINE_BAILOUT;
		}

		return COROUTINE_SWITCHED;
	}
}

/* Only the scheduler empties the queue; whoever else gets here hands over to it next.
 * Returns false when a bailout has ended all coroutines. */
zend_always_inline static bool execute_queued_coroutines(void)
{
	zend_object *saved_exception = NULL;
	bool completed = true;

	if (false == is_scheduler_fiber()) {
		return true;
	}

	while (false == circular_buffer_is_empty(&ASYNC_G(coroutine_queue))) {
		if (UNEXPECTED(execute_next_coroutine() == COROUTINE_BAILOUT)) {
			bailout_all_coroutines();
			completed = false;
			break;
		}

		if (UNEXPECTED(EG(exception))) {
			if (saved_exception) {
				zend_exception_set_previous(EG(exception), saved_exception);
			}
			saved_exception = EG(exception);
			EG(exception) = NULL;
		}
	}

	if (UNEXPECTED(saved_exception)) {
		if (EG(exception)) {
			zend_exception_set_previous(EG(exception), saved_exception);
		} else {
			EG(exception) = saved_exception;
		}
	}

	return completed;
}

///////////////////////////////////////////////////////////
/// DEADLOCK RESOLUTION AND ERROR HANDLING
///////////////////////////////////////////////////////////

static void dump_deadlock_info(const zend_long real_coroutines)
{
	if (!ASYNC_G(debug_deadlock)) {
		return;
	}

	php_printf("\n=== DEADLOCK REPORT START ===\n"
			   "Coroutines waiting: " ZEND_LONG_FMT ", active_events: %u\n\n",
			   real_coroutines,
			   ZEND_ASYNC_G(active_event_count));

	zval *value;
	ZEND_HASH_FOREACH_VAL(&ASYNC_G(coroutines), value)
	{
		const async_coroutine_t *coroutine = (async_coroutine_t *) Z_PTR_P(value);
		const zend_async_event_t *event = &coroutine->coroutine.event;

		if (coroutine->background) {
			continue;
		}

		/* Print coroutine info */
		if (event->info != NULL) {
			zend_string *info = event->info((zend_async_event_t *) event);
			php_printf("%s\n", ZSTR_VAL(info));
			zend_string_release(info);
		} else {
			php_printf("Coroutine %d\n", coroutine->std.handle);
		}

		/* Print events the coroutine is waiting for */
		const zend_async_waker_t *waker = coroutine->coroutine.waker;

		if (waker == NULL || waker->events.nNumOfElements == 0) {
			php_printf("  waiting for: <nothing>\n\n");
			continue;
		}

		php_printf("  waiting for:\n");

		zend_async_waker_trigger_t *trigger;
		ZEND_HASH_FOREACH_PTR(&waker->events, trigger)
		{
			if (trigger->event != NULL && trigger->event->info != NULL) {
				zend_string *event_info = trigger->event->info(trigger->event);
				php_printf("    - %s\n", ZSTR_VAL(event_info));
				zend_string_release(event_info);
			} else {
				php_printf("    - <unknown event>\n");
			}
		}
		ZEND_HASH_FOREACH_END();

		php_printf("\n");
	}
	ZEND_HASH_FOREACH_END();

	php_printf("=== DEADLOCK REPORT END   ===\n\n");
}

/* Coroutines the scheduler waits for: background ones are left out. */
static zend_always_inline uint32_t live_coroutines(void)
{
	return zend_hash_num_elements(&ASYNC_G(coroutines)) - ASYNC_G(background_coroutines);
}

/* Only background coroutines are left and nothing can wake one: no microtask, and the reactor is not
 * alive, i.e. no event is counted or libuv holds no handle or request at all. The event count alone
 * is not enough: with libuv holding nothing, a counted event can never fire, and waiting on it spins
 * the loop. Nor is libuv alone: a hidden timer keeps firing while a handle the reactor does
 * not count keeps libuv alive. */
static zend_always_inline bool only_background_coroutines_left(void)
{
	return ASYNC_G(background_coroutines) > 0 && live_coroutines() == 0
		   && circular_buffer_is_empty(&ASYNC_G(microtasks)) && false == ZEND_ASYNC_REACTOR_LOOP_ALIVE();
}

/* Ends every background coroutine: they are work no other coroutine waits for, so once only they
 * are left the script is over. A coroutine not cancelled yet gets the graceful exit, which no catch
 * block takes; protection is cleared, since a protected coroutine only defers a cancellation. One
 * cancelled already that is idle again (its code caught an earlier cancellation and went back to
 * waiting) is terminated, when `idle` says nothing else is queued to run. Returns true if an
 * exception is left. */
static bool end_background_coroutines(const bool idle)
{
	zval *value;
	bool has_exception = false;
	zend_object *exit_token = NULL;

	ZEND_ASYNC_SCHEDULER_CONTEXT = true;
	ZEND_HASH_FOREACH_VAL(&ASYNC_G(coroutines), value)
	{
		async_coroutine_t *coroutine = (async_coroutine_t *) Z_PTR_P(value);

		if (false == coroutine->background || ZEND_COROUTINE_IS_FINISHED(&coroutine->coroutine)) {
			continue;
		}

		if (false == ZEND_COROUTINE_IS_CANCELLED(&coroutine->coroutine)) {
			ZEND_COROUTINE_CLR_PROTECTED(&coroutine->coroutine);
			ZEND_ASYNC_CANCEL(&coroutine->coroutine, zend_create_graceful_exit(), true);
		} else if (idle) {
			if (exit_token == NULL) {
				exit_token = zend_create_unwind_exit();
			}

			async_coroutine_terminate(&coroutine->coroutine, exit_token);
		}

		if (UNEXPECTED(EG(exception) != NULL)) {
			has_exception = true;
			break;
		}
	}
	ZEND_HASH_FOREACH_END();

	if (exit_token != NULL) {
		OBJ_RELEASE(exit_token);
	}

	process_resumed_coroutines();
	ZEND_ASYNC_SCHEDULER_CONTEXT = false;
	return has_exception;
}

/* Suspended by Fiber::suspend(): only its owner can resume it. The YIELD flag alone is not enough: it
 * outlives a cancellation, after which the fiber runs its finally blocks on its own. */
static zend_always_inline bool is_idle_fiber(const async_coroutine_t *coroutine)
{
	return ZEND_COROUTINE_IS_FIBER(&coroutine->coroutine) && ZEND_COROUTINE_IS_YIELD(&coroutine->coroutine)
		   && coroutine->coroutine.extended_data != NULL && false == coroutine->cancellation_thrown;
}

/* A coroutine that outlives its closed scope. */
static zend_always_inline bool is_orphan(const async_coroutine_t *coroutine)
{
	return ZEND_COROUTINE_IS_ZOMBIE(&coroutine->coroutine) && coroutine->scope_closed;
}

/* Only zombies of closed scopes are left, and at least one was not told to end yet: no active coroutine keeps the
 * application running, so it must not wait for what the zombies wait for. Background coroutines and
 * idle fibers do not count: neither can go on without somebody else. */
static bool only_zombies_left(void)
{
	if (EXPECTED(zend_hash_num_elements(&ASYNC_G(coroutines)) <= ZEND_ASYNC_ACTIVE_COROUTINE_COUNT)
		|| ZEND_ASYNC_GRACEFUL_SHUTDOWN) {
		return false;
	}

	bool has_uncancelled = false;
	const async_coroutine_t *coroutine;

	ZEND_HASH_FOREACH_PTR(&ASYNC_G(coroutines), coroutine)
	{
		if (is_idle_fiber(coroutine)) {
			continue;
		}

		if (is_orphan(coroutine)) {
			has_uncancelled = has_uncancelled || false == coroutine->orphan_cancelled;
		} else if (false == coroutine->background) {
			return false;
		}
	}
	ZEND_HASH_FOREACH_END();

	return has_uncancelled;
}

/* Cancels every zombie once and starts the grace for those that outlive it. The cancellation is an
 * ordinary one: catch and finally blocks run, and Async\protect() defers it. A zombie cancelled
 * before is not cancelled again, since that would break off its cleanup. An idle fiber is left to its
 * owner, or to resolve_deadlocks(), which unwinds it past its catch blocks. This is not a graceful
 * shutdown: an event loop with other events may still spawn coroutines, which live on. */
static void cancel_zombies(void)
{
	zend_object *cancellation = async_new_exception(
			async_ce_cancellation_exception, "Zombie coroutine cancelled: no active coroutines are left");

	if (UNEXPECTED(cancellation == NULL)) {
		return;
	}

	ZEND_ASYNC_SCHEDULER_CONTEXT = true;

	async_coroutine_t *coroutine;
	ZEND_HASH_FOREACH_PTR(&ASYNC_G(coroutines), coroutine)
	{
		if (false == is_orphan(coroutine) || coroutine->orphan_cancelled || is_idle_fiber(coroutine)) {
			continue;
		}

		coroutine->orphan_cancelled = true;
		ASYNC_G(orphan_cancelled_count)++;

		if (UNEXPECTED(ZEND_COROUTINE_IS_FINISHED(&coroutine->coroutine))) {
			GC_ADDREF(cancellation);
			tell_to_end(&coroutine->coroutine, cancellation);
			continue;
		}

		if (coroutine->cancellation_thrown) {
			continue;
		}

		ZEND_ASYNC_CANCEL(&coroutine->coroutine, cancellation, false);

		if (UNEXPECTED(EG(exception) != NULL)) {
			break;
		}
	}
	ZEND_HASH_FOREACH_END();

	process_resumed_coroutines();
	ZEND_ASYNC_SCHEDULER_CONTEXT = false;
	OBJ_RELEASE(cancellation);

	if (EXPECTED(EG(exception) == NULL)) {
		// A grace already running is shared: zombies that keep producing zombies must not extend it.
		shutdown_timer_start();
	}
}

/* All coroutines have ended, and only background events are armed, see ZEND_ASYNC_EVENT_F_BACKGROUND. After the script was
 * told to end, nothing else goes on either, a task of a ThreadPool for one. A host with a heartbeat ends the loop itself. */
static zend_always_inline bool is_script_over(void)
{
	return UNEXPECTED(zend_hash_num_elements(&ASYNC_G(coroutines)) == 0) && circular_buffer_is_empty(&ASYNC_G(microtasks))
		   && ZEND_ASYNC_G(heartbeat_handler) == NULL
		   && (ASYNC_G(told_to_end) || ZEND_ASYNC_ACTIVE_EVENT_COUNT <= ZEND_ASYNC_BACKGROUND_EVENT_COUNT);
}

static bool resolve_deadlocks(void)
{
	if (UNEXPECTED(async_once_break_deadlock())) {
		return false;
	}

	/* Channel-level resolution: close soft-timer channels in potential-deadlock
	 * state so blocked coroutines surface ChannelException(DEADLOCK). If any
	 * channel was closed, return — wakes will land in the queue and the next
	 * scheduler tick continues normally. */
	if (async_channel_resolve_deadlocks()) {
		return false;
	}

	zval *value;

	const zend_long active_coroutines = ZEND_ASYNC_ACTIVE_COROUTINE_COUNT;
	const zend_long all_coroutines = zend_hash_num_elements(&ASYNC_G(coroutines));
	/* Background coroutines are not reported: nobody waits for them. */
	const zend_long real_coroutines = live_coroutines();

	if (active_coroutines > all_coroutines) {
		async_warning("The active coroutine counter contains an incorrect value: %u, real counter: %u.",
					  active_coroutines,
					  all_coroutines);
	}

	if (real_coroutines == 0) {
		return false;
	}

	//
	// Let’s count the number of coroutine-fibers that are in the YIELD state.
	// This state differs from the regular Suspended state in that
	// the Fiber has transferred control back to the parent coroutine.
	//
	zend_long fiber_coroutines_count = 0;

	ZEND_HASH_FOREACH_VAL(&ASYNC_G(coroutines), value)
	{
		const zend_coroutine_t *coroutine = (zend_coroutine_t *) Z_PTR_P(value);

		if (ZEND_COROUTINE_IS_FIBER(coroutine) && ZEND_COROUTINE_IS_YIELD(coroutine) &&
			coroutine->extended_data != NULL) {
			fiber_coroutines_count++;
		}
	}
	ZEND_HASH_FOREACH_END();

	//
	// If all coroutines are fiber coroutines in the SUSPENDED state,
	// we can simply cancel them without creating a deadlock exception.
	//
	if (fiber_coroutines_count == real_coroutines) {
		ZEND_ASYNC_SCHEDULER_CONTEXT = true;
		ZEND_HASH_FOREACH_VAL(&ASYNC_G(coroutines), value)
		{
			zend_coroutine_t *coroutine = (zend_coroutine_t *) Z_PTR_P(value);

			if (ZEND_COROUTINE_IS_FIBER(coroutine) && ZEND_COROUTINE_IS_YIELD(coroutine) &&
				coroutine->extended_data != NULL) {
				ZEND_ASYNC_CANCEL(coroutine, zend_create_graceful_exit(), true);

				if (UNEXPECTED(EG(exception) != NULL)) {
					process_resumed_coroutines();
					ZEND_ASYNC_SCHEDULER_CONTEXT = false;
					return true;
				}
			}
		}
		ZEND_HASH_FOREACH_END();
		process_resumed_coroutines();
		ZEND_ASYNC_SCHEDULER_CONTEXT = false;
		return end_background_coroutines(false);
	}

	/* Last-chance reactor drain: even when active_event_count==0, libuv may
	 * still have pending close callbacks (uv_close completions) or EBADF
	 * notifications for fds closed externally (e.g. mysqli->close() from a
	 * different coroutine). These callbacks are queued inside libuv
	 * independently of our active_event_count counter and require a uv_run
	 * tick to execute. The throttle in the main loop can suppress that tick
	 * when runnable coroutines are present, so we may arrive here before the
	 * callbacks had a chance to run.
	 *
	 * UV_RUN_NOWAIT drains whatever is already pending without blocking. If
	 * any callback wakes a coroutine it ends up in coroutine_queue — that
	 * means this was a false-positive deadlock detection, not a real one. */
	ZEND_ASYNC_REACTOR_EXECUTE(true);

	if (circular_buffer_is_not_empty(&ASYNC_G(resumed_coroutines))) {
		process_resumed_coroutines();
	}

	if (circular_buffer_is_not_empty(&ASYNC_G(coroutine_queue))) {
		return false;
	}

	dump_deadlock_info(real_coroutines);

	// Create deadlock exception to be set as exit_exception
	zend_object *deadlock_exception =
			async_new_exception(async_ce_deadlock_error,
								"Deadlock detected: no active coroutines, %u coroutines in waiting",
								real_coroutines);

	// Set as exit exception if there isn't one already
	if (ZEND_ASYNC_EXIT_EXCEPTION == NULL) {
		ZEND_ASYNC_EXIT_EXCEPTION = deadlock_exception;
	} else {
		// If there's already an exit exception, make the deadlock exception previous
		zend_exception_set_previous(deadlock_exception, ZEND_ASYNC_EXIT_EXCEPTION);
		ZEND_ASYNC_EXIT_EXCEPTION = deadlock_exception;
	}

	ZEND_ASYNC_SCHEDULER_CONTEXT = true;

	ZEND_HASH_FOREACH_VAL(&ASYNC_G(coroutines), value)
	{
		async_coroutine_t *coroutine = (async_coroutine_t *) Z_PTR_P(value);

		ZEND_ASSERT(coroutine->coroutine.waker != NULL && "The Coroutine has no waker object");

		tell_to_end(&coroutine->coroutine, async_new_exception(async_ce_cancellation_exception, "Deadlock detected"));

		if (UNEXPECTED(EG(exception) != NULL)) {
			process_resumed_coroutines();
			ZEND_ASYNC_SCHEDULER_CONTEXT = false;
			return true;
		}
	}
	ZEND_HASH_FOREACH_END();

	process_resumed_coroutines();
	ZEND_ASYNC_SCHEDULER_CONTEXT = false;
	return false;
}

///////////////////////////////////////////////////////////
/// SHUTDOWN AND CLEANUP
///////////////////////////////////////////////////////////
/* Grace timer of a graceful shutdown or of cancel_zombies(): terminates what outlives
 * async.shutdown_grace (see async_coroutine_terminate in coroutine.c). Outside a graceful shutdown
 * that is only the zombies cancel_zombies() cancelled. */
typedef struct {
	zend_async_event_callback_t base;
	/* How many times the timer has terminated coroutines: the warning goes out on the first. */
	uint32_t fires;
} shutdown_timer_callback_t;

/* Nobody has told these to end yet: they are told when the grace is over, and terminated after another one. The shutdown has
 * spared them; in a finished coroutine it is code that waits since, such as an exception handler of its scope. */
static bool is_spared(const async_coroutine_t *coroutine)
{
	if (UNEXPECTED(ZEND_COROUTINE_IS_FINISHED(&coroutine->coroutine))) {
		return async_coroutine_is_end_waiting(&coroutine->coroutine) && false == coroutine->end_cancelled;
	}

	return coroutine->runs_finally_handlers && false == coroutine->cancellation_thrown;
}

static void shutdown_timer_callback(zend_async_event_t *event,
									zend_async_event_callback_t *callback,
									void *result,
									zend_object *exception)
{
	const bool zombies_only = false == ZEND_ASYNC_GRACEFUL_SHUTDOWN;
	uint32_t count = zombies_only ? ASYNC_G(orphan_cancelled_count) : zend_hash_num_elements(&ASYNC_G(coroutines));

	if (count == 0) {
		return;
	}

	zval *current;

	if (false == zombies_only) {
		ASYNC_G(shutdown_grace_over) = true;
	}

	ZEND_HASH_FOREACH_VAL(&ASYNC_G(coroutines), current)
	{
		const async_coroutine_t *coroutine = Z_PTR_P(current);

		if ((false == zombies_only || coroutine->orphan_cancelled) && is_spared(coroutine)) {
			count--;
		}
	}
	ZEND_HASH_FOREACH_END();

	shutdown_timer_callback_t *timer_callback = (shutdown_timer_callback_t *) callback;

	if (count > 0 && timer_callback->fires++ == 0) {
		async_warning("%u %s(s) did not end within async.shutdown_grace after the %s cancellation "
					  "and are terminated",
					  count,
					  zombies_only ? "zombie coroutine" : "coroutine",
					  zombies_only ? "final" : "shutdown");
	}

	zend_object **exception_ptr = &EG(exception);
	zend_object *prev_exception_storage = NULL;
	zend_object **prev_exception = &prev_exception_storage;
	zend_exception_save_fast(exception_ptr, prev_exception);

	zend_object *exit_token = zend_create_unwind_exit();
	const bool prev_scheduler_context = ZEND_ASYNC_SCHEDULER_CONTEXT;
	ZEND_ASYNC_SCHEDULER_CONTEXT = true;

	ZEND_HASH_FOREACH_VAL(&ASYNC_G(coroutines), current)
	{
		async_coroutine_t *coroutine = Z_PTR_P(current);

		if (zombies_only && false == coroutine->orphan_cancelled) {
			continue;
		}

		if (is_spared(coroutine)) {
			/* One that has not started yet is in the queue and gets its turn first. */
			if (false == ZEND_COROUTINE_IS_STARTED(&coroutine->coroutine)
				&& false == ZEND_COROUTINE_IS_FINISHED(&coroutine->coroutine)) {
				continue;
			}

			zend_object *cancellation = ASYNC_G(shutdown_cancellation);

			if (cancellation != NULL) {
				GC_ADDREF(cancellation);
			} else {
				cancellation = new_shutdown_cancellation(NULL, 0);
			}

			tell_to_end(&coroutine->coroutine, cancellation);
		} else {
			async_coroutine_terminate(&coroutine->coroutine, exit_token);
		}

		if (*exception_ptr) {
			zend_exception_save_fast(exception_ptr, prev_exception);
		}
	}
	ZEND_HASH_FOREACH_END();

	ZEND_ASYNC_SCHEDULER_CONTEXT = prev_scheduler_context;
	OBJ_RELEASE(exit_token);
	zend_exception_restore_fast(exception_ptr, prev_exception);
}

/* Starts the grace of a cancellation that left coroutines alive. The timer
 * repeats with the same period: a terminated coroutine can still suspend in a destructor. */
static void shutdown_timer_start(void)
{
	if (ASYNC_G(shutdown_timer) != NULL || ASYNC_G(shutdown_grace) <= 0
		|| zend_hash_num_elements(&ASYNC_G(coroutines)) == 0) {
		return;
	}

	zend_async_timer_event_t *timer = ZEND_ASYNC_NEW_TIMER_EVENT((zend_ulong) ASYNC_G(shutdown_grace), true);

	if (UNEXPECTED(timer == NULL)) {
		zend_clear_exception();
		return;
	}

	shutdown_timer_callback_t *callback = (shutdown_timer_callback_t *) ZEND_ASYNC_EVENT_CALLBACK_EX(
			shutdown_timer_callback, sizeof(shutdown_timer_callback_t));

	if (UNEXPECTED(callback == NULL)) {
		timer->base.dispose(&timer->base);
		zend_clear_exception();
		return;
	}

	if (UNEXPECTED(false == timer->base.add_callback(&timer->base, &callback->base))) {
		ZEND_ASYNC_EVENT_CALLBACK_RELEASE(&callback->base);
		timer->base.dispose(&timer->base);
		zend_clear_exception();
		return;
	}

	callback->fires = 0;

	if (UNEXPECTED(false == timer->base.start(&timer->base))) {
		timer->base.dispose(&timer->base);
		zend_clear_exception();
		return;
	}

	ASYNC_G(shutdown_timer) = timer;
}

void async_shutdown_timer_stop(void)
{
	zend_async_timer_event_t *timer = ASYNC_G(shutdown_timer);

	if (timer == NULL) {
		return;
	}

	ASYNC_G(shutdown_timer) = NULL;
	timer->base.dispose(&timer->base);

	if (ASYNC_G(shutdown_cancellation) != NULL) {
		zend_object *cancellation = ASYNC_G(shutdown_cancellation);
		ASYNC_G(shutdown_cancellation) = NULL;
		OBJ_RELEASE(cancellation);
	}
}

/* A cancellation for one coroutine, as if thrown at the given place. No backtrace: the shutdown makes
 * one per coroutine, and there may be thousands. */
static zend_object *new_shutdown_cancellation(zend_string *filename, const zend_long lineno)
{
	zend_execute_data *execute_data = EG(current_execute_data);

	EG(current_execute_data) = NULL;
	zend_object *cancellation = async_new_exception(async_ce_cancellation_exception, "Graceful shutdown");
	EG(current_execute_data) = execute_data;

	if (EXPECTED(cancellation != NULL && filename != NULL)) {
		/* The class that declares the properties: \Cancellation */
		zend_class_entry *base = cancellation->ce;

		while (base->parent != NULL) {
			base = base->parent;
		}

		zend_update_property_str(base, cancellation, "file", sizeof("file") - 1, filename);
		zend_update_property_long(base, cancellation, "line", sizeof("line") - 1, lineno);
	}

	return cancellation;
}

/* With only_new, coroutines that already got a cancellation are left to finish their cleanup.
 * Without a cancellation of the caller each coroutine gets one of its own: an exception that replaces
 * it has it as previous, and a shared one would break the chain when two of them are reported. */
static void cancel_queued_coroutines(zend_object *cancellation, const bool only_new)
{
	zend_object **exception = &EG(exception);
	zend_object *prev_exception_storage = NULL;
	zend_object **prev_exception = &prev_exception_storage;

	zend_exception_save_fast(exception, prev_exception);

	// 1. Walk through all coroutines and cancel them if they are suspended.
	zval *current;
	zend_string *const filename = zend_get_executed_filename_ex();
	const zend_long lineno = zend_get_executed_lineno();

	ZEND_ASYNC_SCHEDULER_CONTEXT = true;

	ZEND_HASH_FOREACH_VAL(&ASYNC_G(coroutines), current)
	{
		zend_coroutine_t *coroutine = Z_PTR_P(current);

		/* Its exception handler runs while it is finalized, and may ask for this shutdown. One that waits is told to end. */
		const bool is_finished = ZEND_COROUTINE_IS_FINISHED(coroutine);

		if (only_new && (is_finished || ((async_coroutine_t *) coroutine)->cancellation_thrown)) {
			continue;
		}

		/* Those that already waited when the shutdown began are cancelled like any coroutine. Nothing may run on
		 * after a fatal error. */
		if (((async_coroutine_t *) coroutine)->runs_finally_handlers && false == CG(unclean_shutdown) && false == is_finished &&
			(only_new || false == ZEND_COROUTINE_IS_STARTED(coroutine))) {
			continue;
		}

		zend_object *cancellation_exception = cancellation;

		if (cancellation_exception != NULL) {
			GC_ADDREF(cancellation_exception);
		} else {
			cancellation_exception = new_shutdown_cancellation(filename, lineno);
		}

		if (false == ZEND_COROUTINE_IS_STARTED(coroutine) && false == is_finished) {
			// No need to cancel the fiber if it has not been started.
			coroutine->waker->status = ZEND_ASYNC_WAKER_IGNORED;
			ZEND_COROUTINE_SET_CANCELLED(coroutine);

			if (coroutine->exception == NULL) {
				coroutine->exception = cancellation_exception;
			} else {
				OBJ_RELEASE(cancellation_exception);
			}
		} else {
			tell_to_end(coroutine, cancellation_exception);
		}

		if (*exception) {
			zend_exception_save_fast(exception, prev_exception);
		}
	}
	ZEND_HASH_FOREACH_END();

	ZEND_ASYNC_SCHEDULER_CONTEXT = false;
	process_resumed_coroutines();

	zend_exception_restore_fast(exception, prev_exception);
}

/**
 * Called when a bailout (e.g. OOM) occurs in a coroutine.
 * Switches to each started coroutine's fiber with BAILOUT flag
 * so it can unwind its stack, then returns control here.
 */
void bailout_all_coroutines(void)
{
	ASYNC_G(told_to_end) = true;

	/* Unwinding a coroutine can run code that queues another one (a shutdown
	 * function's cancel(), a scope disposed by the unwinding). The queue is
	 * therefore emptied again after the pass over the remaining coroutines,
	 * and that pass leaves a queued coroutine to it: one unwound while still
	 * queued would later run a second time, finished. */
	do {
		// 1. First handle all coroutine in the queue
		while (false == circular_buffer_is_empty(&ASYNC_G(coroutine_queue))) {

			async_coroutine_t *async_coroutine = next_coroutine();

			if (UNEXPECTED(async_coroutine == NULL)) {
				break;
			}

			/* Coroutine is no longer in the queue — clear the QUEUED status
			 * before we hand it off to bailout. */
			if (EXPECTED(ZEND_ASYNC_WAKER_IN_QUEUE(async_coroutine->coroutine.waker))) {
				async_coroutine->coroutine.waker->status = ZEND_ASYNC_WAKER_RESULT;
			}

			ZEND_COROUTINE_SET_BAILOUT(&async_coroutine->coroutine);

			if (async_coroutine->fiber_context) {
				ZEND_ASYNC_CURRENT_COROUTINE = &async_coroutine->coroutine;
				fiber_switch_context_ex(async_coroutine, ZEND_FIBER_TRANSFER_FLAG_BAILOUT);
			} else {
				async_coroutine_finalize(async_coroutine);
			}
		}

		// 2. Then we process all remaining coroutines
		zval *current;

		ZEND_HASH_FOREACH_VAL(&ASYNC_G(coroutines), current)
		{
			zend_coroutine_t *coroutine = Z_PTR_P(current);
			async_coroutine_t *async_coroutine = (async_coroutine_t *) coroutine;

			/* A finished one may still wait, in an exception handler of its scope. */
			if (ZEND_ASYNC_WAKER_IN_QUEUE(coroutine->waker) ||
				(ZEND_COROUTINE_IS_FINISHED(coroutine) && false == async_coroutine_is_end_waiting(coroutine))) {
				continue;
			}

			ZEND_COROUTINE_SET_BAILOUT(coroutine);

			if (async_coroutine->fiber_context) {
				ZEND_ASYNC_CURRENT_COROUTINE = &async_coroutine->coroutine;
				fiber_switch_context_ex(async_coroutine, ZEND_FIBER_TRANSFER_FLAG_BAILOUT);
			} else {
				ZEND_ASYNC_WAKER_DESTROY(coroutine);
				async_coroutine_finalize(async_coroutine);
			}
		}
		ZEND_HASH_FOREACH_END();
	} while (false == circular_buffer_is_empty(&ASYNC_G(coroutine_queue)));
}

/* Moves the pending exception, if any, to the front of the chain that ends the script. */
static void exception_to_exit_exception(void)
{
	if (EG(exception) == NULL) {
		return;
	}

	if (ZEND_ASYNC_EXIT_EXCEPTION != NULL) {
		zend_exception_set_previous(EG(exception), ZEND_ASYNC_EXIT_EXCEPTION);
	}

	ZEND_ASYNC_EXIT_EXCEPTION = EG(exception);
	GC_ADDREF(EG(exception));
	zend_clear_exception();
}

bool start_graceful_shutdown(void)
{
	return start_graceful_shutdown_with(NULL);
}

bool start_graceful_shutdown_with(zend_object *cancellation)
{
	if (ZEND_ASYNC_GRACEFUL_SHUTDOWN) {
		return true;
	}

	ZEND_ASYNC_GRACEFUL_SHUTDOWN = true;
	ASYNC_G(told_to_end) = true;

	// If the exit exception is not defined, we will define it.
	// if (EG(exception) == NULL && ZEND_ASYNC_EXIT_EXCEPTION == NULL) {
	// 	zend_error(E_CORE_WARNING, "Graceful shutdown mode was started");
	// }

	/* A deadlock may have left its own there. */
	exception_to_exit_exception();
	cancel_queued_coroutines(cancellation, false);
	exception_to_exit_exception();

	// A grace started for zombies is partly spent: the shutdown gets a full one.
	async_shutdown_timer_stop();
	shutdown_timer_start();

	if (cancellation != NULL && ASYNC_G(shutdown_timer) != NULL) {
		ASYNC_G(shutdown_cancellation) = cancellation;
		GC_ADDREF(cancellation);
	}

	// After exiting this function, EG(exception) must be 100% clean.
	return true;
}

/**
 * Graceful shutdown entered by a bailout. bailout_all_coroutines() unwinds
 * every coroutine that has not finished, so none is cancelled here: when the
 * main coroutine unwinds from inside bailout_all_coroutines(), a coroutine
 * cancelled now would be queued, unwound by that loop directly, and leave its
 * queue entry behind ("deferred coroutines were not executed"), pointing at a
 * coroutine that may already be freed.
 */
static void start_bailout_shutdown(void)
{
	if (ZEND_ASYNC_GRACEFUL_SHUTDOWN) {
		return;
	}

	ZEND_ASYNC_GRACEFUL_SHUTDOWN = true;
	ASYNC_G(told_to_end) = true;
	exception_to_exit_exception();
}

/* Returns false when a bailout has ended all coroutines. */
static bool finally_shutdown(void)
{
	exception_to_exit_exception();

	cancel_queued_coroutines(NULL, true);
	const bool completed = execute_queued_coroutines();

	ZEND_ASYNC_SCHEDULER_CONTEXT = true;
	execute_microtasks();

	if (circular_buffer_is_not_empty(&ASYNC_G(resumed_coroutines))) {
		process_resumed_coroutines();
	}

	ZEND_ASYNC_SCHEDULER_CONTEXT = false;

	exception_to_exit_exception();

	return completed;
}

static void async_scheduler_dtor(void)
{
	ZEND_ASYNC_SCHEDULER_CONTEXT = true;

	execute_microtasks();

	ZEND_ASYNC_SCHEDULER_CONTEXT = false;

	if (UNEXPECTED(false == circular_buffer_is_empty(&ASYNC_G(microtasks)))) {
		async_warning("%u microtasks were not executed", circular_buffer_count(&ASYNC_G(microtasks)));
	}

	if (UNEXPECTED(false == circular_buffer_is_empty(&ASYNC_G(coroutine_queue)))) {
		async_warning("%u deferred coroutines were not executed", circular_buffer_count(&ASYNC_G(coroutine_queue)));
	}

	// Destroy the scheduler coroutine at the end.
	async_coroutine_t *async_coroutine = (async_coroutine_t *) ZEND_ASYNC_SCHEDULER;
	ZEND_ASYNC_SCHEDULER = NULL;
	/* It is the current one, and observers of fibers run code at the switch back to the main script. */
	ZEND_ASYNC_CURRENT_COROUTINE = NULL;
	async_coroutine->fiber_context = NULL;
	OBJ_RELEASE(&async_coroutine->std);

	zval_c_buffer_cleanup(&ASYNC_G(coroutine_queue));
	zval_c_buffer_cleanup(&ASYNC_G(resumed_coroutines));
	zval_c_buffer_cleanup(&ASYNC_G(microtasks));

	async_coroutine_t *coroutine;
	// foreach by fibers_state and release all fibers
	ZEND_HASH_FOREACH_PTR(&ASYNC_G(coroutines), coroutine)
	{
		OBJ_RELEASE(&coroutine->std);
	}
	ZEND_HASH_FOREACH_END();

	zend_hash_clean(&ASYNC_G(coroutines));
	ASYNC_G(background_coroutines) = 0;
	ASYNC_G(orphan_cancelled_count) = 0;
	zend_hash_destroy(&ASYNC_G(coroutines));
	zend_hash_init(&ASYNC_G(coroutines), 0, NULL, NULL, 0);

	zend_hash_clean(&ASYNC_G(deadlock_channels));

	ZEND_ASYNC_SCHEDULER_CONTEXT = false;
}

///////////////////////////////////////////////////////////
/// WAKER EVENT MANAGEMENT
///////////////////////////////////////////////////////////

static zend_always_inline void start_waker_events(zend_async_waker_t *waker)
{
	ZEND_ASSERT(waker != NULL && "Waker is NULL in async_scheduler_start_waker_events");

	waker->events_stopped = 0;

	zend_async_waker_trigger_t *trigger;
	ZEND_HASH_FOREACH_PTR(&waker->events, trigger)
	{
		/* Fix #103: an event may have closed between callback registration
		 * and our entry into SUSPEND (most commonly: Future closed by another
		 * coroutine in the same scheduler tick). In that case the producer
		 * has already drained its callbacks vector via NOTIFY before our
		 * callback was added, so the registered callback would never fire
		 * and we'd suspend forever.
		 *
		 * Replay each registered callback for closed events here, in
		 * scheduler context. RESUME from inside the callback hits the
		 * short path (in_scheduler_context && coroutine == current) and
		 * sets waker->status = WAKER_RESULT, which the SUSPEND fast path
		 * checks immediately after this loop. */
		if (UNEXPECTED(ZEND_ASYNC_EVENT_IS_CLOSED(trigger->event))) {
			if (trigger->event->replay != NULL) {
				for (uint32_t i = 0; i < trigger->length; i++) {
					trigger->event->replay(trigger->event, trigger->data[i], NULL, NULL);
					if (waker->status == ZEND_ASYNC_WAKER_RESULT) {
						return;
					}
				}
			}
			continue;
		}

		trigger->event->start(trigger->event);
	}
	ZEND_HASH_FOREACH_END();
}

static zend_always_inline void stop_waker_events(zend_async_waker_t *waker)
{
	ZEND_ASSERT(waker != NULL && "Waker is NULL in async_scheduler_stop_waker_events");
	zend_async_waker_stop_events(waker);
}

///////////////////////////////////////////////////////////
/// SCHEDULER CORE
///////////////////////////////////////////////////////////

/**
 * The main loop of the scheduler.
 */
bool async_scheduler_launch(void)
{
	if (ZEND_ASYNC_SCHEDULER) {
		async_throw_error("The scheduler cannot be started when is already enabled");
		return false;
	}

	/* The main coroutine runs in EG(main_fiber_context). EG(active_fiber) knows no fibers of other extensions. */
	if (UNEXPECTED(EG(active_fiber) || EG(current_fiber_context) != EG(main_fiber_context))) {
		async_throw_error("The True Async Scheduler cannot be started from within a Fiber");
		return false;
	}

	if (false == zend_async_reactor_is_enabled()) {
		async_throw_error("The scheduler cannot be started without the Reactor");
		return false;
	}

	if (!ZEND_ASYNC_REACTOR_STARTUP()) {
		return false;
	}

	if (UNEXPECTED(EG(exception) != NULL)) {
		return false;
	}

	/* First of all: without a stack for it nothing starts, and the next call may try again. */
	async_fiber_context_t *const scheduler_context = async_fiber_context_create();

	if (UNEXPECTED(scheduler_context == NULL)) {
		return false;
	}

	fiber_pool_init();

	ZEND_ASYNC_GRACEFUL_SHUTDOWN = false;
	ASYNC_G(shutdown_grace_over) = false;

	//
	// We convert the current main execution flow into the main coroutine.
	// The main coroutine differs from others in that it is already started, and its handle is NULL.
	// We also carefully normalize the state of the main coroutine as
	// if it had actually been started via the spawn function.
	//

	if (ZEND_ASYNC_MAIN_SCOPE == NULL) {
		ZEND_ASYNC_MAIN_SCOPE = ZEND_ASYNC_NEW_SCOPE(NULL);

		if (ZEND_ASYNC_MAIN_SCOPE == NULL) {
			return false;
		}
	}

	if (UNEXPECTED(EG(exception) != NULL)) {
		return false;
	}

	zend_async_scope_t *scope = ZEND_ASYNC_MAIN_SCOPE;
	async_coroutine_t *main_coroutine = (async_coroutine_t *) ZEND_ASYNC_NEW_COROUTINE(scope);

	if (UNEXPECTED(main_coroutine == NULL)) {
		return false;
	}

	if (UNEXPECTED(main_coroutine == NULL)) {
		async_throw_error("Failed to create the main coroutine");
		return false;
	}

	scope->after_coroutine_enqueue(&main_coroutine->coroutine, scope);
	if (UNEXPECTED(EG(exception) != NULL)) {
		return false;
	}

	// Bind the main coroutine directly to EG(main_fiber_context) instead of
	// cloning it into a second zend_fiber_context. This keeps the main thread's
	// fiber context identity stable for Zend fiber observers (profilers,
	// debuggers, tracers) and avoids emitting a synthetic INIT switch for the
	// already-running main call stack.
	async_fiber_context_t *fiber_context = ecalloc(1, sizeof(async_fiber_context_t));
	fiber_context->zend_context = EG(main_fiber_context);
	fiber_context->execute_data = EG(current_execute_data);

	// The main coroutine will always own the fiber wrapper, unlike other coroutines.
	main_coroutine->fiber_context = fiber_context;

	zend_fiber_switch_blocked();

	// Normalize the main coroutine state
	ZEND_COROUTINE_SET_STARTED(&main_coroutine->coroutine);
	ZEND_COROUTINE_SET_MAIN(&main_coroutine->coroutine);

	// Publish the main coroutine so foreign calls from other coroutines can
	// borrow its (OS thread) stack — see async_call_on_main_stack.
	ZEND_ASYNC_MAIN_COROUTINE = &main_coroutine->coroutine;

	if (UNEXPECTED(zend_hash_index_add_ptr(&ASYNC_G(coroutines), main_coroutine->std.handle, main_coroutine) == NULL)) {
		async_throw_error("Failed to add the main coroutine to the list");
		return false;
	}

	ZEND_ASYNC_INCREASE_COROUTINE_COUNT;
	ZEND_ASYNC_CURRENT_COROUTINE = &main_coroutine->coroutine;

	// The current execution context is the main coroutine,
	// to which we must return after the Scheduler completes.
	zend_fiber_transfer *main_transfer = ecalloc(1, sizeof(zend_fiber_transfer));
	main_transfer->context = EG(main_fiber_context);
	main_transfer->flags = 0;
	ZVAL_NULL(&main_transfer->value);

	ASYNC_G(main_transfer) = main_transfer;
	ASYNC_G(main_vm_stack) = EG(vm_stack);

	zend_coroutine_t *scheduler_coroutine = ZEND_ASYNC_NEW_COROUTINE(NULL);
	if (UNEXPECTED(scheduler_coroutine == NULL)) {
		return false;
	}

	if (UNEXPECTED(scheduler_coroutine == NULL)) {
		async_throw_error("Failed to create the scheduler coroutine");
		return false;
	}

	scope = ZEND_ASYNC_NEW_SCOPE(NULL);
	if (UNEXPECTED(scope == NULL)) {
		return false;
	}

	zval options;
	ZVAL_UNDEF(&options);
	if (!scope->before_coroutine_enqueue(scheduler_coroutine, scope, &options)) {
		zval_ptr_dtor(&options);
		return false;
	}
	zval_ptr_dtor(&options);

	scope->after_coroutine_enqueue(scheduler_coroutine, scope);
	if (UNEXPECTED(EG(exception) != NULL)) {
		return false;
	}

	scheduler_coroutine->internal_entry = NULL;
	((async_coroutine_t *) scheduler_coroutine)->fiber_context = scheduler_context;
	ZEND_ASYNC_SCHEDULER = scheduler_coroutine;
	ZEND_ASYNC_ACTIVATE;

	return zend_async_call_main_coroutine_start_handlers(&main_coroutine->coroutine);
}

/* Output callbacks are user code that may suspend, a read of a file included. The buffers of a
 * coroutine are flushed here, while it still has the context to suspend with: its finalization
 * finds none left. False: a callback ended with a bailout. */
bool async_coroutine_flush_output(void)
{
	zend_object **exception_ptr = &EG(exception);
	zend_object *prev_exception = NULL;
	zend_object **prev_exception_ptr = &prev_exception;
	zend_execute_data *const prev_execute_data = EG(current_execute_data);
	volatile bool completed = true;

	/* Without a frame below it, an exception or a cancellation that leaves the callback is a bailout,
	 * and the output is lost. With one, the buffer goes out as it is, as in any other coroutine. */
	zend_execute_data frame;
	memset(&frame, 0, sizeof(frame));
	frame.func = &root_function;
	frame.prev_execute_data = prev_execute_data;

	zend_exception_save_fast(exception_ptr, prev_exception_ptr);
	EG(current_execute_data) = &frame;

	zend_try
	{
		php_output_end_all();

		/* Here as in zend_execute_script(): with a frame below it, an exception of the user handler
		 * itself would be dropped instead of ending the request. */
		EG(current_execute_data) = prev_execute_data;

		if (UNEXPECTED(EG(exception) != NULL && Z_TYPE(EG(user_exception_handler)) != IS_UNDEF
				&& ZEND_COROUTINE_IS_MAIN(ZEND_ASYNC_CURRENT_COROUTINE)
				&& false == zend_is_unwind_exit(EG(exception)) && false == zend_is_graceful_exit(EG(exception))
				&& false == instanceof_function(EG(exception)->ce, async_ce_cancellation_exception))) {
			zend_user_exception_handler();
		}
	}
	zend_catch
	{
		completed = false;
		/* The handlers left would run again at the finalization. */
		php_output_deactivate();
	}
	zend_end_try();

	EG(current_execute_data) = prev_execute_data;

	/* An exit() in a callback does not hide the exception that has ended the coroutine. */
	if (UNEXPECTED(EG(exception) != NULL && zend_is_unwind_exit(EG(exception)) && prev_exception != NULL
			&& false == zend_is_unwind_exit(prev_exception) && false == zend_is_graceful_exit(prev_exception)
			&& false == instanceof_function(prev_exception->ce, async_ce_cancellation_exception))) {
		zend_clear_exception();
	}

	zend_exception_restore_fast(exception_ptr, prev_exception_ptr);

	return completed;
}

/* The last pass of a request with no coroutine left: the buffers opened since the script ended, or
 * by a script that never used the scheduler. The engine flushes them next, with async switched off,
 * where a callback that starts the scheduler leaves it running into the next request. False: a
 * callback ended with a bailout. */
bool async_scheduler_flush_output_at_shutdown(void)
{
	volatile bool completed = true;

	if (EXPECTED(php_output_get_level() == 0)) {
		return true;
	}

	zend_try
	{
		php_output_end_all();
	}
	zend_catch
	{
		completed = false;
		/* The engine would run the same handlers again. */
		php_output_deactivate();
	}
	zend_end_try();

	return completed;
}

/**
 * A special function that is called when the main coroutine permanently loses the execution flow.
 * Exiting this function means that the entire PHP script has finished.
 *
 * This function is needed because the main coroutine runs differently from the others
 * — its logic cycle is broken.
 */
bool async_scheduler_main_coroutine_suspend(bool with_bailout)
{
	bool do_bailout = with_bailout;

	if (UNEXPECTED(ZEND_ASYNC_SCHEDULER == NULL)) {
		const bool has_exception = EG(exception) != NULL;

		if (!async_scheduler_launch()) {
			/* No coroutine waits, and the script that has ended has not asked for one. */
			if (false == has_exception) {
				zend_clear_exception();
			}

			return false;
		}
	}

	/* A fatal error in a callback ends the request, the other coroutines with it. */
	if (UNEXPECTED(false == async_coroutine_flush_output())) {
		with_bailout = true;
		do_bailout = true;
	}

	async_coroutine_t *coroutine = (async_coroutine_t *) ZEND_ASYNC_CURRENT_COROUTINE;
	async_fiber_context_t *async_fiber_context = coroutine->fiber_context;
	coroutine->fiber_context = NULL;
	ZEND_ASYNC_CURRENT_COROUTINE = NULL;

	zend_try
	{
		if (with_bailout) {
			ZEND_ASYNC_WAKER_DESTROY(&coroutine->coroutine);
		}

		// We reach this point when the main coroutine has completed its execution.
		async_coroutine_finalize(coroutine);

		OBJ_RELEASE(&coroutine->std);

		// Destroy the main coroutine's fiber wrapper (EG(main_fiber_context)
		// itself remains active and owned by zend_fiber_shutdown()).
		efree(async_fiber_context);

		if (UNEXPECTED(with_bailout)) {
			start_bailout_shutdown();
			switch_to_scheduler_with_bailout();
		} else {
			switch_to_scheduler(NULL);
		}
	}
	zend_catch
	{
		do_bailout = true;
	}
	zend_end_try();

	ZEND_ASYNC_CURRENT_COROUTINE = NULL;
	ZEND_ASSERT(ZEND_ASYNC_ACTIVE_COROUTINE_COUNT == 0 && "The active coroutine counter must be 0 at this point");
	ZEND_ASYNC_INITIALIZE;

	if (ASYNC_G(main_transfer)) {
		efree(ASYNC_G(main_transfer));
		ASYNC_G(main_transfer) = NULL;
	}

	// The main Scope object must already be destroyed at this point.
	// Here we additionally remove the dead reference to it to avoid any ambiguous state.
	ZEND_ASYNC_MAIN_SCOPE = NULL;

	//
	// By leaving this function, we terminate the execution of the PHP script.
	// This is the exit point for ASYNC.
	//

	zend_object *exit_exception = ZEND_ASYNC_EXIT_EXCEPTION;
	ZEND_ASYNC_EXIT_EXCEPTION = NULL;

	if (UNEXPECTED(do_bailout)) {
		if (exit_exception != NULL) {
			OBJ_RELEASE(exit_exception);
		}
		zend_bailout();
	}

	//
	// Before exiting completely, we rethrow the exit exception
	// that was raised somewhere in other coroutines.
	//
	if (EG(exception) != NULL && exit_exception != NULL) {
		if (UNEXPECTED(EG(exception) != exit_exception)) {
			zend_exception_set_previous(EG(exception), exit_exception);
		} else {
			// Already the pending exception, so there is nobody to hand the global's reference to.
			// The other two branches consume it; this one drops it.
			OBJ_RELEASE(exit_exception);
		}
	} else if (exit_exception != NULL) {
		async_rethrow_exception(exit_exception);
	}

	return EG(exception) == NULL;
}

bool async_scheduler_coroutine_enqueue(zend_coroutine_t *coroutine)
{
	/**
	 * Note that the Scheduler is initialized after the first use of suspend,
	 * not at the start of the Zend engine.
	 */
	if (UNEXPECTED(coroutine == NULL && ZEND_ASYNC_SCHEDULER == NULL)) {
		if (!async_scheduler_launch()) {
			return false;
		}

		coroutine = ZEND_ASYNC_CURRENT_COROUTINE;
		ZEND_ASSERT(coroutine != NULL && "The current coroutine must be initialized");
	}

	ZEND_ASSERT(coroutine != ZEND_ASYNC_SCHEDULER && "A Scheduler coroutine cannot be enqueued");

	// If the transfer is NULL, it means that the coroutine is being resumed
	// That's why we're adding it to the queue.
	// coroutine->waker->status != ZEND_ASYNC_WAKER_QUEUED means not need to add to queue twice
	if (coroutine != NULL && (coroutine->waker == NULL || false == ZEND_ASYNC_WAKER_IN_QUEUE(coroutine->waker))) {
		if (coroutine->waker == NULL) {
			zend_async_waker_t *waker = ZEND_ASYNC_WAKER_NEW(coroutine);
			if (UNEXPECTED(EG(exception))) {
				async_throw_error("Failed to create waker for coroutine");
				return false;
			}

			coroutine->waker = waker;
		}

		if (UNEXPECTED(coroutine->scope == NULL && false == ZEND_COROUTINE_IS_STARTED(coroutine))) {
			async_throw_error("The coroutine has no scope assigned");
			return false;
		}

		if (UNEXPECTED(circular_buffer_push_ptr_with_resize(&ASYNC_G(coroutine_queue), coroutine) == FAILURE)) {
			async_throw_error("Failed to enqueue coroutine");
		} else {
			coroutine->waker->status = ZEND_ASYNC_WAKER_QUEUED;

			// Behavior for a new coroutine
			// see: async_API.c spawn(zend_async_scope_t *scope, zend_object *scope_provider, int32_t priority)
			if (false == ZEND_COROUTINE_IS_STARTED(coroutine) &&
				zend_hash_index_find(&ASYNC_G(coroutines), ((async_coroutine_t *) coroutine)->std.handle) == NULL) {
				// save the filename and line number where the coroutine was created
				if (coroutine->filename == NULL) {
					zend_apply_current_filename_and_line(&coroutine->filename, &coroutine->lineno);
				}

				// Notify scope that a new coroutine has been enqueued
				zend_async_scope_t *scope = coroutine->scope;

				if (UNEXPECTED(zend_hash_index_add_ptr(&ASYNC_G(coroutines),
													   ((async_coroutine_t *) coroutine)->std.handle,
													   coroutine) == NULL)) {
					coroutine->waker->status = ZEND_ASYNC_WAKER_IGNORED;
					async_throw_error("Failed to add coroutine to the list");
					return false;
				}

				ZEND_ASYNC_INCREASE_COROUTINE_COUNT;

				scope->after_coroutine_enqueue(coroutine, scope);
				if (UNEXPECTED(EG(exception))) {
					coroutine->waker->status = ZEND_ASYNC_WAKER_IGNORED;
					return false;
				}
			}

			// Add to resumed_coroutines queue for event cleanup
			if (ZEND_ASYNC_IS_SCHEDULER_CONTEXT) {
				circular_buffer_push_ptr_with_resize(&ASYNC_G(resumed_coroutines), coroutine);
			}
		}

		//
		// We stop all events as soon as the coroutine is ready to run.
		//
		stop_waker_events(coroutine->waker);
	}

	return true;
}

/**
 * Implements a single tick of the Scheduler
 * and is called from the suspend operation while the context switch has not yet occurred.
 */
static zend_always_inline bool scheduler_next_tick(void)
{
	zend_fiber_transfer *transfer = NULL;
	bool *in_scheduler_context = &ZEND_ASYNC_SCHEDULER_CONTEXT;
	zend_coroutine_t **acting_coroutine = &ZEND_ASYNC_ACTING_COROUTINE;

	*in_scheduler_context = true;
	*acting_coroutine = NULL;

	zend_object **exception_ptr = &EG(exception);
	zend_object *prev_exception = NULL;
	zend_object **prev_exception_ptr = &prev_exception;

	if (ZEND_ASYNC_G(heartbeat_handler) != NULL) {
		ZEND_ASYNC_G(heartbeat_handler)();
		TRY_HANDLE_SUSPEND_EXCEPTION_BOOL();
		if (circular_buffer_is_not_empty(&ASYNC_G(resumed_coroutines))) {
			process_resumed_coroutines();
		}
	}

	execute_microtasks();
	TRY_HANDLE_SUSPEND_EXCEPTION_BOOL();

	/* Coarse monotonic clock for the 100ms throttle: ~5ns vs ~25ns
	 * vdso for zend_hrtime. Granularity 4-10ms (CONFIG_HZ-dependent)
	 * is irrelevant against a 100ms threshold. Non-Linux falls back
	 * to zend_hrtime so behaviour stays identical there. */
#if defined(__linux__) && defined(CLOCK_MONOTONIC_COARSE)
	struct timespec __tick_ts;
	clock_gettime(CLOCK_MONOTONIC_COARSE, &__tick_ts);
	const uint64_t current_time =
		(uint64_t)__tick_ts.tv_sec * 1000000000ULL + (uint64_t)__tick_ts.tv_nsec;
#else
	const uint64_t current_time = zend_hrtime();
#endif
	bool has_handles = true;

	if (UNEXPECTED(current_time - ASYNC_G(last_reactor_tick) > REACTOR_CHECK_INTERVAL)) {
		ASYNC_G(last_reactor_tick) = current_time;
		const circular_buffer_t *queue = &ASYNC_G(coroutine_queue);

		/* Skip blocking when only hidden events are alive AND a soft-timer
		 * channel is awaiting global deadlock resolution. */
		const bool no_wait = circular_buffer_is_not_empty(queue)
			|| only_zombies_left()
			|| (zend_hash_num_elements(&ASYNC_G(deadlock_channels)) > 0
				&& ZEND_ASYNC_ACTIVE_EVENT_COUNT == 0);

		has_handles = ZEND_ASYNC_REACTOR_EXECUTE(no_wait);

		TRY_HANDLE_SUSPEND_EXCEPTION_BOOL();
	}

	*in_scheduler_context = false;

	if (circular_buffer_is_not_empty(&ASYNC_G(resumed_coroutines))) {
		process_resumed_coroutines();
	}

	/* A background coroutine alone can live in this fast path, the hidden timer resuming it each
	 * tick, without ever reaching the scheduler loop's check: end it here as there. */
	if (UNEXPECTED(only_background_coroutines_left())) {
		if (UNEXPECTED(end_background_coroutines(false))) {
			if (UNEXPECTED(switch_to_scheduler(transfer))) {
				return true;
			}

			return false;
		}
	}

	// Fast return path without context switching...
	const zend_coroutine_t *coroutine = ZEND_ASYNC_CURRENT_COROUTINE;

	if (UNEXPECTED(coroutine != NULL && coroutine->waker != NULL &&
				   coroutine->waker->status == ZEND_ASYNC_WAKER_RESULT)) {
		return false;
	}

	const bool is_next_coroutine = circular_buffer_is_not_empty(&ASYNC_G(coroutine_queue));

	if (UNEXPECTED(false == has_handles && false == is_next_coroutine && live_coroutines() > 0 &&
				   circular_buffer_is_empty(&ASYNC_G(microtasks)) && resolve_deadlocks())) {
		if (UNEXPECTED(switch_to_scheduler(transfer))) {
			return true;
		}
	}

	if (EXPECTED(is_next_coroutine)) {
		//
		// The execute_next_coroutine() may fail to transfer control to another coroutine for various reasons.
		// In that case, it returns false, and we are then required to yield control to the scheduler.
		//
		const switch_status status = execute_next_coroutine();

		if (UNEXPECTED(status == COROUTINE_BAILOUT)) {
			return true;
		}

		if (COROUTINE_SWITCHED != status && EG(exception) == NULL) {
			if (UNEXPECTED(switch_to_scheduler(transfer))) {
				return true;
			}
		}
	} else {
		if (UNEXPECTED(switch_to_scheduler(transfer))) {
			return true;
		}
	}

	return false;
}

/* EG(delayed_oom) belongs to the coroutine that passed memory_limit, but lies in a global: a coroutine that
 * waits while the error unwinds it takes the state along. Left behind, it makes every function call of the
 * other coroutines fail, and the first of them to end takes the error for its own. */
static zend_always_inline void delayed_oom_park(zend_oom_info *parked)
{
	*parked = EG(delayed_oom);
	memset(&EG(delayed_oom), 0, sizeof(EG(delayed_oom)));
}

static void delayed_oom_unpark(const zend_oom_info *parked)
{
	zend_oom_info *info = &EG(delayed_oom);

	/* An allocation of the scheduler may have passed the limit meanwhile: this coroutine ends anyway. */
	if (info->message != NULL) {
		zend_string_release(info->message);
	}

	if (info->filename != NULL) {
		zend_string_release(info->filename);
	}

	*info = *parked;
}

#ifdef ZTS
#define PHP_BASIC_GLOBALS TSRMG_BULK_STATIC(basic_globals_id, php_basic_globals *)
#else
#define PHP_BASIC_GLOBALS (&basic_globals)
#endif

/* What ext/standard keeps per thread for the calls that a coroutine is in and other coroutines must not meet. */
typedef struct
{
	/* serialize() and unserialize(): the table of back references of the running call, for the calls nested in it, and
	 * the lock that gives a call from a magic method a table of its own. */
	struct php_serialize_data *serialize_data;
	struct php_unserialize_data *unserialize_data;
	unsigned serialize_level;
	unsigned unserialize_level;
	unsigned lock;
	/* The comparison function of the running usort() */
	zend_fcall_info compare;
	zend_fcall_info_cache compare_cache;
} standard_state_t;

static zend_always_inline bool standard_state_is_used(void)
{
	const php_basic_globals *const basic = PHP_BASIC_GLOBALS;

	return (basic->serialize_lock | basic->serialize.level | basic->unserialize.level | basic->user_compare_fci.size) != 0;
}

static void standard_state_park(standard_state_t *parked)
{
	php_basic_globals *const basic = PHP_BASIC_GLOBALS;

	*parked = (standard_state_t) {
		.serialize_data = basic->serialize.data,
		.unserialize_data = basic->unserialize.data,
		.serialize_level = basic->serialize.level,
		.unserialize_level = basic->unserialize.level,
		.lock = basic->serialize_lock,
		.compare = basic->user_compare_fci,
		.compare_cache = basic->user_compare_fci_cache,
	};

	basic->serialize.data = NULL;
	basic->unserialize.data = NULL;
	basic->serialize.level = 0;
	basic->unserialize.level = 0;
	basic->serialize_lock = 0;
	basic->user_compare_fci = empty_fcall_info;
	basic->user_compare_fci_cache = empty_fcall_info_cache;
}

static void standard_state_unpark(const standard_state_t *parked)
{
	php_basic_globals *const basic = PHP_BASIC_GLOBALS;

	basic->serialize.data = parked->serialize_data;
	basic->unserialize.data = parked->unserialize_data;
	basic->serialize.level = parked->serialize_level;
	basic->unserialize.level = parked->unserialize_level;
	basic->serialize_lock = parked->lock;
	basic->user_compare_fci = parked->compare;
	basic->user_compare_fci_cache = parked->compare_cache;
}

/* What the engine keeps per thread for the calls that the current coroutine is in. Rarely is there any. */
static zend_always_inline bool has_thread_state(const bool is_class_loading)
{
	return is_class_loading | (EG(delayed_oom).state != ZEND_OOM_STATE_NONE) | (EG(call_marks) != NULL)
		| standard_state_is_used();
}

/* Another coroutine must not meet that state: this one takes it along while it waits. */
static zend_never_inline bool scheduler_next_tick_without_thread_state(const bool is_class_loading)
{
	zend_oom_info parked_oom;
	const bool is_oom_parked = ZEND_HAS_OOM();

	if (UNEXPECTED(is_oom_parked)) {
		delayed_oom_park(&parked_oom);
	}

	async_class_linking_t linking;

	if (UNEXPECTED(is_class_loading)) {
		async_class_linking_park(&linking);
	}

	standard_state_t standard_state;
	const bool is_standard_parked = standard_state_is_used();

	if (UNEXPECTED(is_standard_parked)) {
		standard_state_park(&standard_state);
	}

	zend_call_mark *const call_marks = EG(call_marks);

	if (UNEXPECTED(call_marks != NULL)) {
		zend_call_marks_park();
	}

	const bool is_bailout = scheduler_next_tick();

	if (UNEXPECTED(call_marks != NULL)) {
		zend_call_marks_unpark(call_marks);
	}

	/* A bailout does not return to the call. That of the marks takes them off itself. */
	if (UNEXPECTED(is_standard_parked) && false == is_bailout) {
		standard_state_unpark(&standard_state);
	}

	if (UNEXPECTED(is_class_loading)) {
		async_class_linking_unpark(&linking);
	}

	if (UNEXPECTED(is_oom_parked)) {
		delayed_oom_unpark(&parked_oom);
	}

	return is_bailout;
}

bool async_scheduler_coroutine_suspend(void)
{
	//
	// Before suspending the coroutine, we save the current exception state.
	//
	zend_object **exception_ptr = &EG(exception);
	zend_object *prev_exception = NULL;
	zend_object **prev_exception_ptr = &prev_exception;

	zend_exception_save_fast(exception_ptr, prev_exception_ptr);

	/**
	 * Note that the Scheduler is initialized after the first use of suspend,
	 * not at the start of the Zend engine.
	 */
	if (UNEXPECTED(ZEND_ASYNC_SCHEDULER == NULL)) {
		if (!async_scheduler_launch()) {
			return false;
		}
	}

	if (UNEXPECTED(ZEND_ASYNC_IS_SCHEDULER_CONTEXT)) {
		async_throw_error("A coroutine cannot be stopped from the Scheduler context");
		return false;
	}

	zend_coroutine_t *coroutine = ZEND_ASYNC_CURRENT_COROUTINE;

	if (UNEXPECTED(coroutine != NULL && ((async_coroutine_t *) coroutine)->fiber_context == NULL)) {
		zend_async_waker_clean(coroutine);
		zend_exception_restore_fast(exception_ptr, prev_exception_ptr);
		async_throw_error("The coroutine cannot wait: no fiber could be made for it");
		return false;
	}

	/* In any coroutine */
	const bool is_class_loading = ASYNC_G(class_loads) != NULL;

	/* An allocation past memory_limit succeeds, and its error waits for the next check of the VM. The
	 * coroutine that made it ends here: were it to wait, it would keep that memory, the coroutines could
	 * reach the hard limit together, which ends the process, and whichever ran next would get the error. */
	if (UNEXPECTED(EG(delayed_oom).state == ZEND_OOM_STATE_PENDING && coroutine != NULL
				   && EG(current_execute_data) != NULL)) {
		zend_async_waker_clean(coroutine);
		zend_exception_restore_fast(exception_ptr, prev_exception_ptr);
		zend_clear_exception();
		zend_handle_delayed_oom();
		return false;
	}

	//
	// Before suspending the coroutine,
	// we start all its Waker-events.
	// This causes timers to start, POLL objects to begin waiting for events, and so on.
	//
	if (coroutine != NULL && coroutine->waker != NULL) {

		zend_async_waker_t *waker = coroutine->waker;
		const bool not_in_queue = ZEND_ASYNC_WAKER_NOT_IN_QUEUE(waker);

		// Let's check that the coroutine has something to wait for;
		// A situation is possible where a coroutine has added events but has not yet called suspend,
		// yet it has triggered an event without using a suspend function.
		// Previously, this behavior caused an error, but now it is allowed.
		// Example: curl_async.c calls curl_multi_socket_action() before suspend, which can trigger events immediately.
		if (waker->events.nNumOfElements == 0 && not_in_queue) {
			ZEND_ASYNC_WAKER_DESTROY(coroutine);
			zend_exception_restore_fast(exception_ptr, prev_exception_ptr);
			return true;
		}

		// Before starting the events, we change the status of the Waker.
		// This is important because the coroutine may return to the execution queue immediately
		// after the events are initialized.
		if (not_in_queue) {
			waker->status = ZEND_ASYNC_WAKER_WAITING;
		}

		bool *in_scheduler_context = &ZEND_ASYNC_SCHEDULER_CONTEXT;
		const bool prev_in_scheduler_context = *in_scheduler_context;

		*in_scheduler_context = true;
		start_waker_events(waker);

		if (UNEXPECTED(zend_hash_num_elements(&ASYNC_G(once_waits)) != 0)) {
			async_once_break_cycles(coroutine);
		}

		*in_scheduler_context = prev_in_scheduler_context;

		// Fast return path without placing the coroutine in the queue.
		if (UNEXPECTED(waker->status == ZEND_ASYNC_WAKER_RESULT)) {
			ZEND_ASYNC_WAKER_CLEAN_EVENTS(waker);

			if (circular_buffer_is_not_empty(&ASYNC_G(resumed_coroutines))) {
				process_resumed_coroutines();
			}

			goto resuming;
		}

		// If an exception occurs during the startup of the Waker object,
		// that exception belongs to the current coroutine,
		// which means we have the right to immediately return to the point from which we were called.
		if (UNEXPECTED(*exception_ptr)) {
			// Before returning, We are required to properly destroy the Waker object.
			zend_exception_save_fast(exception_ptr, prev_exception_ptr);
			stop_waker_events(coroutine->waker);
			zend_async_waker_clean(coroutine);
			zend_exception_restore_fast(exception_ptr, prev_exception_ptr);
			return false;
		}
	}

	if (UNEXPECTED(coroutine->switch_handlers)) {
		ZEND_COROUTINE_LEAVE(coroutine);
		ZEND_ASSERT(EG(exception) == NULL && "The exception after ZEND_COROUTINE_LEAVE must be NULL");
	}

	// Define current filename and line number for the coroutine suspend.
	if (EXPECTED(coroutine->waker)) {
		zend_apply_current_filename_and_line(&coroutine->waker->filename, &coroutine->waker->lineno);
	}

	/* The code that waits may run in a fiber of an extension that the coroutine has started: it goes on there. */
	async_fiber_context_t *const fiber_context = ((async_coroutine_t *) coroutine)->fiber_context;
	zend_fiber_context *const own_context = fiber_context->zend_context;
	fiber_context->zend_context = EG(current_fiber_context);

	const bool is_bailout = EXPECTED(false == has_thread_state(is_class_loading))
			? scheduler_next_tick()
			: scheduler_next_tick_without_thread_state(is_class_loading);

	fiber_context->zend_context = own_context;

	if (UNEXPECTED(is_bailout)) {
		/* Bailout received. Restore our coroutine context before propagating. */
		ZEND_ASYNC_CURRENT_COROUTINE = coroutine;
		zend_bailout();
	}

	ZEND_ASYNC_CURRENT_COROUTINE = coroutine;

	if (EXPECTED(coroutine->waker->status == ZEND_ASYNC_WAKER_QUEUED)) {
		coroutine->waker->status = ZEND_ASYNC_WAKER_RESULT;
	}

	if (UNEXPECTED(coroutine->switch_handlers)) {
		ZEND_COROUTINE_ENTER(coroutine);
	}

	/* That of its request, perhaps, while the coroutine waited. */
	if (UNEXPECTED(ZEND_ASYNC_G(is_time_limit_passed))) {
		zend_async_time_limit_resume();
	}

resuming:

	// Rethrow exception if waker has it
	if (coroutine->waker->error != NULL) {
		zend_object *exception = coroutine->waker->error;
		coroutine->waker->error = NULL;
		async_rethrow_exception(exception);
	}

	zend_exception_restore_fast(exception_ptr, prev_exception_ptr);

	return *exception_ptr == NULL;
}

///////////////////////////////////////////////////////////
/// FIBER ENTRY POINT
///////////////////////////////////////////////////////////

/**
 * The main entry point for the Fiber.
 *
 * Fibers are containers for coroutine execution. A single fiber can run multiple coroutines.
 * There are three types of fibers:
 * Main, Scheduler, and Regular.
 * The Main fiber is the primary execution thread that exists at startup.
 * The Scheduler fiber is responsible solely for managing the event loop.
 * The Regular fiber runs both scheduler tasks and coroutines.
 *
 * @param transfer Control transfer context
 */
ZEND_STACK_ALIGNED void fiber_entry(zend_fiber_transfer *transfer)
{
	bool need_bailout_all_coroutines = false;

	if (UNEXPECTED(transfer->flags & ZEND_FIBER_TRANSFER_FLAG_BAILOUT)) {
		ZEND_ASSERT(ZEND_ASYNC_CURRENT_COROUTINE == ZEND_ASYNC_SCHEDULER && "The bailout flag can be passed at startup only to the Scheduler");
		need_bailout_all_coroutines = true;
		transfer->flags = 0;
	}

	ZEND_ASSERT(!transfer->flags && "No flags should be set on initial transfer");

	transfer->context = NULL;

	/* The INI value, not EG(error_reporting), which the @ operator lowers. A
	 * directive that was never set has no value and means E_ALL, as in
	 * OnUpdateErrorReporting(); zend_ini_str() would report it as "". */
	const zend_string *error_reporting_ini = zend_ini_str_ex("error_reporting", sizeof("error_reporting") - 1, false, NULL);
	const zend_long error_reporting = error_reporting_ini != NULL
		? ZEND_STRTOL(ZSTR_VAL(error_reporting_ini), NULL, 10)
		: E_ALL;

	EG(vm_stack) = NULL;
	/* The coroutine that has switched here may run a Fiber of its own, one that is no coroutine. */
	EG(active_fiber) = NULL;

	async_coroutine_t *coroutine = (async_coroutine_t *) ZEND_ASYNC_CURRENT_COROUTINE;
	ZEND_ASSERT(coroutine != NULL && "The current coroutine must be initialized");

	async_fiber_context_t *fiber_context = coroutine->fiber_context;
	ZEND_ASSERT(fiber_context != NULL && "The fiber context must be initialized");
	zend_fiber_context *internal_fiber_context = &fiber_context->context;

	const bool is_scheduler = &coroutine->coroutine == ZEND_ASYNC_SCHEDULER;

	// Allocate VM stack on C stack instead of heap
	char vm_stack_memory[ZEND_FIBER_VM_STACK_SIZE];
	bool *in_scheduler_context = &ZEND_ASYNC_SCHEDULER_CONTEXT;
	zend_async_heartbeat_handler_t *heartbeat_handler = &ZEND_ASYNC_G(heartbeat_handler);

	zend_first_try
	{
		zend_vm_stack stack = (zend_vm_stack) vm_stack_memory;

		// Initialize VM stack structure manually
		// see zend_vm_stack_init()
		stack->top = ZEND_VM_STACK_ELEMENTS(stack);
		stack->end = (zval *) ((char *) vm_stack_memory + ZEND_FIBER_VM_STACK_SIZE);
		stack->prev = NULL;

		// we allocate space for the first call frame, thereby normalizing the stack
		EG(vm_stack) = stack;
		EG(vm_stack_top) = stack->top + ZEND_CALL_FRAME_SLOT;
		EG(vm_stack_end) = stack->end;
		EG(vm_stack_page_size) = ZEND_FIBER_VM_STACK_SIZE;

		zend_execute_data *execute_data = (zend_execute_data *) stack->top;
		memset(execute_data, 0, sizeof(zend_execute_data));

		execute_data->func = &root_function;
		// We store a reference to the first call frame for subsequent VM state switching.
		fiber_context->execute_data = execute_data;

		EG(current_execute_data) = execute_data;
		EG(jit_trace_num) = 0;
		EG(error_reporting) = (int) error_reporting;

#ifdef ZEND_CHECK_STACK_LIMIT
		EG(stack_base) = zend_fiber_stack_base(internal_fiber_context->stack);
		EG(stack_limit) = zend_fiber_stack_limit(internal_fiber_context->stack);
#endif

		if (UNEXPECTED(need_bailout_all_coroutines)) {
			goto to_bailout_all_coroutines;
		}

		if (EXPECTED(false == is_scheduler)) {
			FIBER_DEBUG("Execute primary coroutine %p in Fiber %p\n", coroutine, EG(current_fiber_context));
			async_coroutine_execute(coroutine);
		}

		bool has_handles = true;
		bool has_next_coroutine = true;
		bool was_executed = false;
		switch_status status = COROUTINE_NOT_EXISTS;

		const circular_buffer_t *coroutine_queue = &ASYNC_G(coroutine_queue);
		circular_buffer_t *resumed_coroutines = &ASYNC_G(resumed_coroutines);
		HashTable *const deadlock_channels = &ASYNC_G(deadlock_channels);
		const unsigned int *const active_event_count = &ZEND_ASYNC_G(active_event_count);
		zend_coroutine_t **acting_coroutine = &ZEND_ASYNC_ACTING_COROUTINE;

		do {

			TRY_HANDLE_EXCEPTION();

			*in_scheduler_context = true;
			*acting_coroutine = NULL;

			ZEND_ASSERT(circular_buffer_is_not_empty(resumed_coroutines) == 0 && "resumed_coroutines should be 0");

			if (*heartbeat_handler) {
				(*heartbeat_handler)();
				TRY_HANDLE_EXCEPTION();
			}

			execute_microtasks();
			TRY_HANDLE_EXCEPTION();

			has_next_coroutine = circular_buffer_count(coroutine_queue) > 0;

			/* Reactor throttle for the main scheduler loop. When there is
			 * no runnable coroutine we MUST tick (uv_run UV_RUN_ONCE
			 * blocks until something happens, that's the only way out).
			 * When there ARE runnable coroutines, every iteration would
			 * otherwise call uv_run(NOWAIT) → epoll_pwait → io_uring_enter
			 * just to discover nothing new since the last tick.
			 *
			 * For micro-coroutines (HTTP/2 hello-world: 32 stream handlers
			 * finish in single-digit microseconds each), the per-iteration
			 * tick costs more than the coroutine itself — measured 23x
			 * more syscalls than the suspend-based path which is throttled
			 * via REACTOR_CHECK_INTERVAL in scheduler_next_tick.
			 *
			 * Use CLOCK_MONOTONIC_COARSE: ~5ns vs ~25ns vdso for hrtime,
			 * with 4-10ms granularity (depends on CONFIG_HZ). The
			 * granularity itself is the throttle window — comparing
			 * `coarse_now == last_coarse_tick` skips reactor until the
			 * kernel's jiffies counter advances. Non-Linux: behaviour
			 * unchanged (no throttle, same as before). */
			bool need_reactor = !has_next_coroutine;
#if defined(__linux__) && defined(CLOCK_MONOTONIC_COARSE)
			static __thread uint64_t last_coarse_tick_ns = 0;
			if (!need_reactor) {
				struct timespec ts;
				clock_gettime(CLOCK_MONOTONIC_COARSE, &ts);
				const uint64_t now_ns = (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
				if (now_ns != last_coarse_tick_ns) {
					last_coarse_tick_ns = now_ns;
					need_reactor = true;
				}
			}
#else
			need_reactor = true;
#endif

			if (need_reactor) {
				/* Skip blocking when only hidden events are alive AND a
				 * soft-timer channel is awaiting global deadlock resolution.
				 * deadlock_channels is empty in the common case → short-circuits
				 * before the TSRM-resolved active_event_count read. */
				const bool no_wait = has_next_coroutine
					|| is_script_over()
					|| only_zombies_left()
					|| (zend_hash_num_elements(deadlock_channels) > 0
						&& *active_event_count == 0);
				has_handles = ZEND_ASYNC_REACTOR_EXECUTE(no_wait);
			}

			if (circular_buffer_is_not_empty(resumed_coroutines)) {
				process_resumed_coroutines();
			}

			TRY_HANDLE_EXCEPTION();

			*in_scheduler_context = false;

			if (EXPECTED(has_next_coroutine)) {
				status = execute_next_coroutine_from_fiber(is_scheduler ? NULL : transfer, fiber_context);
				was_executed = status != COROUTINE_NOT_EXISTS;

				if (UNEXPECTED(status == SHOULD_BE_EXIT)) {
					break;
				}

				if (UNEXPECTED(status == COROUTINE_BAILOUT)) {
					if (is_scheduler) {
						need_bailout_all_coroutines = true;
					} else {
						/* Propagate bailout flag so switch_to_scheduler passes it to the scheduler fiber. */
						transfer->flags = ZEND_FIBER_TRANSFER_FLAG_BAILOUT;
					}
					break;
				}

			} else if (is_scheduler) {
				// The scheduler continues running even if there are no coroutines in the queue to execute.
				was_executed = false;
			} else {
				// There are no more coroutines in the execution queue;
				// perhaps we should terminate this Fiber.

				// If the Fiber context pool is not empty, we can return the Fiber context to the pool.
				// and then switch to the scheduler.
				if (return_fiber_to_pool(fiber_context)) {
					if (UNEXPECTED(switch_to_scheduler(NULL))) {
						transfer->flags = ZEND_FIBER_TRANSFER_FLAG_BAILOUT;
						break;
					}
					async_coroutine_t *next_coroutine = (async_coroutine_t *) ZEND_ASYNC_CURRENT_COROUTINE;

					if (UNEXPECTED(next_coroutine == NULL)) {
						break;
					}

					next_coroutine->fiber_context = fiber_context;
					FIBER_DEBUG("Execute coroutine %p in Fiber %p\n", next_coroutine, EG(current_fiber_context));
					was_executed = true;
					async_coroutine_execute(next_coroutine);
				} else {
					break;
				}
			}

			TRY_HANDLE_EXCEPTION();

			/* Only background coroutines are left and nothing can wake one: the script is over. Not
			 * gated on an empty queue: a hidden timer resuming one may keep it from ever emptying. */
			if (UNEXPECTED(only_background_coroutines_left())) {
				if (UNEXPECTED(end_background_coroutines(
							false == was_executed && circular_buffer_is_empty(coroutine_queue)))) {
					break;
				}
			}

			if (UNEXPECTED(false == has_handles && false == was_executed && live_coroutines() > 0 &&
						   circular_buffer_is_empty(coroutine_queue) &&
						   circular_buffer_is_empty(&ASYNC_G(microtasks)) && resolve_deadlocks())) {
				break;
			}

			/* Events are still awaited, but only by zombies. Without events it is a deadlock, resolved above. */
			if (has_handles && false == was_executed && circular_buffer_is_empty(coroutine_queue)
				&& circular_buffer_is_empty(&ASYNC_G(microtasks)) && UNEXPECTED(only_zombies_left())) {
				cancel_zombies();
				TRY_HANDLE_EXCEPTION();
			}

		} while (zend_hash_num_elements(&ASYNC_G(coroutines)) > 0 ||
				 circular_buffer_is_not_empty(&ASYNC_G(microtasks)) ||
				 (ZEND_ASYNC_REACTOR_LOOP_ALIVE() && false == is_script_over()));

to_bailout_all_coroutines:
		if (UNEXPECTED(need_bailout_all_coroutines)) {
			bailout_all_coroutines();
		}
	}
	zend_catch
	{
		fiber_context->flags |= ZEND_FIBER_FLAG_BAILOUT;
		transfer->flags = ZEND_FIBER_TRANSFER_FLAG_BAILOUT;
		*in_scheduler_context = false;

		/* The frames of the calls that were cut lie in vm_stack_memory. The engine tells the observers of these calls
		 * that they have ended, but only after this function has returned. */
		if (UNEXPECTED(ZEND_OBSERVER_ENABLED)) {
			zend_observer_fcall_end_all();
		}
	}
	zend_end_try();

	// The scheduler loop has ended: nothing is left for the grace to wait for. Other fibers
	// leave this function too (one the fiber pool does not take back), while coroutines run.
	if (is_scheduler) {
		async_shutdown_timer_stop();
	}

	// At this point, the fiber is finishing and should properly transfer control back.

	// If the fiber's return target is already defined, do nothing.
	if (transfer->context != NULL) {
		return;
	}

	// If the fiber is not the scheduler, we must switch to the scheduler.
	if (false == is_scheduler) {
		// If the fiber is not the scheduler, we must switch to the scheduler.
		// The transfer value must be NULL, as we are not transferring any value.
		switch_to_scheduler(transfer);
		return;
	}

	// It's the scheduler fiber, so we must finalize it.
	// The do-while above may exit while libuv still has pending close-callbacks for handles that were
	// uv_close()'d but whose completion has not run yet. Drain them with a few UV_RUN_NOWAIT ticks.
	for (int i = 0; i < 8 && ZEND_ASYNC_REACTOR_LOOP_ALIVE(); ++i) {
		ZEND_ASYNC_REACTOR_EXECUTE(true);
	}

	/* An operation that is under way still ends, such as a write that a coroutine has not waited for. A thread of libuv
	 * may read a file for a coroutine that is gone: the shutdown of the reactor waits for that one longer. */
	const zend_hrtime_t drain_deadline = zend_hrtime() + (zend_hrtime_t) 5 * ZEND_NANO_IN_SEC;

	while (UNEXPECTED(libuv_reactor_has_requests()) && zend_hrtime() < drain_deadline) {
		usleep(1000);
		ZEND_ASYNC_REACTOR_EXECUTE(true);
	}

	/* A handle that is left when every object is gone is a leak: a debug build prints it when it closes the loop. */

	fiber_pool_cleanup();

	zend_object *exit_exception = ZEND_ASYNC_EXIT_EXCEPTION;

	async_scheduler_dtor();

	if (EG(exception) != NULL && exit_exception != NULL) {
		if (UNEXPECTED(EG(exception) != exit_exception)) {
			zend_exception_set_previous(EG(exception), exit_exception);
		}

		// ZEND_ASYNC_EXIT_EXCEPTION owns its reference: the new exit exception goes into the global, not
		// into the local, otherwise the added reference has no owner.
		ZEND_ASYNC_EXIT_EXCEPTION = EG(exception);
		GC_ADDREF(EG(exception));
		zend_clear_exception();
	} else if (exit_exception != NULL) {
		// The rethrow moves the global's reference into EG(exception), so the global must let it go.
		ZEND_ASYNC_EXIT_EXCEPTION = NULL;
		async_rethrow_exception(exit_exception);
	}

	return_to_main(transfer);

	// Free VM stack
	zend_vm_stack stack = EG(vm_stack);

	// Destroy the VM stack associated with the fiber context.
	// Except for the first segment, which is located directly in the fiber's stack.
	while (stack != NULL && stack->prev != NULL) {
		zend_vm_stack prev = stack->prev;
		efree(stack);
		stack = prev;
	}

	EG(vm_stack) = NULL;
}
