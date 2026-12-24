<?php

/** @generate-class-entries */

namespace Async;

/**
 * A back-end class for the Future class.
 * The owner of this object can resolve the state of the Future. The class is a descendant of Notifier and can
 * participate in the EventLoop.
 *
 * @strict-properties
 * @not-serializable
 * @template T
 */
final class FutureState
{
    public function __construct() {}

    /**
     * Completes the operation with a result value.
     *
     * @param T $result Result of the operation.
     */
    public function complete(mixed $result): void {}

    /**
     * Marks the operation as failed.
     *
     * @param \Throwable $throwable Throwable to indicate the error.
     */
    public function error(\Throwable $throwable): void {}

    /**
     * @return bool True if the operation has completed.
     */
    public function isCompleted(): bool {}

    /**
     * Do not throw an error that nobody has taken into the scope, and suppress the warning about a Future that was
     * never used.
     */
    public function ignore(): void {}

    /**
     * Return awaiting debug information.
     */
    public function getAwaitingInfo(): array {}

    /**
     * Return the file and line number where the FutureState was created.
     */
    public function getCreatedFileAndLine(): array {}

    /**
     * Return the location where the FutureState was created as string.
     */
    public function getCreatedLocation(): string {}

    /**
     * Return the file and line number where the FutureState was completed.
     */
    public function getCompletedFileAndLine(): array {}

    /**
     * Return the location where the FutureState was completed as string.
     */
    public function getCompletedLocation(): string {}
}

/**
 * @template-covariant T
 * @not-serializable
 */
final class Future implements Completable
{
    /**
     * @template Tv
     *
     * @param Tv $value
     *
     * @return Future<Tv>
     */
    public static function completed(mixed $value = null): Future {}

    /**
     * @return Future<never>
     */
    public static function failed(\Throwable $throwable): Future {}

    /**
     * param FutureState<T> $state
     */
    public function __construct(FutureState $state) {}

    /**
     * @return bool True if the operation has completed.
     */
    public function isCompleted(): bool {}

    /**
     * Return true if the future is cancelled.
     */
    public function isCancelled(): bool {}

    /**
     * Cancel the future.
     */
    public function cancel(?AsyncCancellation $cancellation = null): void {}

    /**
     * Do not throw an error that nobody has taken into the scope, and suppress the warning about a Future that was
     * never used.
     *
     * @return Future<T>
     */
    public function ignore(): Future {}

    /**
     * Attaches a callback that is invoked if this future completes. The returned future is completed with the return
     * value of the callback, or errors with an exception thrown from the callback.
     *
     * When the returned future errors, nobody takes the error and the future is destroyed, the exception goes to the
     * scope this method was called in, as one that a coroutine does not catch: Scope::setExceptionHandler(), else
     * set_exception_handler(), else a fatal error. This holds after exit() too; after a fatal error it is only printed.
     * await(), a catch() or ignore() on the returned future takes it.
     *
     * @psalm-suppress InvalidTemplateParam
     *
     * @template Tr
     *
     * @param callable(T):Tr $map
     *
     * @return Future<Tr>
     */
    public function map(callable $map): Future {}

    /**
     * Attaches a callback that is invoked if this future errors. The returned future is completed with the return
     * value of the callback, or errors with an exception thrown from the callback.
     *
     * When the returned future errors, nobody takes the error and the future is destroyed, the exception goes to the
     * scope this method was called in, as one that a coroutine does not catch: Scope::setExceptionHandler(), else
     * set_exception_handler(), else a fatal error. This holds after exit() too; after a fatal error it is only printed.
     * await(), a catch() or ignore() on the returned future takes it.
     *
     * @template Tr
     *
     * @param callable(\Throwable):Tr $catch
     *
     * @return Future<Tr>
     */
    public function catch(callable $catch): Future {}

    /**
     * Attaches a callback that is always invoked when the future is completed. The returned future resolves with the
     * same value as this future once the callback has finished execution. If the callback throws, the returned future
     * will error with the thrown exception.
     *
     * When the returned future errors, nobody takes the error and the future is destroyed, the exception goes to the
     * scope this method was called in, as one that a coroutine does not catch: Scope::setExceptionHandler(), else
     * set_exception_handler(), else a fatal error. This holds after exit() too; after a fatal error it is only printed.
     * await(), a catch() or ignore() on the returned future takes it.
     *
     * @param \Closure():void $finally
     *
     * @return Future<T>
     */
    public function finally(callable $finally): Future {}

    /**
     * Awaits the operation to complete.
     *
     * Throws an exception if the operation fails.
     *
     * @return T
     */
    public function await(?Completable $cancellation = null): mixed {}

    /**
     * Return awaiting debug information.
     */
    public function getAwaitingInfo(): array {}

    /**
     * Return the file and line number where the Future was created.
     */
    public function getCreatedFileAndLine(): array {}

    /**
     * Return the location where the Future was created as string.
     */
    public function getCreatedLocation(): string {}

    /**
     * Return the file and line number where the Future was completed.
     */
    public function getCompletedFileAndLine(): array {}

    /**
     * Return the location where the Future was completed as string.
     */
    public function getCompletedLocation(): string {}
}
