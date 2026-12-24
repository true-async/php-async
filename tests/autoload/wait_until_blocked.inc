<?php

/**
 * Returns when each other coroutine waits for something or is over: never by a time, a machine may stand still.
 */
function wait_until_blocked(?Async\Coroutine ...$coroutines): void
{
    foreach ($coroutines as $coroutine) {
        while ($coroutine !== null && $coroutine !== Async\current_coroutine() && !$coroutine->isCompleted()
            && !($coroutine->isStarted() && $coroutine->isSuspended() && !$coroutine->isQueued())) {
            Async\suspend();
        }
    }
}

/** What a coroutine got, or its exception. */
function outcome(Async\Coroutine $coroutine): string
{
    try {
        return var_export(Async\await($coroutine), true);
    } catch (Throwable $e) {
        return $e::class . ': ' . $e->getMessage();
    }
}
