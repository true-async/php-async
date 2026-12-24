<?php

/**
 * TrueAsync extension stubs for PhpStorm.
 *
 * Provides IDE-level type information for the `async` PHP extension.
 *
 * @since      8.6
 * @version    1.0.0
 * @link       https://github.com/true-async/php-async
 */

declare(strict_types=1);

namespace {
    interface Cancellation extends Throwable {}
}

namespace Async {

// ---------------------------------------------------------------------------
// Exceptions & Errors
// ---------------------------------------------------------------------------

/**
 * Exception thrown when a Coroutine is canceled.
 *
 * Code inside the Coroutine must properly handle this exception
 * to ensure graceful termination.
 *
 * @since 8.6
 */
class AsyncCancellation extends \Cancellation {}

/**
 * Exception thrown when an awaited operation is cancelled by a cancellation token.
 *
 * This exception wraps the original reason from the token as `$previous`,
 * allowing the caller to distinguish a token-triggered cancellation from
 * an exception thrown by the awaitable itself.
 *
 * @since 8.6
 */
class OperationCanceledException extends AsyncCancellation {}

/**
 * Common base exception for the async extension.
 *
 * @since 8.6
 */
class AsyncException extends \Exception {}

/**
 * General exception for input/output operations.
 *
 * Can be used with sockets, files, pipes, and other I/O descriptors.
 *
 * @since 8.6
 */
class InputOutputException extends \Exception {}

/**
 * Exception for DNS-related errors: getaddrinfo and getnameinfo.
 *
 * @since 8.6
 */
class DnsException extends \Exception {}

/**
 * Exception thrown when an operation exceeds its time limit.
 *
 * @since 8.6
 */
class TimeoutException extends \Exception {}

/**
 * Exception thrown when a poll operation fails.
 *
 * @since 8.6
 */
class PollException extends \Exception {}

/**
 * Error thrown when a deadlock is detected.
 *
 * @since 8.6
 */
class DeadlockError extends \Error {}

/**
 * Exception thrown when a service is unavailable.
 *
 * Used by the circuit breaker when the circuit is in the INACTIVE state.
 *
 * @since 8.6
 */
class ServiceUnavailableException extends AsyncException {}

/**
 * Exception that aggregates multiple exceptions.
 *
 * Used when several exceptions occur simultaneously, for example in finally handlers.
 *
 * @since 8.6
 */
final class CompositeException extends \Exception
{
    /** @var \Throwable[] */
    private array $exceptions;

    /**
     * Add an exception to the composite.
     */
    public function addException(\Throwable $exception): void {}

    /**
     * Get all aggregated exceptions.
     *
     * @return \Throwable[]
     */
    public function getExceptions(): array {}
}

/**
 * Exception thrown when operating on a closed channel.
 *
 * @since 8.6
 */
class ChannelException extends AsyncException {}

/**
 * Exception thrown when operating on a closed or exhausted pool.
 *
 * @since 8.6
 */
class PoolException extends AsyncException {}

// ---------------------------------------------------------------------------
// Core Interfaces
// ---------------------------------------------------------------------------

/**
 * Marker interface for objects that can be awaited.
 *
 * Only internal classes can implement it; a PHP class that does is a fatal error. To complete an
 * awaitable from PHP code, use {@see Future} with {@see FutureState}.
 *
 * @since 8.6
 */
interface Awaitable {}

/**
 * Interface for objects that represent a completable asynchronous operation.
 *
 * Only internal classes can implement it, see {@see Awaitable}.
 *
 * @since 8.6
 */
interface Completable extends Awaitable
{
    /**
     * Request cancellation of the operation.
     *
     * @param AsyncCancellation|null $cancellation Optional cancellation reason.
     */
    public function cancel(?AsyncCancellation $cancellation = null): void;

    /**
     * Return true if the operation has finished (successfully or with an error).
     */
    public function isCompleted(): bool;

    /**
     * Return true if the operation was cancelled.
     */
    public function isCancelled(): bool;
}

/**
 * Interface for objects that can provide a Scope instance.
 *
 * @since 8.6
 */
interface ScopeProvider
{
    /**
     * Return the Scope, or null if none is available.
     */
    public function provideScope(): ?Scope;
}

/**
 * Strategy interface for controlling how coroutines are enqueued in a Scope.
 *
 * Implement this interface to customise scheduling behaviour before and after
 * a coroutine enters the run-queue.
 *
 * @since 8.6
 */
interface SpawnStrategy extends ScopeProvider
{
    /**
     * Called before the coroutine is enqueued.
     *
     * @param Coroutine $coroutine The coroutine about to be enqueued.
     * @param Scope     $scope     The owning scope.
     * @return array               Arbitrary metadata passed to afterCoroutineEnqueue.
     */
    public function beforeCoroutineEnqueue(Coroutine $coroutine, Scope $scope): array;

    /**
     * Called immediately after the coroutine has been enqueued.
     *
     * @param Coroutine $coroutine The enqueued coroutine.
     * @param Scope     $scope     The owning scope.
     */
    public function afterCoroutineEnqueue(Coroutine $coroutine, Scope $scope): void;
}

// ---------------------------------------------------------------------------
// Circuit Breaker
// ---------------------------------------------------------------------------

/**
 * Circuit breaker states.
 *
 * @since 8.6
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
     * Testing whether the service has recovered.
     * Limited requests are allowed through.
     */
    case RECOVERING;
}

/**
 * Circuit breaker state machine.
 *
 * Manages state transitions for service availability.
 * This interface defines **how** to transition between states.
 * Use {@see CircuitBreakerStrategy} to define **when** to transition.
 *
 * @since 8.6
 */
interface CircuitBreaker
{
    /**
     * Get the current circuit breaker state.
     */
    public function getState(): CircuitBreakerState;

    /**
     * Transition to ACTIVE state (service available).
     */
    public function activate(): void;

    /**
     * Transition to INACTIVE state (service unavailable).
     */
    public function deactivate(): void;

    /**
     * Transition to RECOVERING state (probing for recovery).
     */
    public function recover(): void;
}

/**
 * Circuit breaker strategy interface.
 *
 * Defines **when** to transition between circuit breaker states.
 * Implement this interface to create custom failure-detection logic.
 *
 * @since 8.6
 */
interface CircuitBreakerStrategy
{
    /**
     * Called when an operation succeeds.
     *
     * @param mixed $source The object reporting the event (e.g., {@see Pool}).
     */
    public function reportSuccess(mixed $source): void;

    /**
     * Called when an operation fails.
     *
     * @param mixed      $source The object reporting the event (e.g., {@see Pool}).
     * @param \Throwable $error  The error that occurred.
     */
    public function reportFailure(mixed $source, \Throwable $error): void;

    /**
     * Check if the circuit should attempt to recover.
     *
     * Called periodically while the circuit is INACTIVE to determine
     * whether it should transition to RECOVERING.
     */
    public function shouldRecover(): bool;
}

// ---------------------------------------------------------------------------
// OS Signal Enum
// ---------------------------------------------------------------------------

/**
 * OS signal identifiers.
 *
 * @since 8.6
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

// ---------------------------------------------------------------------------
// Context
// ---------------------------------------------------------------------------

/**
 * Key-value store owned by a Scope and shared by every coroutine running in it.
 *
 * {@see find()}, {@see get()} and {@see has()} read this Context first and then the
 * Contexts of the Scopes above it. A Scope receives a Context only when someone asks
 * for one, so scopes without a Context are skipped rather than ending the search; the
 * search ends at a Scope with no parent, which is the main Scope or one created by
 * `new Scope()`. {@see set()} and {@see unset()} modify this Context in place and
 * return it.
 *
 * @since 8.6
 */
final class Context
{
    /**
     * Find a value by key in this Context, then in the Contexts of the Scopes above it.
     *
     * Returns null when no level holds the key.
     *
     * @param string|object $key
     */
    public function find(string|object $key): mixed {}

    /**
     * Get a value by key in this Context, then in the Contexts of the Scopes above it.
     *
     * @param string|object $key
     * @throws ContextException If the key is not found at any level.
     */
    public function get(string|object $key): mixed {}

    /**
     * Check if a key exists in this Context or in the Contexts of the Scopes above it.
     *
     * @param string|object $key
     */
    public function has(string|object $key): bool {}

    /**
     * Find a value by key in the local (non-inherited) context only.
     *
     * @param string|object $key
     */
    public function findLocal(string|object $key): mixed {}

    /**
     * Get a value by key from the local context only.
     *
     * @param string|object $key
     */
    public function getLocal(string|object $key): mixed {}

    /**
     * Check if a key exists in the local context only.
     *
     * @param string|object $key
     */
    public function hasLocal(string|object $key): bool {}

    /**
     * Set a value by key in this Context.
     *
     * A key already held by this Context is an error unless $replace is true; a key
     * inherited from a Scope above does not count as held.
     *
     * @param string|object $key
     * @param mixed         $value
     * @param bool          $replace Allow replacing a key already held by this Context.
     * @return Context This same Context.
     */
    public function set(string|object $key, mixed $value, bool $replace = false): Context {}

    /**
     * Delete a value by key from this Context; keys held by the Scopes above are left alone.
     *
     * @param string|object $key
     * @return Context This same Context.
     */
    public function unset(string|object $key): Context {}
}

// ---------------------------------------------------------------------------
// Coroutine
// ---------------------------------------------------------------------------

/**
 * Represents a running or suspended asynchronous coroutine.
 *
 * Coroutines are created via {@see spawn()} or {@see Scope::spawn()}.
 * They implement {@see Completable} and can be awaited by other coroutines.
 *
 * @since 8.6
 */
final class Coroutine implements Completable
{
    /**
     * Return the numeric coroutine ID.
     */
    public function getId(): int {}

    /**
     * Mark the coroutine as high-priority and return it.
     *
     * @return Coroutine $this
     */
    public function asHiPriority(): Coroutine {}

    /**
     * Return the local context of this coroutine.
     */
    public function getContext(): Context {}

    /**
     * Return the coroutine result, or null if it has not finished yet.
     */
    public function getResult(): mixed {}

    /**
     * Return the exception that terminated the coroutine, or null if it has
     * not finished or finished successfully.
     *
     * If the coroutine was cancelled, returns an {@see AsyncCancellation}.
     *
     * @throws \RuntimeException If the coroutine is still running.
     */
    public function getException(): mixed {}

    /**
     * Return the backtrace of the suspended coroutine, or null if it is not suspended.
     *
     * @param int $options {@see DEBUG_BACKTRACE_PROVIDE_OBJECT}, {@see DEBUG_BACKTRACE_IGNORE_ARGS}
     * @param int $limit   Maximum number of stack frames (0 = unlimited).
     * @return array<int, array<string, mixed>>|null
     */
    public function getTrace(int $options = DEBUG_BACKTRACE_PROVIDE_OBJECT, int $limit = 0): ?array {}

    /**
     * Return an array with the file and line where the coroutine was spawned.
     *
     * @return array{file: string, line: int}
     */
    public function getSpawnFileAndLine(): array {}

    /**
     * Return the spawn location as a human-readable string.
     */
    public function getSpawnLocation(): string {}

    /**
     * Return an array with the file and line where the coroutine is currently suspended.
     *
     * @return array{file: string, line: int}
     */
    public function getSuspendFileAndLine(): array {}

    /**
     * Return the suspend location as a human-readable string.
     */
    public function getSuspendLocation(): string {}

    /**
     * Return true if the coroutine has been started.
     */
    public function isStarted(): bool {}

    /**
     * Return true if the coroutine is waiting in the run-queue.
     */
    public function isQueued(): bool {}

    /**
     * Return true if the coroutine is actively executing.
     */
    public function isRunning(): bool {}

    /**
     * Return true if the coroutine is currently suspended.
     */
    public function isSuspended(): bool {}

    /**
     * Return true if the coroutine has been cancelled.
     */
    public function isCancelled(): bool {}

    /**
     * Return true if a cancellation has been requested but not yet delivered.
     */
    public function isCancellationRequested(): bool {}

    /**
     * Return true if the coroutine has finished (success, error, or cancellation).
     */
    public function isCompleted(): bool {}

    /**
     * Return debug information about what this coroutine is currently awaiting.
     *
     * @return array<string, mixed>
     */
    public function getAwaitingInfo(): array {}

    /**
     * Request cancellation of the coroutine.
     *
     * @param AsyncCancellation|null $cancellation Optional cancellation reason.
     */
    public function cancel(?AsyncCancellation $cancellation = null): void {}

    /**
     * Register a callback to be executed when the coroutine finishes.
     *
     * @param \Closure $callback Invoked with no arguments after the coroutine completes.
     */
    public function finally(\Closure $callback): void {}
}

// ---------------------------------------------------------------------------
// Scope
// ---------------------------------------------------------------------------

/**
 * Structured-concurrency scope that owns a group of coroutines.
 *
 * A Scope forms a parent–child hierarchy: when a scope is cancelled or
 * disposed, all coroutines it owns are cancelled as well.
 *
 * @since 8.6
 */
final class Scope implements ScopeProvider
{
    /**
     * Create a new Scope that inherits from the given parent scope.
     *
     * If no parent is provided, the new scope inherits from the current one.
     *
     * @param Scope|null $parentScope
     * @return Scope
     */
    public static function inherit(?Scope $parentScope = null): Scope {}

    /** @inheritDoc */
    #[\Override]
    public function provideScope(): Scope {}

    /**
     * Create a root Scope: no parent Scope stands above it.
     *
     * Context lookup from inside stops here, so {@see current_context()}->find() never
     * reaches the main Scope and {@see request_context()} returns null; {@see root_context()}
     * still returns the main Scope's Context. Disposal is not safe by default: coroutines
     * still running when the Scope is disposed are cancelled, until {@see allowZombies()}
     * opts back in. Use {@see inherit()} for a Scope that continues the current one.
     */
    public function __construct() {}

    /**
     * Mark the scope as "not safely disposable" (clear the DISPOSE_SAFELY
     * flag): coroutines outliving the scope are cancelled rather than turned
     * into zombies. Returns the same scope for chaining.
     *
     * @return Scope $this
     */
    public function asNotSafely(): Scope {}

    /**
     * Opt the scope into safe disposal (set the DISPOSE_SAFELY flag):
     * coroutines outliving the scope become zombies instead of being
     * cancelled. Returns the same scope for chaining.
     *
     * A zombie runs on only while the application does: once no active coroutine
     * is left, the zombies that still wait for something are cancelled. Use
     * {@see awaitAfterCancellation()} to wait for them.
     *
     * @return Scope $this
     */
    public function allowZombies(): Scope {}

    /**
     * Spawn a new coroutine inside this scope.
     *
     * @param \Closure  $callable Coroutine body.
     * @param mixed     ...$params Arguments forwarded to the closure.
     * @return Coroutine The new coroutine.
     */
    public function spawn(\Closure $callable, mixed ...$params): Coroutine {}

    /**
     * Cancel all coroutines owned by this scope.
     *
     * @param AsyncCancellation|null $cancellationError Optional cancellation reason.
     */
    public function cancel(?AsyncCancellation $cancellationError = null): void {}

    /**
     * Suspend the current coroutine until all child coroutines have finished.
     *
     * @param Awaitable $cancellation Cancellation token.
     * @throws OperationCanceledException If the cancellation token fires.
     */
    public function awaitCompletion(Awaitable $cancellation): void {}

    /**
     * Await scope completion after cancellation, optionally handling errors.
     *
     * @param callable|null $errorHandler Called for each unhandled child error.
     * @param Awaitable|null $cancellation Cancellation token.
     * @throws OperationCanceledException If the cancellation token fires.
     */
    public function awaitAfterCancellation(?callable $errorHandler = null, ?Awaitable $cancellation = null): void {}

    /**
     * Returns true once the Scope has finished its work: it is cancelled or closed, or no active
     * coroutine is left in it or in its child scopes. Zombie coroutines (see disposeSafely()) do not
     * count.
     *
     * Right after cancel(), dispose() or disposeSafely() this is true even while a coroutine of the
     * Scope still runs, for example cleaning up after catching its cancellation. To wait until the
     * last coroutine has ended, use awaitAfterCancellation().
     */
    public function isFinished(): bool {}

    /**
     * Return true if the scope has been closed.
     */
    public function isClosed(): bool {}

    /**
     * Return true if the scope has been cancelled.
     */
    public function isCancelled(): bool {}

    /**
     * Set a handler invoked when a child coroutine propagates an unhandled exception.
     *
     * @param callable $exceptionHandler
     */
    public function setExceptionHandler(callable $exceptionHandler): void {}

    /**
     * Set an exception handler for child scopes.
     *
     * Setting this handler prevents the exception from propagating further up.
     *
     * @param callable $exceptionHandler
     */
    public function setChildScopeExceptionHandler(callable $exceptionHandler): void {}

    /**
     * Register a callback to be executed when the scope finishes.
     *
     * @param \Closure $callback
     */
    public function finally(\Closure $callback): void {}

    /**
     * Cancel and dispose of the scope immediately.
     */
    public function dispose(): void {}

    /**
     * Dispose of the scope, waiting for in-flight coroutines to finish gracefully.
     */
    public function disposeSafely(): void {}

    /**
     * Dispose of the scope after a timeout, even if coroutines have not finished.
     *
     * @param int $timeout Timeout in milliseconds.
     */
    public function disposeAfterTimeout(int $timeout): void {}

    /**
     * Return all direct child scopes.
     *
     * @return Scope[]
     */
    public function getChildScopes(): array {}
}

// ---------------------------------------------------------------------------
// Future & FutureState
// ---------------------------------------------------------------------------

/**
 * Write-side handle for a {@see Future}.
 *
 * FutureState holds the mutable half of the Future pair: it can be resolved
 * (via {@see complete()}) or rejected (via {@see error()}) exactly once.
 * The matching {@see Future} is the read-only consumer side.
 *
 * ## Cross-thread transfer
 *
 * FutureState is the **only** Future-related object that can be transferred
 * between OS threads. Transferring FutureState also transfers **ownership**:
 * only one thread may call complete()/error() — a second transfer throws.
 *
 * Typical pattern:
 * ```php
 * $state  = new FutureState();
 * $future = new Future($state);          // parent keeps Future (read side)
 *
 * spawn_thread(function() use ($state) { // child gets FutureState (write side)
 *     $state->complete(computeResult()); // wakes parent's await($future)
 * });
 *
 * $result = await($future);
 * ```
 *
 * @template T
 * @since 8.6
 */
final class FutureState
{
    public function __construct() {}

    /**
     * Resolve the Future with a result value.
     *
     * @param T $result
     */
    public function complete(mixed $result): void {}

    /**
     * Reject the Future with an error.
     *
     * @param \Throwable $throwable
     */
    public function error(\Throwable $throwable): void {}

    /**
     * Return true if the Future has already been resolved or rejected.
     */
    public function isCompleted(): bool {}

    /**
     * Do not throw an error that nobody has taken into the scope, and suppress
     * the warning about a Future that was never used.
     */
    public function ignore(): void {}

    /**
     * Return debug information about awaiters of this FutureState.
     *
     * @return array<string, mixed>
     */
    public function getAwaitingInfo(): array {}

    /**
     * Return the file and line where this FutureState was created.
     *
     * @return array{file: string, line: int}
     */
    public function getCreatedFileAndLine(): array {}

    /**
     * Return the creation location as a human-readable string.
     */
    public function getCreatedLocation(): string {}

    /**
     * Return the file and line where this FutureState was completed.
     *
     * @return array{file: string, line: int}
     */
    public function getCompletedFileAndLine(): array {}

    /**
     * Return the completion location as a human-readable string.
     */
    public function getCompletedLocation(): string {}
}

/**
 * Read-side handle for an asynchronous operation.
 *
 * A Future is completed by its paired {@see FutureState}. It can be
 * chained via {@see map()}, {@see catch()}, and {@see finally()}, and
 * awaited inside a coroutine via {@see await()}.
 *
 * @template-covariant T
 * @since 8.6
 */
final class Future implements Completable
{
    /**
     * Create an already-resolved Future.
     *
     * @template Tv
     * @param Tv $value
     * @return Future<Tv>
     */
    public static function completed(mixed $value = null): Future {}

    /**
     * Create an already-rejected Future.
     *
     * @return Future<never>
     */
    public static function failed(\Throwable $throwable): Future {}

    /**
     * Create a Future backed by the given FutureState.
     *
     * @param FutureState<T> $state
     */
    public function __construct(FutureState $state) {}

    /**
     * Return true if the Future has been resolved or rejected.
     */
    public function isCompleted(): bool {}

    /**
     * Return true if the Future was cancelled.
     */
    public function isCancelled(): bool {}

    /**
     * Request cancellation of the Future.
     *
     * @param AsyncCancellation|null $cancellation
     */
    public function cancel(?AsyncCancellation $cancellation = null): void {}

    /**
     * Do not throw an error that nobody has taken into the scope, and suppress
     * the warning about a Future that was never used.
     *
     * @return Future<T>
     */
    public function ignore(): Future {}

    /**
     * Transform the resolved value.
     *
     * The returned Future resolves with the return value of $map, or rejects
     * if $map throws.
     *
     * When the returned Future rejects, nobody takes the error and the Future is
     * destroyed, the exception goes to the scope this method was called in, as
     * one that a coroutine does not catch: Scope::setExceptionHandler(), else
     * set_exception_handler(), else a fatal error. This holds after exit()
     * too; after a fatal error it is only printed. await(), a catch() or
     * ignore() on the returned Future takes it.
     *
     * @template Tr
     * @param callable(T): Tr $map
     * @return Future<Tr>
     */
    public function map(callable $map): Future {}

    /**
     * Handle a rejection.
     *
     * The returned Future resolves with the return value of $catch, or
     * re-rejects if $catch throws.
     *
     * When the returned Future rejects, nobody takes the error and the Future is
     * destroyed, the exception goes to the scope this method was called in, as
     * one that a coroutine does not catch: Scope::setExceptionHandler(), else
     * set_exception_handler(), else a fatal error. This holds after exit()
     * too; after a fatal error it is only printed. await(), a catch() or
     * ignore() on the returned Future takes it.
     *
     * @template Tr
     * @param callable(\Throwable): Tr $catch
     * @return Future<Tr>
     */
    public function catch(callable $catch): Future {}

    /**
     * Attach a callback that runs regardless of success or failure.
     *
     * The returned Future carries the same result as this Future after the
     * callback completes. If the callback throws, the returned Future rejects
     * with that exception.
     *
     * When the returned Future rejects, nobody takes the error and the Future is
     * destroyed, the exception goes to the scope this method was called in, as
     * one that a coroutine does not catch: Scope::setExceptionHandler(), else
     * set_exception_handler(), else a fatal error. This holds after exit()
     * too; after a fatal error it is only printed. await(), a catch() or
     * ignore() on the returned Future takes it.
     *
     * @param callable(): void $finally
     * @return Future<T>
     */
    public function finally(callable $finally): Future {}

    /**
     * Suspend the current coroutine until this Future is settled.
     *
     * @param Completable|null $cancellation Optional cancellation token.
     * @return T
     * @throws \Throwable If the Future was rejected.
     * @throws OperationCanceledException If the cancellation token fires.
     */
    public function await(?Completable $cancellation = null): mixed {}

    /**
     * Return debug information about awaiters of this Future.
     *
     * @return array<string, mixed>
     */
    public function getAwaitingInfo(): array {}

    /**
     * Return the file and line where this Future was created.
     *
     * @return array{file: string, line: int}
     */
    public function getCreatedFileAndLine(): array {}

    /**
     * Return the creation location as a human-readable string.
     */
    public function getCreatedLocation(): string {}

    /**
     * Return the file and line where this Future was completed.
     *
     * @return array{file: string, line: int}
     */
    public function getCompletedFileAndLine(): array {}

    /**
     * Return the completion location as a human-readable string.
     */
    public function getCompletedLocation(): string {}
}

// ---------------------------------------------------------------------------
// Timeout
// ---------------------------------------------------------------------------

/**
 * A one-shot cancellable timer that implements {@see Completable}.
 *
 * Obtain a Timeout via {@see timeout()}.
 *
 * @since 8.6
 */
final class Timeout implements Completable
{
    private function __construct() {}

    /** @inheritDoc */
    public function cancel(?AsyncCancellation $cancellation = null): void {}

    /** @inheritDoc */
    public function isCompleted(): bool {}

    /** @inheritDoc */
    public function isCancelled(): bool {}
}

// ---------------------------------------------------------------------------
// Thread Exceptions
// ---------------------------------------------------------------------------

/**
 * Wraps an exception that originated in a child thread.
 * The original exception is accessible via getRemoteException().
 * @since 8.6
 */
class RemoteException extends AsyncException
{
    private ?\Throwable $remoteException = null;
    private string $remoteClass = '';

    /** Get the original exception from the child thread. */
    public function getRemoteException(): ?\Throwable {}

    /** Get the class name of the original exception in the child thread. */
    public function getRemoteClass(): string {}
}

/**
 * Thrown when data transfer between threads fails.
 * @since 8.6
 */
class ThreadTransferException extends AsyncException {}

// ---------------------------------------------------------------------------
// Thread
// ---------------------------------------------------------------------------

/**
 * Represents a running OS thread.
 *
 * Obtain a Thread via {@see spawn_thread()}.
 * Each thread has its own PHP runtime (TSRM) and event loop.
 *
 * Data transfer between threads follows deep-copy semantics:
 * scalars, arrays, objects with declared properties, Closures, WeakReference,
 * WeakMap, and FutureState are transferable. stdClass, PHP references, and
 * resources are not — attempting to transfer them throws ThreadTransferException.
 *
 * @since 8.6
 */
final class Thread implements Completable
{
    private function __construct() {}

    /**
     * Return true if the thread is currently running.
     */
    public function isRunning(): bool {}

    /**
     * Return true if the thread has completed execution.
     */
    public function isCompleted(): bool {}

    /**
     * Return true if the thread was cancelled.
     */
    public function isCancelled(): bool {}

    /**
     * Returns the thread result when finished.
     * If the thread is not finished, returns null.
     */
    public function getResult(): mixed {}

    /**
     * Returns the thread exception when finished.
     * If the thread is not finished, returns null.
     */
    public function getException(): mixed {}

    /**
     * Cancel the thread.
     */
    public function cancel(?AsyncCancellation $cancellation = null): void {}

    /**
     * Define a callback to be executed when the thread is finished.
     */
    public function finally(\Closure $callback): void {}
}

// ---------------------------------------------------------------------------
// SharedTable
// ---------------------------------------------------------------------------

/**
 * A table in memory shared by every thread of the process.
 *
 * Rows have a fixed size: the columns are declared first, create() allocates the whole table,
 * and strings are stored inside the row. A table is passed to another thread like any value,
 * captured by the closure it runs or sent through a ThreadChannel, and each thread reads and
 * writes the same memory.
 *
 * Every operation on one row is atomic; there is none over several rows. No operation suspends
 * the coroutine.
 */
final class SharedTable implements \Iterator, \Countable
{
    public const TYPE_INT = 1;

    public const TYPE_FLOAT = 2;

    public const TYPE_STRING = 3;

    /**
     * @param int $size Rows the table can hold
     */
    public function __construct(int $size) {}

    /**
     * Declare a column. Only before create().
     *
     * @param int $size Bytes a string column holds; ignored for the other types
     * @return bool Always true: a failure throws
     */
    public function column(string $name, int $type, int $size = 0): bool {}

    /**
     * Allocate the table. The system gives it real memory page by page, as rows are first written.
     *
     * With $evict an insert into a full table never fails: it deletes an expired row, or else
     * another one. Rows used lately usually stay, and a new row counts as used from the first
     * time it is read or written again; still any row may vanish, so what must not, such as a
     * lock, belongs in a table without it. foreach and cmpset() do not count as use.
     *
     * @return bool Always true: a failure throws
     */
    public function create(bool $evict = false): bool {}

    /**
     * Write a row. Columns left out keep their value, or are 0, 0.0 and '' in a new row.
     * Each value is converted to the type of its column as by a cast.
     *
     * @param string $key 1 to 63 bytes
     * @param float $ttl Seconds the row lives; 0 for no limit, which also lifts an earlier one
     * @return bool false when the key is new and the table is full and does not evict
     * @throws \ValueError when a column does not exist or a string does not fit its column
     */
    public function set(string $key, array $values, float $ttl = 0): bool {}

    /**
     * Write a row only if the key is not there.
     *
     * @return bool false when the key exists or the table is full and does not evict
     */
    public function add(string $key, array $values, float $ttl = 0): bool {}

    /**
     * Write columns of an existing row.
     *
     * @param float|null $ttl Null keeps the time to live, 0 lifts it
     */
    public function update(string $key, array $values, ?float $ttl = null): bool {}

    /**
     * Write columns of a row only if the expected ones still hold the given values.
     *
     * In a table that evicts this does not count as use of the row, nor does renewing its time so;
     * exists() does.
     *
     * @param float|null $ttl Null keeps the time to live, 0 lifts it
     */
    public function cmpset(string $key, array $expected, array $values, ?float $ttl = null): bool {}

    /**
     * The row as an array, or the value of one column. False when the key is not there.
     */
    public function get(string $key, ?string $column = null): array|int|float|string|false {}

    /**
     * Read a row, or one of its columns, and delete the row in the same step.
     */
    public function getdel(string $key, ?string $column = null): array|int|float|string|false {}

    public function del(string $key): bool {}

    /**
     * Delete a row only if the expected columns still hold the given values.
     */
    public function cmpdel(string $key, array $expected): bool {}

    public function exists(string $key): bool {}

    /**
     * Add to a number and return the result. A missing row is created. The time to live of an
     * existing row does not change.
     *
     * @param float $ttl Time to live of the row when it is created here; 0 for no limit
     * @return int|float|false false when the key is new and the table is full and does not evict
     */
    public function incr(string $key, string $column, int|float $by = 1, float $ttl = 0): int|float|false {}

    public function decr(string $key, string $column, int|float $by = 1, float $ttl = 0): int|float|false {}

    /**
     * Set the time to live of a row, in seconds from now; 0 lifts it.
     */
    public function expire(string $key, float $ttl): bool {}

    /**
     * Seconds a row still has to live, null when it has no limit, false when it is not there.
     */
    public function ttl(string $key): float|null|false {}

    /**
     * Delete the rows whose time is over. An expired row is invisible without it and its place
     * is reused, but it takes a place and count() includes it until then.
     *
     * An insert into a full table does it by itself where it has to.
     *
     * @return int Rows deleted
     */
    public function purge(): int {}

    /**
     * Delete every row.
     */
    public function clear(): void {}

    /**
     * Rows in the table.
     */
    public function count(): int {}

    /**
     * Rows the table can hold.
     */
    public function getSize(): int {}

    /**
     * Bytes the table reserves. It takes real memory page by page, as rows are first written.
     */
    public function getMemorySize(): int {}

    public function rewind(): void {}

    public function valid(): bool {}

    public function current(): array {}

    public function key(): string {}

    public function next(): void {}
}

// ---------------------------------------------------------------------------
// ThreadChannel
// ---------------------------------------------------------------------------

/**
 * Exception thrown when operating on a closed or exhausted thread channel.
 *
 * @since 8.6
 */
class ThreadChannelException extends AsyncException {}

/**
 * Thread-safe buffered channel for message passing between OS threads.
 *
 * Unlike {@see Channel} (coroutine-only, single-thread), ThreadChannel uses
 * persistent shared memory and a pthread mutex so that send() and recv() can
 * be called concurrently from different OS threads.
 *
 * Each value is deep-copied into shared memory on send() and back into the
 * receiving thread's heap on recv(). The same transfer rules apply as for
 * {@see spawn_thread()}: stdClass, PHP references, and resources are rejected
 * with {@see ThreadTransferException}.
 *
 * Always buffered (capacity ≥ 1). Rendezvous semantics (capacity = 0) are
 * not supported.
 *
 * A ThreadChannel handle may itself be transferred via spawn_thread() so
 * that multiple threads share the same underlying channel.
 *
 * @since 8.6
 */
final class ThreadChannel implements Awaitable, \Countable
{
    /**
     * Create a new thread-safe channel.
     *
     * @param int $capacity Buffer size (must be ≥ 1, default 16).
     */
    public function __construct(int $capacity = 16) {}

    /**
     * Send a value into the channel.
     *
     * Suspends the current coroutine until buffer space is available (if the
     * buffer is full). The value is deep-copied into persistent shared memory.
     *
     * @param mixed            $value
     * @param Completable|null $cancellationToken Optional cancellation token.
     * @throws ThreadChannelException      If the channel is closed.
     * @throws ThreadTransferException     If the value cannot be transferred.
     * @throws OperationCanceledException  If the cancellation token fires.
     */
    public function send(mixed $value, ?Completable $cancellationToken = null): void {}

    /**
     * Receive a value from the channel.
     *
     * Suspends the current coroutine until a value is available or the channel
     * is closed. Returns any buffered values before throwing on close.
     *
     * @param Completable|null $cancellationToken Optional cancellation token.
     * @return mixed The received value (copied into the current thread's heap).
     * @throws ThreadChannelException      If the channel is closed and empty.
     * @throws OperationCanceledException  If the cancellation token fires.
     */
    public function recv(?Completable $cancellationToken = null): mixed {}

    /**
     * Close the channel.
     *
     * After closing:
     * - {@see send()} immediately throws {@see ThreadChannelException}.
     * - {@see recv()} drains remaining buffered values, then throws.
     * - All coroutines/threads suspended in send() or recv() are woken
     *   with {@see ThreadChannelException}.
     *
     * Calling close() more than once is a safe no-op.
     */
    public function close(): void {}

    /**
     * Return true if the channel has been closed.
     */
    public function isClosed(): bool {}

    /**
     * Return the channel capacity set at construction.
     */
    public function capacity(): int {}

    /**
     * Return the number of values currently buffered.
     */
    public function count(): int {}

    /**
     * Return true if no values are currently buffered.
     */
    public function isEmpty(): bool {}

    /**
     * Return true if the buffer is at capacity.
     */
    public function isFull(): bool {}
}

// ---------------------------------------------------------------------------
// ThreadPool
// ---------------------------------------------------------------------------

/**
 * Exception thrown by ThreadPool operations (e.g. submitting to a closed pool).
 *
 * @since 8.6
 */
class ThreadPoolException extends \Exception {}

/**
 * Fixed-size pool of reusable OS worker threads for CPU-bound tasks.
 *
 * Worker threads are created once at construction and remain alive until
 * the pool is closed or cancelled. Tasks submitted via {@see submit()} are
 * transferred to workers through an internal {@see ThreadChannel}; each task
 * returns a {@see Future} that resolves with the return value or rejects with
 * the exception thrown inside the worker.
 *
 * The pool object itself may be transferred between OS threads (shared
 * persistent memory with reference counting), so multiple threads can submit
 * tasks to the same pool concurrently.
 *
 * Task callables and their arguments follow the same deep-copy transfer rules
 * as {@see spawn_thread()}: scalars, arrays, objects with declared properties,
 * Closures, WeakReference, WeakMap, and FutureState are accepted; stdClass,
 * PHP references, and resources are rejected with {@see ThreadTransferException}.
 *
 * @since 8.6
 */
final class ThreadPool
{
    /**
     * Create a pool with a fixed number of worker threads.
     *
     * Workers start immediately. Destroying the ThreadPool object without
     * calling close() or cancel() first triggers a graceful shutdown.
     *
     * @param int           $workers     Number of worker threads. `0` (default) =
     *                                   auto-detect from available CPU parallelism
     *                                   (see {@see available_parallelism()}).
     * @param int           $queueSize   Maximum number of tasks that may wait in
     *                                   the queue. `0` = default (workers × 4).
     *                                   When the queue is full, submit() suspends
     *                                   the caller until a slot opens.
     * @param \Closure|null $bootloader  Optional closure executed once per worker
     *                                   thread on startup, before any task runs.
     *                                   Typical use: register an autoloader. If
     *                                   the bootloader throws, the pool is failed:
     *                                   the task channel is closed and all pending
     *                                   submissions are rejected with
     *                                   CancellationException.
     * @param bool          $coroutine   When true, each submitted task runs inside
     *                                   its own coroutine in the worker's scheduler
     *                                   instead of being invoked synchronously.
     *                                   Enables `await`, channels, and IO inside
     *                                   tasks without blocking the worker thread,
     *                                   and makes cancel() able to interrupt
     *                                   in-flight tasks.
     * @param int           $concurrency Max concurrent task-coroutines per worker
     *                                   (only meaningful when `coroutine: true`).
     *                                   `0` (default) = unlimited. Total pool
     *                                   concurrency = workers × concurrency.
     */
    public function __construct(int $workers = 0, int $queueSize = 0, ?\Closure $bootloader = null, bool $coroutine = false, int $concurrency = 0) {}

    /**
     * Submit a callable for execution in a worker thread.
     *
     * The callable and any extra arguments are deep-copied to the worker.
     * Returns a Future that resolves with the callable's return value, or
     * rejects if the callable throws.
     *
     * @param callable $task    The callable to execute in a worker thread.
     * @param mixed    ...$args Extra arguments passed to the callable.
     * @return Future<mixed>
     * @throws ThreadPoolException     If the pool is closed.
     * @throws ThreadTransferException If the callable or args cannot be transferred.
     */
    public function submit(callable $task, mixed ...$args): Future {}

    /**
     * Apply a callable to each element of an array in parallel.
     *
     * Tasks are distributed across worker threads. Blocks the current
     * coroutine until all tasks complete. Results are returned in the same
     * order as the input array.
     *
     * @param array    $items Input array.
     * @param callable $task  Called with each element; return value is collected.
     * @return array Results indexed the same as $items.
     * @throws ThreadPoolException If the pool is closed.
     */
    public function map(array $items, callable $task): array {}

    /**
     * Gracefully shut down the pool.
     *
     * Rejects new submissions immediately. Already-running tasks complete
     * normally; pending (queued) tasks are cancelled with ThreadPoolException.
     */
    public function close(): void {}

    /**
     * Forcefully stop the pool.
     *
     * Rejects all pending (queued) tasks. In coroutine mode (see the
     * `$coroutine` constructor flag), in-flight tasks are hard-cancelled —
     * their coroutines receive an Async\AsyncCancellation and reject the
     * corresponding Future. In synchronous mode, an already-running task
     * cannot be preempted and runs to completion; workers stop afterwards.
     */
    public function cancel(): void {}

    /**
     * Return true if the pool has been closed or cancelled.
     */
    public function isClosed(): bool {}

    /**
     * Return the number of tasks currently waiting in the queue.
     */
    public function getPendingCount(): int {}

    /**
     * Return the number of tasks currently being executed by workers.
     */
    public function getRunningCount(): int {}

    /**
     * Return the total number of tasks completed since the pool was created.
     *
     * This counter is monotonically increasing and includes both successful
     * and failed tasks.
     */
    public function getCompletedCount(): int {}

    /**
     * Return the number of worker threads that are running now.
     *
     * A worker leaves the count when its thread returns, so a closed pool
     * reports 0 once its workers have drained, and a pool that lost a thread
     * reports one less than it was constructed with.
     */
    public function getWorkerCount(): int {}
}

// ---------------------------------------------------------------------------
// Channel
// ---------------------------------------------------------------------------

/**
 * Concurrency primitive for typed message passing between coroutines.
 *
 * A Channel can be:
 *  - **unbuffered** (`capacity = 0`): rendezvous semantics — send blocks
 *    until a receiver is ready.
 *  - **buffered** (`capacity > 0`): bounded FIFO queue.
 *
 * @since 8.6
 */
final class Channel implements Awaitable, \IteratorAggregate, \Countable
{
    /**
     * Create a new Channel.
     *
     * @param int $capacity 0 = unbuffered; >0 = bounded buffer size.
     * @param int $noProducerTimeout Deadlock timeout (ms) while a receiver is
     *     blocked and no senders are queued. 0 = disabled (default).
     * @param int $noConsumerTimeout Deadlock timeout (ms) while a sender is
     *     blocked and no receivers are queued. 0 = disabled (default).
     * @param bool $hardTimeouts If false (default), the timer is hidden from
     *     the event loop (does not keep it alive); a global resolver may close
     *     the channel sooner. If true, the timer is a real event keeping the
     *     loop alive until it fires.
     */
    public function __construct(
        int $capacity = 0,
        int $noProducerTimeout = 0,
        int $noConsumerTimeout = 0,
        bool $hardTimeouts = false,
    ) {}

    /**
     * Send a value into the channel (blocking).
     *
     * Suspends the current coroutine until the value is consumed (unbuffered)
     * or until a buffer slot is available (buffered).
     *
     * @param mixed            $value
     * @param Completable|null $cancellationToken Optional cancellation token (e.g. timeout(ms)).
     * @throws ChannelException If the channel is closed.
     * @throws OperationCanceledException If the cancellation token fires.
     */
    public function send(mixed $value, ?Completable $cancellationToken = null): void {}

    /**
     * Try to send a value without blocking.
     *
     * @param mixed $value
     * @return bool True if the value was accepted; false if the channel is full or closed.
     */
    public function sendAsync(mixed $value): bool {}

    /**
     * Receive a value from the channel (blocking).
     *
     * Suspends the current coroutine until a value is available.
     *
     * @param Completable|null $cancellationToken Optional cancellation token (e.g. timeout(ms)).
     * @return mixed The received value.
     * @throws ChannelException If the channel is closed and empty.
     * @throws OperationCanceledException If the cancellation token fires.
     */
    public function recv(?Completable $cancellationToken = null): mixed {}

    /**
     * Receive a value without blocking.
     *
     * @return Future<mixed> Resolves to the next available value.
     */
    public function recvAsync(): Future {}

    /**
     * Close the channel.
     *
     * After closing:
     *  - {@see send()} throws {@see ChannelException}.
     *  - {@see recv()} drains remaining buffered values, then throws {@see ChannelException}.
     *  - All waiting coroutines are woken with {@see ChannelException}.
     */
    public function close(): void {}

    /**
     * Return true if the channel has been closed.
     */
    public function isClosed(): bool {}

    /**
     * Return the channel capacity (0 = unbuffered).
     */
    public function capacity(): int {}

    /**
     * Return the number of values the channel currently holds, including values
     * already promised to woken receivers. A diagnostic snapshot, not an
     * admission test.
     */
    public function count(): int {}

    /**
     * Return true if the channel holds no values. A false result does not
     * promise a non-blocking recv(): every held value may already be promised
     * to a woken receiver.
     */
    public function isEmpty(): bool {}

    /**
     * Return true if the buffer holds capacity() values. A false result does not
     * promise sendAsync() will succeed: every free slot may already be promised
     * to a woken sender.
     */
    public function isFull(): bool {}

    /**
     * Return an iterator for foreach support.
     *
     * Yields each received value in order. Iteration ends when the channel
     * is closed and empty.
     *
     * @return \Iterator<int, mixed>
     */
    public function getIterator(): \Iterator {}
}

// ---------------------------------------------------------------------------
// TaskGroup
// ---------------------------------------------------------------------------

/**
 * Task pool with queue and concurrency control.
 *
 * Accepts callables, manages coroutine creation with optional concurrency
 * limits, and collects results keyed by task identifier.
 *
 * @since 8.6
 */
final class TaskGroup implements Awaitable, \Countable, \IteratorAggregate
{
    /**
     * Create a new TaskGroup.
     *
     * @param int|null   $concurrency Maximum concurrent coroutines; null = unlimited.
     * @param Scope|null $scope       Parent scope; null = current scope.
     */
    public function __construct(?int $concurrency = null, ?Scope $scope = null) {}

    /**
     * Spawn a task with an auto-increment key.
     *
     * If the concurrency limit is not reached, a coroutine starts immediately;
     * otherwise the callable is queued.
     *
     * @param callable $task
     * @param mixed    ...$args
     * @throws AsyncException If the group is closed or cancelled.
     */
    public function spawn(callable $task, mixed ...$args): void {}

    /**
     * Spawn a task with an explicit key.
     *
     * @param string|int $key  Result key (must be unique within the group).
     * @param callable   $task
     * @param mixed      ...$args
     * @throws AsyncException If the group is closed, cancelled, or the key is a duplicate.
     */
    public function spawnWithKey(string|int $key, callable $task, mixed ...$args): void {}

    /**
     * Return a Future that resolves with all task results when every task completes.
     *
     * @param bool $ignoreErrors If false, rejects with {@see CompositeException} on any error.
     * @return Future<array<string|int, mixed>>
     */
    public function all(bool $ignoreErrors = false): Future {}

    /**
     * Return a Future that resolves or rejects with the first settled task.
     *
     * Remaining tasks continue running.
     *
     * @return Future<mixed>
     * @throws AsyncException If the group is empty.
     */
    public function race(): Future {}

    /**
     * Return a Future that resolves with the first successfully completed task.
     *
     * Errors are skipped. If all tasks fail, rejects with {@see CompositeException}.
     * Remaining tasks continue running.
     *
     * @return Future<mixed>
     * @throws AsyncException If the group is empty.
     */
    public function any(): Future {}

    /**
     * Return results of already-completed tasks.
     *
     * @return array<string|int, mixed>
     */
    public function getResults(): array {}

    /**
     * Return errors of failed tasks and mark them as handled.
     *
     * @return array<string|int, \Throwable>
     */
    public function getErrors(): array {}

    /**
     * Mark all pending errors as handled without retrieving them.
     */
    public function suppressErrors(): void {}

    /**
     * Cancel all running coroutines and discard queued tasks.
     *
     * Implicitly calls {@see close()}.
     *
     * @param AsyncCancellation|null $cancellation
     */
    public function cancel(?AsyncCancellation $cancellation = null): void {}

    /**
     * Close the group: no new tasks may be added.
     *
     * Running and queued tasks continue normally.
     */
    public function close(): void {}

    /**
     * Dispose of the group's scope, cancelling all coroutines.
     */
    public function dispose(): void {}

    /**
     * Return true if the queue is empty and no coroutines are active.
     *
     * This state may be temporary if the group is not yet closed.
     */
    public function isFinished(): bool {}

    /**
     * Return true if the group has been closed.
     */
    public function isClosed(): bool {}

    /**
     * Return the total number of tasks (queued + running + completed).
     */
    public function count(): int {}

    /**
     * Suspend the current coroutine until all tasks finish.
     *
     * The group **must** be closed before calling this method.
     * Unlike {@see all()}, this method never throws on task errors.
     *
     * @throws AsyncException If the group is not closed.
     */
    public function awaitCompletion(): void {}

    /**
     * Register a callback invoked when the group is closed and all tasks complete.
     *
     * If the group is already in that state, the callback is invoked immediately.
     *
     * @param \Closure $callback Receives the TaskGroup as its argument.
     */
    public function finally(\Closure $callback): void {}

    /**
     * Return an iterator that yields results as tasks complete.
     *
     * Each iteration yields `[$result, null]` on success or `[null, $error]`
     * on failure, keyed by the task key. Errors are marked as handled on
     * delivery. Iteration ends when the group is closed and all tasks are
     * delivered.
     *
     * @return \Iterator<string|int, array{mixed, \Throwable|null}>
     */
    public function getIterator(): \Iterator {}
}

// ---------------------------------------------------------------------------
// TaskSet
// ---------------------------------------------------------------------------

/**
 * Mutable task collection with automatic cleanup.
 *
 * Completed tasks are automatically removed from the set after their results
 * are consumed via {@see joinNext()}, {@see joinAny()}, {@see joinAll()},
 * or foreach iteration. This makes TaskSet ideal for worker-pool patterns
 * where tasks are spawned dynamically and results are processed as they arrive.
 *
 * @since 8.6
 */
final class TaskSet implements Awaitable, \Countable, \IteratorAggregate
{
    /**
     * Create a new TaskSet.
     *
     * @param int|null   $concurrency Maximum concurrent coroutines; null = unlimited.
     * @param Scope|null $scope       Parent scope; null = current scope.
     */
    public function __construct(?int $concurrency = null, ?Scope $scope = null) {}

    /**
     * Spawn a task with an auto-increment key.
     *
     * If the concurrency limit is not reached, a coroutine starts immediately;
     * otherwise the callable is queued.
     *
     * @param callable $task
     * @param mixed    ...$args
     * @throws AsyncException If the set is closed or cancelled.
     */
    public function spawn(callable $task, mixed ...$args): void {}

    /**
     * Spawn a task with an explicit key.
     *
     * @param string|int $key  Result key (must be unique within the set).
     * @param callable   $task
     * @param mixed      ...$args
     * @throws AsyncException If the set is closed, cancelled, or the key is a duplicate.
     */
    public function spawnWithKey(string|int $key, callable $task, mixed ...$args): void {}

    /**
     * Return a Future that resolves or rejects with the first settled task.
     *
     * The completed entry is automatically removed from the set.
     * Each task goes to one Future, in the order of the calls. A Future that got no task
     * waits for the next spawn(), and is rejected with an {@see AsyncException} when the set
     * is closed and has no tasks left.
     * Remaining tasks continue running.
     *
     * @return Future<mixed>
     * @throws AsyncException If the set is empty.
     */
    public function joinNext(): Future {}

    /**
     * Return a Future that resolves with the first successfully completed task.
     *
     * Errors are skipped. If all tasks fail, rejects with {@see CompositeException}.
     * The completed entry is automatically removed from the set.
     * Each task goes to one Future, in the order of the calls. A Future that got no task
     * waits for the next spawn(), and is rejected with an {@see AsyncException} when the set
     * is closed and has no tasks left.
     * Remaining tasks continue running.
     *
     * @return Future<mixed>
     * @throws AsyncException If the set is empty.
     */
    public function joinAny(): Future {}

    /**
     * Return a Future that resolves with all task results.
     *
     * All entries are automatically removed from the set after delivery.
     *
     * @param bool $ignoreErrors If false, rejects with {@see CompositeException} on any error.
     * @return Future<array<string|int, mixed>>
     */
    public function joinAll(bool $ignoreErrors = false): Future {}

    /**
     * Cancel all running coroutines and discard queued tasks.
     *
     * Implicitly calls {@see close()}.
     *
     * @param AsyncCancellation|null $cancellation
     */
    public function cancel(?AsyncCancellation $cancellation = null): void {}

    /**
     * Close the set: no new tasks may be added.
     *
     * Running and queued tasks continue normally.
     */
    public function close(): void {}

    /**
     * Dispose of the set's scope, cancelling all coroutines.
     */
    public function dispose(): void {}

    /**
     * Return true if no coroutines are active and no tasks are queued.
     *
     * This state may be temporary if the set is not yet closed.
     */
    public function isFinished(): bool {}

    /**
     * Return true if the set has been closed.
     */
    public function isClosed(): bool {}

    /**
     * Return the number of tasks currently in the set.
     *
     * Decreases as completed tasks are consumed via join methods or iteration.
     */
    public function count(): int {}

    /**
     * Suspend the current coroutine until all tasks finish.
     *
     * The set **must** be closed before calling this method.
     * Unlike {@see joinAll()}, this method never throws on task errors.
     *
     * @throws AsyncException If the set is not closed.
     */
    public function awaitCompletion(): void {}

    /**
     * Register a callback invoked when the set is closed and all tasks complete.
     *
     * If the set is already in that state, the callback is invoked immediately.
     *
     * @param \Closure $callback Receives the TaskSet as its argument.
     */
    public function finally(\Closure $callback): void {}

    /**
     * Return an iterator that yields results as tasks complete.
     *
     * Each iteration yields `[$result, null]` on success or `[null, $error]`
     * on failure, keyed by the task key. Consumed entries are automatically
     * removed from the set. Iteration ends when the set is closed and all
     * tasks are delivered.
     *
     * @return \Iterator<string|int, array{mixed, \Throwable|null}>
     */
    public function getIterator(): \Iterator {}
}

// ---------------------------------------------------------------------------
// Pool
// ---------------------------------------------------------------------------

/**
 * Generic resource pool with automatic lifecycle management.
 *
 * Resources circulate between an idle buffer and active usage. Implements
 * {@see CircuitBreaker} for service-availability control.
 *
 * @since 8.6
 */
final class Pool implements \Countable, CircuitBreaker
{
    /**
     * Create a new resource pool.
     *
     * @param callable      $factory             Creates a new resource: `fn(): mixed`
     * @param callable|null $destructor          Destroys a resource: `fn(mixed $resource): void`
     * @param callable|null $healthcheck         Background health check: `fn(mixed $resource): bool`
     * @param callable|null $beforeAcquire       Pre-acquire check: `fn(mixed $resource): bool`
     *                                           (false = destroy and fetch next)
     * @param callable|null $beforeRelease       Pre-release hook: `fn(mixed $resource): bool`
     *                                           (false = destroy instead of returning to pool)
     * @param int           $min                 Minimum idle resources pre-created on startup.
     * @param int           $max                 Maximum total resources (idle + active).
     * @param int           $healthcheckInterval Background health-check interval in ms; 0 = disabled.
     */
    public function __construct(
        callable $factory,
        ?callable $destructor = null,
        ?callable $healthcheck = null,
        ?callable $beforeAcquire = null,
        ?callable $beforeRelease = null,
        int $min = 0,
        int $max = 10,
        int $healthcheckInterval = 0,
    ) {}

    /**
     * Acquire a resource, blocking until one is available.
     *
     * @param int $timeout Max wait time in ms; 0 = infinite.
     * @return mixed The acquired resource.
     * @throws PoolException If the pool is closed or the timeout expires.
     */
    public function acquire(int $timeout = 0): mixed {}

    /**
     * Try to acquire a resource without blocking.
     *
     * @return mixed|null The resource, or null if none is immediately available.
     */
    public function tryAcquire(): mixed {}

    /**
     * Release a resource back to the pool.
     *
     * If `$beforeRelease` returns false, the resource is destroyed instead.
     *
     * @param mixed $resource The resource to release.
     */
    public function release(mixed $resource): void {}

    /**
     * Close the pool and destroy all resources.
     *
     * All waiting coroutines are woken with {@see PoolException}.
     */
    public function close(): void {}

    /**
     * Return true if the pool has been closed.
     */
    public function isClosed(): bool {}

    /**
     * Return the total resource count (idle + active).
     */
    public function count(): int {}

    /**
     * Return the number of idle (available) resources.
     */
    public function idleCount(): int {}

    /**
     * Return the number of active (in-use) resources.
     */
    public function activeCount(): int {}

    /**
     * Attach a circuit breaker strategy to control service availability.
     *
     * @param CircuitBreakerStrategy|null $strategy
     */
    public function setCircuitBreakerStrategy(?CircuitBreakerStrategy $strategy): void {}

    /** @inheritDoc */
    public function getState(): CircuitBreakerState {}

    /** @inheritDoc */
    public function activate(): void {}

    /** @inheritDoc */
    public function deactivate(): void {}

    /** @inheritDoc */
    public function recover(): void {}
}

// ---------------------------------------------------------------------------
// FileSystem Watcher
// ---------------------------------------------------------------------------

/**
 * Represents a single filesystem event detected by {@see FileSystemWatcher}.
 *
 * @since 8.6
 */
final readonly class FileSystemEvent
{
    /** Absolute path of the watched file or directory. */
    public string $path;

    /** Name of the file that changed, or null when unavailable. */
    public ?string $filename;

    /** True if the entry was renamed or moved. */
    public bool $renamed;

    /** True if the entry content was modified. */
    public bool $changed;
}

/**
 * Persistent filesystem watcher that buffers events for async iteration.
 *
 * Monitors a file or directory for changes and delivers {@see FileSystemEvent}
 * objects via `foreach` or by awaiting the watcher directly.
 *
 * Two buffering modes:
 *  - **coalesce** (`true`): merge multiple events per file into one.
 *  - **raw** (`false`): deliver every event individually.
 *
 * @since 8.6
 */
final class FileSystemWatcher implements Awaitable, \IteratorAggregate
{
    /**
     * Create a watcher and start monitoring immediately.
     *
     * @param string $path      Absolute or relative path to watch.
     * @param bool   $recursive Watch subdirectories recursively.
     * @param bool   $coalesce  Merge events per file (true) or deliver every event (false).
     */
    public function __construct(string $path, bool $recursive = false, bool $coalesce = true) {}

    /**
     * Stop monitoring and terminate any active iteration.
     *
     * Idempotent — safe to call multiple times.
     */
    public function close(): void {}

    /**
     * Return true if the watcher has been closed.
     */
    public function isClosed(): bool {}

    /**
     * Return an async iterator for `foreach` support.
     *
     * Yields {@see FileSystemEvent} objects as filesystem changes are detected.
     * Suspends when no events are pending; resumes on the next event.
     * Ends when {@see close()} is called or the owning scope is cancelled.
     *
     * @return \Iterator<int, FileSystemEvent>
     */
    public function getIterator(): \Iterator {}
}

// ---------------------------------------------------------------------------
// Global Functions
// ---------------------------------------------------------------------------

/**
 * Spawn a new coroutine in the current scope.
 *
 * @param callable $task     The coroutine body.
 * @param mixed    ...$args  Arguments forwarded to `$task`.
 * @return Coroutine The newly created coroutine (already enqueued).
 */
function spawn(callable $task, mixed ...$args): Coroutine {}

/**
 * Spawn a new coroutine using a custom {@see ScopeProvider}.
 *
 * @param ScopeProvider $provider Provides the target scope.
 * @param callable      $task     The coroutine body.
 * @param mixed         ...$args  Arguments forwarded to `$task`.
 * @return Coroutine
 */
function spawn_with(ScopeProvider $provider, callable $task, mixed ...$args): Coroutine {}

/**
 * Spawn a new OS thread that runs the given closure.
 *
 * The child thread gets its own PHP runtime (TSRM). With OPcache enabled,
 * the parent's compiled code is shared via SHM (near-zero overhead).
 * Without OPcache, a deep copy is performed (TODO).
 *
 * ## Returning values from threads
 *
 * The idiomatic way to return a value from a thread is via {@see FutureState} —
 * the only Future-related object that can cross thread boundaries:
 * ```php
 * $state  = new FutureState();
 * $future = new Future($state);
 *
 * spawn_thread(function() use ($state) {
 *     $state->complete(computeResult());
 * });
 *
 * $result = await($future);
 * ```
 *
 * ## Transfer rules
 *
 * Arguments captured by the closure are deep-copied into the child thread.
 * Transferable types: scalars, arrays, objects with declared properties,
 * Closures, WeakReference, WeakMap, FutureState, ThreadChannel, ThreadPool.
 * Non-transferable: stdClass, PHP references, resources — these throw
 * {@see ThreadTransferException}.
 *
 * @param \Closure      $task       The closure to execute in the new thread.
 * @param bool          $inherit    If true (default), inherit the parent's function/class tables
 *                                  into the child thread. If false, only the closure and
 *                                  autoloaders are transferred.
 * @param \Closure|null $bootloader Optional closure executed in the thread before $task.
 *                                  Use it to set up autoloaders, initialize DI, etc.
 * @return Thread A thread handle implementing Completable.
 * @throws ThreadTransferException If the closure captures non-transferable values.
 */
function spawn_thread(\Closure $task, bool $inherit = true, ?\Closure $bootloader = null): Thread {}

/**
 * Yield control to the scheduler, allowing other coroutines to run.
 */
function suspend(): void {}

/**
 * Execute `$closure` in non-cancellable mode.
 *
 * Any cancellation requests are deferred until after the closure returns.
 *
 * @param \Closure $closure
 * @return mixed The return value of `$closure`.
 */
function protect(\Closure $closure): mixed {}

/**
 * Await the completion of a {@see Completable}.
 *
 * Suspends the current coroutine until `$awaitable` settles.
 *
 * @param Completable      $awaitable
 * @param Completable|null $cancellation Optional cancellation token.
 * @return mixed The resolved value.
 * @throws \Throwable If `$awaitable` was rejected.
 * @throws OperationCanceledException If the cancellation token fires.
 */
function await(Completable $awaitable, ?Completable $cancellation = null): mixed {}

/**
 * Await the first trigger to settle; throw if it fails.
 *
 * @param iterable<Awaitable> $triggers
 * @param Awaitable|null      $cancellation
 * @return mixed The value of the first settled trigger.
 * @throws \Throwable If the settled trigger was rejected.
 * @throws OperationCanceledException If the cancellation token fires.
 */
function await_any_or_fail(iterable $triggers, ?Awaitable $cancellation = null): mixed {}

/**
 * Await the first trigger to succeed.
 *
 * Errors are skipped until a successful result is found.
 *
 * @param iterable<Awaitable> $triggers
 * @param Awaitable|null      $cancellation
 * @return mixed The first successful result.
 * @throws \Throwable If all triggers fail.
 * @throws OperationCanceledException If the cancellation token fires.
 */
function await_first_success(iterable $triggers, ?Awaitable $cancellation = null): mixed {}

/**
 * Await all triggers; throw if any fails.
 *
 * @param iterable<Awaitable> $triggers
 * @param Awaitable|null      $cancellation
 * @param bool                $preserveKeyOrder Preserve the original key order.
 * @return array<mixed> Resolved values.
 * @throws \Throwable On the first failed trigger.
 * @throws OperationCanceledException If the cancellation token fires.
 */
function await_all_or_fail(iterable $triggers, ?Awaitable $cancellation = null, bool $preserveKeyOrder = true): array {}

/**
 * Await all triggers, collecting both results and errors.
 *
 * @param iterable<Awaitable> $triggers
 * @param Awaitable|null      $cancellation
 * @param bool                $preserveKeyOrder
 * @param bool                $fillNull         Fill failed slots with null instead of skipping.
 * @return array<mixed>
 * @throws OperationCanceledException If the cancellation token fires.
 */
function await_all(iterable $triggers, ?Awaitable $cancellation = null, bool $preserveKeyOrder = true, bool $fillNull = false): array {}

/**
 * Await exactly `$count` triggers; throw if fewer than `$count` succeed.
 *
 * @param int                 $count
 * @param iterable<Awaitable> $triggers
 * @param Awaitable|null      $cancellation
 * @param bool                $preserveKeyOrder
 * @return array<mixed>
 * @throws \Throwable If fewer than `$count` triggers succeed.
 * @throws OperationCanceledException If the cancellation token fires.
 */
function await_any_of_or_fail(int $count, iterable $triggers, ?Awaitable $cancellation = null, bool $preserveKeyOrder = true): array {}

/**
 * Await up to `$count` triggers, collecting results without throwing.
 *
 * @param int                 $count
 * @param iterable<Awaitable> $triggers
 * @param Awaitable|null      $cancellation
 * @param bool                $preserveKeyOrder
 * @param bool                $fillNull
 * @return array<mixed>
 * @throws OperationCanceledException If the cancellation token fires.
 */
function await_any_of(int $count, iterable $triggers, ?Awaitable $cancellation = null, bool $preserveKeyOrder = true, bool $fillNull = false): array {}

/**
 * Suspend the current coroutine for at least `$ms` milliseconds.
 *
 * @param int $ms Delay in milliseconds.
 */
function delay(int $ms): void {}

/**
 * Create a {@see Timeout} that fires after `$ms` milliseconds.
 *
 * @param int $ms
 * @return Awaitable A Timeout instance.
 */
function timeout(int $ms): Awaitable {}

/**
 * Return the Context of the current Scope.
 *
 * Values set here are read by every coroutine below this Scope, because Context::find()
 * walks up the Scope chain. At top level this is the main Scope, so the returned Context
 * is the one {@see root_context()} returns.
 *
 * @return Context
 */
function current_context(): Context {}

/**
 * Return the Context of the current coroutine.
 *
 * Unlike {@see current_context()}, this Context belongs to the coroutine alone: no other
 * coroutine reads it.
 *
 * @return Context
 */
function coroutine_context(): Context {}

/**
 * Return the currently executing coroutine.
 *
 * @return Coroutine
 */
function current_coroutine(): Coroutine {}

/**
 * Return the Context of the main Scope, the root of the Scope tree.
 *
 * Values set here are read through Context::find() by every coroutine whose Scope descends
 * from the main Scope, which is all of them except those under a `new Scope()`. Those reach
 * the values by calling root_context() directly.
 *
 * @return Context
 */
function root_context(): Context {}

/**
 * Return the Context of the request-level Scope inherited from the spawning
 * coroutine, or null if none is set. The request scope is assigned by the
 * embedding C code (e.g. an HTTP server) and propagates to all child
 * coroutines automatically.
 *
 * @return Context|null
 */
function request_context(): ?Context {}

/**
 * Return a snapshot of all live coroutines managed by the scheduler.
 *
 * @return Coroutine[]
 */
function get_coroutines(): array {}

/**
 * Iterate over `$iterable`, invoking `$callback` for each element.
 *
 * The callback receives `(value, key)` and may return `false` to stop
 * iteration. Blocks the current coroutine until all iterations complete.
 *
 * If `$cancelPending` is true (default), coroutines spawned inside the
 * callback are cancelled when iteration finishes. If false, the function
 * waits for all spawned coroutines to complete.
 *
 * @param iterable  $iterable
 * @param callable  $callback     `fn(mixed $value, mixed $key): mixed`
 * @param int       $concurrency  Maximum concurrent callback invocations; 0 = unlimited.
 * @param bool      $cancelPending Cancel pending coroutines when done.
 */
function iterate(iterable $iterable, callable $callback, int $concurrency = 0, bool $cancelPending = true): void {}

/**
 * Initiate a graceful shutdown of the scheduler.
 *
 * @param AsyncCancellation|null $cancellationError Optional cancellation reason propagated to running coroutines.
 */
function graceful_shutdown(?AsyncCancellation $cancellationError = null): void {}

/**
 * Await the delivery of an OS signal.
 *
 * Returns a Future that resolves with the {@see Signal} enum case when the
 * specified signal is received.
 *
 * @param Signal           $signal
 * @param Completable|null $cancellation
 * @return Future<Signal>
 * @throws OperationCanceledException If the cancellation token fires.
 */
function signal(Signal $signal, ?Completable $cancellation = null): Future {}

}