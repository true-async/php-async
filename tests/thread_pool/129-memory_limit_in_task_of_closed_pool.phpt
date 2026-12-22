--TEST--
ThreadPool: a task that exceeds memory_limit while its worker waits for the last tasks of a closed pool
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (getenv('USE_ZEND_ALLOC') === '0') die('skip memory_limit needs the Zend allocator');
?>
--INI--
memory_limit=64M
--FILE--
<?php

use Async\ThreadPool;
use function Async\await;
use function Async\delay;
use function Async\timeout;

foreach ([0, 2] as $concurrency) {
    echo "-- concurrency $concurrency\n";
    $pool = new ThreadPool(1, 16, coroutine: true, concurrency: $concurrency);
    $tasks = [
        'exceeds' => $pool->submit(static function (): int { delay(50); return strlen(str_repeat('x', 500 << 20)); }),
        'beside' => $pool->submit(static function (): void { delay(60000); }),
    ];

    while ($pool->getRunningCount() < 2) {
        delay(5);
    }

    if ($concurrency > 0) {
        $tasks['queued'] = $pool->submit(static fn() => 'served');
    }

    $pool->close();

    foreach ($tasks as $name => $task) {
        try {
            $answer = await($task, timeout(10000));
        } catch (Throwable $e) {
            $answer = str_contains($e->getMessage(), 'Allowed memory size') ? 'memory_limit' : $e;
        }

        echo "$name: $answer\n";
    }

    while ($pool->getWorkerCount() > 0) {
        delay(5);
    }
}
?>
--EXPECTREGEX--
(?!.*(?:Termsig=|still in the queue|deferred coroutines)).*exceeds: memory_limit\nbeside: memory_limit\n-- concurrency 2.*exceeds: memory_limit\nbeside: memory_limit\nqueued: memory_limit
