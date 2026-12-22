--TEST--
ThreadPool: a FutureState captured by or passed to a task that never runs is released with it (LeakSanitizer sees the leak)
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
?>
--FILE--
<?php

use Async\FutureState;
use Async\ThreadPool;
use function Async\await;
use function Async\delay;

$pool = new ThreadPool(1, 16);
$busy = $pool->submit(static function (): void { usleep(200000); });

while ($pool->getRunningCount() < 1) {
    delay(5);
}

$tasks = [];

for ($i = 0; $i < 3; $i++) {
    $tasks[] = $pool->submit(static function (FutureState $state): void { echo "ran\n"; }, new FutureState());
}

$state = new FutureState();
$tasks[] = $pool->submit(static function () use ($state): void { echo "ran\n"; });
unset($state);

$pool->cancel();

foreach ($tasks as $task) {
    try {
        await($task);
    } catch (Async\AsyncCancellation $e) {
        echo $e->getMessage(), "\n";
    }
}
?>
--EXPECT--
ThreadPool task was cancelled before execution
ThreadPool task was cancelled before execution
ThreadPool task was cancelled before execution
ThreadPool task was cancelled before execution
