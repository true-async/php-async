--TEST--
ThreadPool: a fatal error in one task of a coroutine-mode worker settles the tasks running beside it
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
?>
--FILE--
<?php

use Async\ThreadPool;
use function Async\await;
use function Async\delay;
use function Async\timeout;

foreach ([0, 8] as $concurrency) {
    echo "-- concurrency $concurrency\n";
    $pool = new ThreadPool(1, 16, coroutine: true, concurrency: $concurrency);
    $tasks = [
        'returns' => $pool->submit(static function (): string { delay(5000); return 'late'; }),
        'throws' => $pool->submit(static function (): void { delay(5000); throw new RuntimeException('late'); }),
        'waits' => $pool->submit(static function (): void { delay(60000); }),
    ];

    while ($pool->getRunningCount() < 3) {
        delay(5);
    }

    $tasks['fails'] = $pool->submit(static function (): void {
        eval('class Broken { abstract function missing(); }');
    });

    foreach ($tasks as $name => $task) {
        try {
            await($task, timeout(10000));
            echo "$name: done\n";
        } catch (Throwable $e) {
            echo "$name: ", str_contains($e->getMessage(), 'Class Broken') ? 'the fatal error' : $e, "\n";
        }
    }

    while ($pool->getWorkerCount() > 0) {
        delay(5);
    }

    echo $pool->getRunningCount(), " running\n";
}
?>
--EXPECTF--
-- concurrency 0
%AFatal error: Class Broken %s
%Areturns: the fatal error
throws: the fatal error
waits: the fatal error
fails: the fatal error
0 running
-- concurrency 8
%AFatal error: Class Broken %s
%Areturns: the fatal error
throws: the fatal error
waits: the fatal error
fails: the fatal error
0 running
