--TEST--
RemoteFuture: a coroutine that is cancelled while isCompleted() loads the value gets its cancellation
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!function_exists('Async\spawn_thread')) die('skip spawn_thread not available');
?>
--FILE--
<?php

use Async\AsyncCancellation;
use Async\Future;
use Async\FutureState;
use function Async\await;
use function Async\current_coroutine;
use function Async\delay;
use function Async\spawn;
use function Async\spawn_thread;
use function Async\suspend;

spl_autoload_register(static function (string $class): void {
    echo "autoload $class\n";
    delay(10000);
});

suspend();

function start(string $method): array
{
    $state = new FutureState();

    return [new Future($state), spawn_thread(static function () use ($state, $method): void {
        eval('class Payment { } class Refusal extends Exception { }');
        // The script is busy by then, so that isCompleted() finds the value and not the event loop.
        usleep(30000);
        $method === 'complete' ? $state->complete(new Payment()) : $state->error(new Refusal('refused'));
    })];
}

function ask(Future $future): void
{
    $asking = current_coroutine();
    $end = hrtime(true) + 150_000_000;

    while (hrtime(true) < $end) {
        // usleep() would let the event loop run.
    }

    // It runs as soon as the autoloader waits.
    spawn(static fn() => $asking->cancel(new AsyncCancellation('stop asking')));

    try {
        $future->isCompleted();
        echo "not reached\n";
    } catch (AsyncCancellation $e) {
        echo 'coroutine: ', $e->getMessage(), "\n";
    }
}

foreach (['complete', 'error'] as $method) {
    [$future, $thread] = start($method);
    suspend();

    try {
        await(spawn(ask(...), $future));
    } catch (AsyncCancellation) {
    }

    try {
        await($future);
    } catch (Async\ThreadTransferException $e) {
        echo 'future: ', $e->getMessage(), "\n";
    }

    await($thread);
}

?>
--EXPECT--
autoload Payment
coroutine: stop asking
future: Failed to load the result of another thread
autoload Refusal
coroutine: stop asking
future: Refusal: refused
