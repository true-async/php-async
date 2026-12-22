--TEST--
ThreadPool: tasks queued behind the coroutine limit are served by the new workers after reload()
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
?>
--EXPECT--
-- reload() finished
0 1 2 3 4 5 6 7 served
old task
-- reload() cancelled
0 1 2 3 4 5 6 7 served
old task
