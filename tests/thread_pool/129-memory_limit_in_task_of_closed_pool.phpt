--TEST--
ThreadPool: memory_limit exceeded by a task of a closed pool, and by a worker that loads a task
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
?>
--INI--
memory_limit=64M
--FILE--
<?php

use Async\ThreadChannel;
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

echo "-- loading\n";
// The loaded arguments stay in memory, so a neighbour that is cancelled may exceed the limit once more
$pool = new ThreadPool(1, 16, coroutine: true);
// Keeps the worker until the queue is filled
$filled = sys_get_temp_dir() . '/tp129_' . getmypid();
$started = new ThreadChannel(1);
$pool->submit(static function () use ($started, $filled): void {
    $started->send(true);
    @trigger_error('unrelated notice');

    // Not usleep(): it would let the worker go on to the queue
    while (!file_exists($filled)) {
        clearstatcache();
    }
});
$started->recv();
$argument = str_repeat('x', 15 << 20);
$tasks = [];

for ($i = 0; $i < 6; $i++) {
    $tasks[] = $pool->submit(static function (string $argument): void { delay(60000); }, $argument);
}

touch($filled);

foreach ($tasks as $i => $task) {
    try {
        $answer = await($task, timeout(10000));
    } catch (Throwable $e) {
        $answer = str_contains($e->getMessage(), 'Allowed memory size') ? 'memory_limit' : $e;
    }

    echo "$i: $answer\n";
}

unlink($filled);
?>
--EXPECTREGEX--
(?!.*(?:Termsig=|still in the queue|deferred coroutines)).*exceeds: memory_limit\nbeside: memory_limit\n-- concurrency 2.*exceeds: memory_limit\nbeside: memory_limit\nqueued: memory_limit\n.*-- loading\n.*0: memory_limit\n.*1: memory_limit\n.*2: memory_limit\n.*3: memory_limit\n.*4: memory_limit\n.*5: memory_limit.*
