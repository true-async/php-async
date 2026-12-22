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

$gate = new ThreadChannel(1);
$pool = new ThreadPool(1, 8, coroutine: true, concurrency: 1);
$busy = $pool->submit(static fn() => $gate->recv());

while ($pool->getRunningCount() < 1) {
    delay(10);
}

$queued = [];
for ($i = 0; $i < 5; $i++) {
    $queued[] = $pool->submit(static fn() => $i);
}

$reload = spawn(static fn() => $pool->reload());

while ($pool->getWorkerCount() < 2) {
    delay(10);
}

delay(50);
$gate->send('old task');
await($reload);
echo await($busy), "\n";

foreach ($queued as $task) {
    echo await($task), "\n";
}

$pool->close();
?>
--EXPECT--
old task
0
1
2
3
4
