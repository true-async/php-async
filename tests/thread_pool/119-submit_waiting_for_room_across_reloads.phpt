--TEST--
ThreadPool: submit() that waits for room keeps the queue it waits on while reload() replaces it
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
?>
--FILE--
<?php

use Async\ThreadChannel;
use Async\ThreadPool;
use function Async\await;
use function Async\spawn;
use function Async\suspend;

const SUBMITS = 6;

$pool = new ThreadPool(1, 1);
$answered = 0;
$expected = 0;
$end = hrtime(true) + 1_500_000_000;

while (hrtime(true) < $end) {
    $submits = [];

    for ($i = 0; $i < SUBMITS; $i++) {
        $submits[] = spawn(static function () use ($pool, &$answered): void {
            try {
                await($pool->submit(static fn() => 1));
            } catch (Throwable) {
                // The queue was closed by reload() before there was room.
            }

            $answered++;
        });
    }

    suspend();
    $pool->reload();

    // Enough channels for the thread to drop the ones only it still knows.
    for ($i = 0; $i < 70; $i++) {
        new ThreadChannel(1);
    }

    foreach ($submits as $submit) {
        await($submit);
    }

    $expected += SUBMITS;
}

$pool->close();
var_dump($expected > 0, $answered === $expected);
?>
--EXPECT--
bool(true)
bool(true)
