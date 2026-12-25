--TEST--
ThreadPool: submit() and map() throw a ThreadPoolException when the pool closes while they wait for room in the queue
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!class_exists('Async\ThreadPool')) die('skip ThreadPool not available');
?>
--FILE--
<?php

use Async\AsyncCancellation;
use Async\ThreadChannel;
use Async\ThreadPool;
use function Async\await;
use function Async\delay;
use function Async\spawn;

$calls = [
    'submit()' => static fn(ThreadPool $pool) => $pool->submit(static fn() => 1),
    'map()' => static fn(ThreadPool $pool) => $pool->map([1], static fn($value) => $value),
];

foreach ($calls as $name => $call) {
    foreach (['closed', 'cancelled'] as $how) {
        $pool = new ThreadPool(1, 1);
        $gate = new ThreadChannel(1);
        // One task keeps the worker busy and another one fills the queue.
        $busy = $pool->submit(static function () use ($gate): void { $gate->recv(); });

        while ($pool->getRunningCount() < 1) {
            delay(1);
        }

        $queued = $pool->submit(static fn() => 1);

        $waiting = spawn(static function () use ($name, $call, $pool): void {
            try {
                $call($pool);
                echo "$name: accepted\n";
            } catch (Throwable $e) {
                echo "$name: ", $e::class, ': ', $e->getMessage(), "\n";
            }
        });

        // It goes on until it waits for the queue.
        while (!$waiting->isStarted()) {
            delay(1);
        }

        if ($how === 'closed') {
            $pool->close();
        } else {
            $waiting->cancel(new AsyncCancellation('not by the pool'));
        }

        try {
            await($waiting);
        } catch (AsyncCancellation) {
        }

        $gate->send(true);
        await($busy);
        await($queued);
        $pool->close();
    }
}
?>
--EXPECT--
submit(): Async\ThreadPoolException: ThreadPool is closed
submit(): Async\AsyncCancellation: not by the pool
map(): Async\ThreadPoolException: ThreadPool is closed
map(): Async\AsyncCancellation: not by the pool
