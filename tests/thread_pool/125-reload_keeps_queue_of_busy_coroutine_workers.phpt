--TEST--
ThreadPool: tasks queued behind the coroutine limit are served, by the new workers after reload() and after close()
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
?>
--FILE--
<?php

use Async\ThreadChannel;
use Async\ThreadPool;
use function Async\await;
use function Async\delay;
use function Async\spawn;
use function Async\timeout;

foreach (['finished', 'cancelled'] as $outcome) {
    echo "-- reload() $outcome\n";
    $gate = new ThreadChannel(1);
    $pool = new ThreadPool(1, 8, coroutine: true, concurrency: 1);
    $busy = $pool->submit(static fn() => $gate->recv());

    while ($pool->getRunningCount() < 1) {
        delay(10);
    }

    $queued = [];
    for ($i = 0; $i < 8; $i++) {
        $queued[] = $pool->submit(static fn() => $i);
    }

    $reload = spawn(static fn() => $pool->reload());

    // The old worker is still busy.
    foreach ($queued as $task) {
        echo await($task), ' ';
    }

    echo $busy->isCompleted() ? "late\n" : "served\n";

    if ($outcome === 'cancelled') {
        $reload->cancel();
    }

    $gate->send('old task');
    echo await($busy), "\n";

    try {
        await($reload);
    } catch (Async\AsyncCancellation) {
    }

    $pool->close();
}

foreach (['alone', 'during reload()'] as $moment) {
    echo "-- close() $moment\n";
    $gate = new ThreadChannel(8);
    $pool = new ThreadPool(1, 8, coroutine: true, concurrency: 1);
    $tasks = [];

    for ($i = 0; $i < 4; $i++) {
        $tasks[] = $pool->submit(static fn() => $gate->recv());
    }

    while ($pool->getRunningCount() < 1) {
        delay(10);
    }

    $reload = null;

    if ($moment !== 'alone') {
        $reload = spawn(static fn() => $pool->reload());

        // The new worker has a task too.
        while ($pool->getRunningCount() < 2) {
            delay(10);
        }
    }

    $pool->close();

    for ($i = 0; $i < 4; $i++) {
        $gate->send($i);
    }

    $answers = array_map(await(...), $tasks);
    sort($answers);
    echo implode(' ', $answers), "\n";

    if ($reload !== null) {
        await($reload);
    }
}

echo "-- close(), then cancel()\n";
$gate = new ThreadChannel(1);
$pool = new ThreadPool(1, 8, coroutine: true, concurrency: 1);
$tasks = [$pool->submit(static fn() => $gate->recv())];

while ($pool->getRunningCount() < 1) {
    delay(10);
}

$tasks[] = $pool->submit(static fn() => 'queued');
$pool->close();
delay(300);
$pool->cancel();

foreach ($tasks as $task) {
    try {
        echo await($task, timeout(10000)), "\n";
    } catch (Throwable $e) {
        echo get_class($e), "\n";
    }
}
?>
--EXPECT--
-- reload() finished
0 1 2 3 4 5 6 7 served
old task
-- reload() cancelled
0 1 2 3 4 5 6 7 served
old task
-- close() alone
0 1 2 3
-- close() during reload()
0 1 2 3
-- close(), then cancel()
Async\AsyncCancellation
Async\AsyncCancellation
