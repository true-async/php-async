<?php

/** @generate-class-entries */

namespace Async;

interface Awaitable {}

interface Completable extends Awaitable {
    public function cancel(?AsyncCancellation $cancellation = null): void;
    public function isCompleted(): bool;
    public function isCancelled(): bool;
}

/**
 * @not-serializable
 */
final class Timeout implements Completable
{
    private function __construct() {}

    public function cancel(?AsyncCancellation $cancellation = null): void {}

    public function isCompleted(): bool {}

    public function isCancelled(): bool {}
}

/**
 * Returns the current Coroutine.
 *
 * @return Coroutine
 */
function spawn(callable $task, mixed ... $args): Coroutine {}

/**
 * Returns the current Coroutine.
 *
 * @return Coroutine
 */
function spawn_with(ScopeProvider $provider, callable $task, mixed ... $args): Coroutine {}

/**
 * Suspends the execution of a Coroutine until the Scheduler takes control.
 */
function suspend(): void {}

/**
 * Execute the provided closure in non-cancellable mode.
 */
function protect(\Closure $closure): mixed {}

function await(Completable $awaitable, ?Completable $cancellation = null): mixed {}

function await_any_or_fail(iterable $triggers, ?Awaitable $cancellation = null): mixed {}

function await_first_success(iterable $triggers, ?Awaitable $cancellation = null): mixed {}

function await_all_or_fail(iterable $triggers, ?Awaitable $cancellation = null, bool $preserveKeyOrder = true): array {}

function await_all(iterable $triggers, ?Awaitable $cancellation = null, bool $preserveKeyOrder = true, bool $fillNull = false): array {}

function await_any_of_or_fail(int $count, iterable $triggers, ?Awaitable $cancellation = null, bool $preserveKeyOrder = true): array {}

function await_any_of(int $count, iterable $triggers, ?Awaitable $cancellation = null, bool $preserveKeyOrder = true, bool $fillNull = false): array {}

function delay(int $ms): void {}

/**
 * Returns the number of CPUs available to the current process.
 *
 * Honours cgroup CPU quotas, sched_setaffinity, and similar limits — the
 * value libuv recommends for thread-pool / worker sizing. Always >= 1.
 */
function available_parallelism(): int {}

/**
 * Runtime statistics for coroutines, fibers, and scheduler queues.
 *
 * Returns an associative array with snapshots of the scheduler's
 * internal counters. Cheap (no allocations, no locks) — safe to call
 * from a hot path or HTTP handler.
 *
 *  - `coroutines_total`        — coroutines in the active coroutine map
 *                                (alive but possibly suspended)
 *  - `coroutines_active`       — running + queued coroutines, decremented
 *                                when a coroutine completes
 *  - `microtasks_queue`        — pending microtasks (deferred-but-soon)
 *  - `coroutine_queue`         — coroutines waiting for a free fiber
 *  - `resumed_queue`           — coroutines resumed by I/O completion,
 *                                pending scheduler pickup
 *  - `fiber_pool_count`        — fibers currently parked in the reuse pool
 *  - `fiber_pool_capacity`     — pool ring-buffer capacity (grows when
 *                                queue demands more fibers than the pool
 *                                holds)
 *  - `fiber_pool_min`          — `ASYNC_FIBER_POOL_SIZE` — minimum slots
 *                                kept warm regardless of demand
 *  - `fiber_stack_size`        — default C stack reservation per fiber
 *                                (`EG(fiber_stack_size)`); virtual bytes
 *                                — only touched pages are resident
 *  - `fiber_pool_virtual_bytes`— `fiber_pool_count * fiber_stack_size`,
 *                                upper bound on virtual VM committed by
 *                                pooled fibers
 */
function runtime_stats(): array {}

/**
 * Immutable point-in-time snapshot of process and system CPU counters.
 *
 * All time-valued fields are monotonically growing nanosecond counters with an
 * implementation-defined origin. Single values are not directly meaningful —
 * compute deltas between two snapshots taken at different moments to derive
 * CPU usage. See {@see Async\cpu_usage()} for a ready-made delta helper.
 *
 * Cross-platform: identical fields and semantics on Linux and Windows.
 *
 *  - wallNs          monotonic wall-clock time at the moment of capture.
 *  - processUserNs   total user-mode CPU time consumed by all threads of this process.
 *  - processSystemNs total kernel-mode CPU time consumed by all threads of this process.
 *  - systemIdleNs    total idle time across all logical CPUs of the host.
 *  - systemBusyNs    total non-idle time across all logical CPUs of the host
 *                    (user + system + nice + irq + softirq + steal).
 *  - cpuCount        number of logical CPUs visible to the OS at capture time.
 *
 * Note: inside containers `systemIdleNs` / `systemBusyNs` reflect the host, not
 * the cgroup. For per-process backpressure prefer the `process*` fields, which
 * automatically account for affinity and cgroup CPU throttling.
 *
 * @strict-properties
 * @not-serializable
 */
final class CpuSnapshot
{
    public readonly int $wallNs;
    public readonly int $processUserNs;
    public readonly int $processSystemNs;
    public readonly int $systemIdleNs;
    public readonly int $systemBusyNs;
    public readonly int $cpuCount;

    private function __construct() {}

    /**
     * Capture a fresh CPU snapshot.
     */
    public static function now(): CpuSnapshot {}
}

/**
 * Compute CPU usage since the previous call, with percentages already derived.
 * Convenient for telemetry loops.
 *
 * The function keeps a per-process internal "previous" snapshot. The first call
 * stores the snapshot and returns zeros; every subsequent call returns the
 * delta against the previously stored snapshot and replaces it.
 *
 * Returns:
 *   [
 *     'process_cores'   => float, // 0..cpuCount, multi-core factor
 *     'process_percent' => float, // 0..100, share of total machine capacity
 *     'system_percent'  => float, // 0..100, total host CPU utilisation
 *     'cpu_count'       => int,
 *     'interval_sec'    => float, // wall-clock duration between snapshots
 *     'loadavg'         => array{0:float,1:float,2:float}|null, // null on Windows
 *   ]
 *
 * Note: state is global per process. If you need multiple independent
 * telemetry consumers, take {@see CpuSnapshot::now()} snapshots and compute
 * deltas yourself.
 */
function cpu_usage(): array {}

/**
 * Returns the system load averages over the last 1, 5, and 15 minutes,
 * or null if the platform does not provide load average (Windows).
 *
 * Load average is the average length of the kernel run-queue, which is a
 * different metric from CPU utilisation. On a 4-core machine a sustained
 * load of 4.0 means the run-queue is, on average, fully populated.
 *
 * @return array{0:float,1:float,2:float}|null
 */
function loadavg(): ?array {}

/**
 * Creates a cancellation token that trips after $ms.
 *
 * The token does nothing on its own — calling timeout() and letting the time pass throws nothing. It only
 * has an effect once it is handed to an operation as a cancellation argument:
 *
 *     await($coroutine, timeout(2000));
 *
 * When it trips, the awaited operation is cancelled, so the caller sees OperationCanceledException with a
 * TimeoutException as its getPrevious(). It is not a TimeoutException itself.
 */
function timeout(int $ms): Awaitable {}

/**
 * Returns the context of the current Scope.
 *
 * Values set here are visible to every coroutine below this Scope, because find() walks up the Scope
 * chain. At top level this is the main Scope, so it returns the same object as root_context().
 */
function current_context(): Context {}

/**
 * Returns the context of the current coroutine.
 *
 * Unlike current_context(), this one belongs to the coroutine alone and is not inherited by anybody.
 */
function coroutine_context(): Context {}

/**
 * Returns the current coroutine.
 */
function current_coroutine(): Coroutine {}

/**
 * Adds a finally handler for the current coroutine.
 */
//function finally(\Closure $callback): void {}

/**
 * Returns the context of the main Scope, the root of the Scope tree.
 *
 * Values set here are reachable through find() from every coroutine that inherits from the main Scope,
 * which is all of them except those in a deliberately detached `new Scope()`. Those still reach it by
 * calling root_context() directly.
 */
function root_context(): Context {}

/**
 * Returns the Context of the request-level Scope inherited from the spawning
 * coroutine, or null if none is set. The request scope is assigned by the
 * embedding C code (e.g. an HTTP server) and propagates to all child
 * coroutines automatically.
 */
function request_context(): ?Context {}

/**
 * Returns the list of all coroutines
 *
 * @return Coroutine[]
 */
function get_coroutines(): array {}

/**
 * Iterates over an iterable, calling the callback for each element.
 * The callback receives (value, key) and may return false to stop iteration.
 * Blocks the current coroutine until all iterations complete.
 *
 * If cancelPending is true (default), coroutines spawned inside the callback
 * will be cancelled when the iteration finishes. If false, iterate() will
 * wait for all spawned coroutines to complete before returning.
 */
function iterate(iterable $iterable, callable $callback, int $concurrency = 0, bool $cancelPending = true): void {}

/**
 * Spawn a new OS thread that runs the given closure.
 *
 * @param \Closure      $task       The closure to execute in the new thread.
 * @param bool          $inherit    If true (default), inherit parent's function/class tables.
 * @param \Closure|null $bootloader Optional closure executed in the thread before $task.
 * @return Thread A thread handle that implements Completable.
 */
function spawn_thread(\Closure $task, bool $inherit = true, ?\Closure $bootloader = null): Thread {}

/**
 * Start the graceful shutdown of the Scheduler.
 *
 * Every running coroutine is cancelled with $cancellationError; null selects
 * the default "Graceful shutdown" cancellation. A shutdown already in progress
 * keeps its own cancellation and the argument is ignored.
 */
function graceful_shutdown(?AsyncCancellation $cancellationError = null): void {}

/**
 * Execute an external program.
 * @return Future<array{string, int}>
 */
/*
function exec(
    string $command,
    int $timeout        = 0,
    ?string $cwd        = null,
    ?array $env         = null,
    bool $returnAll     = false
): Future {}
*/


/**
 * OS signal identifiers.
 */
enum Signal: int
{
    case SIGHUP   = 1;
    case SIGINT   = 2;
    case SIGQUIT  = 3;
    case SIGILL   = 4;
    case SIGABRT  = 6;
    case SIGFPE   = 8;
    case SIGKILL  = 9;
    case SIGUSR1  = 10;
    case SIGSEGV  = 11;
    case SIGUSR2  = 12;
    case SIGTERM  = 15;
    case SIGBREAK = 21;
    case SIGABRT2 = 22;
    case SIGWINCH = 28;
}

/**
 * Wait for an OS signal.
 * Returns a Future that resolves with the Signal enum value when the signal is received.
 *
 * @return Future<Signal>
 */
function signal(Signal $signal, ?Completable $cancellation = null): Future {}

/**
 * Circuit breaker states.
 */
enum CircuitBreakerState
{
    /**
     * Service is working normally.
     * All requests are allowed through.
     */
    case ACTIVE;

    /**
     * Service is unavailable.
     * All requests are rejected immediately.
     */
    case INACTIVE;

    /**
     * Testing if service has recovered.
     * Limited requests are allowed through.
     */
    case RECOVERING;
}

/**
 * Circuit breaker state machine.
 *
 * Manages state transitions for service availability.
 * This interface defines HOW to transition between states.
 * Use CircuitBreakerStrategy to define WHEN to transition.
 */
interface CircuitBreaker
{
    /**
     * Get current state.
     */
    public function getState(): CircuitBreakerState;

    /**
     * Transition to ACTIVE state.
     */
    public function activate(): void;

    /**
     * Transition to INACTIVE state.
     */
    public function deactivate(): void;

    /**
     * Transition to RECOVERING state.
     */
    public function recover(): void;
}

/**
 * Circuit breaker strategy interface.
 *
 * Defines WHEN to transition between circuit breaker states.
 * Implement this interface to create custom failure detection logic.
 */
interface CircuitBreakerStrategy
{
    /**
     * Called when an operation succeeds.
     *
     * @param mixed $source The object reporting the event (e.g., Pool)
     */
    public function reportSuccess(mixed $source): void;

    /**
     * Called when an operation fails.
     *
     * @param mixed $source The object reporting the event (e.g., Pool)
     * @param \Throwable $error The error that occurred
     */
    public function reportFailure(mixed $source, \Throwable $error): void;

    /**
     * Check if circuit should attempt recovery.
     *
     * Called periodically when circuit is INACTIVE to determine
     * if it should transition to RECOVERING state.
     */
    public function shouldRecover(): bool;
}