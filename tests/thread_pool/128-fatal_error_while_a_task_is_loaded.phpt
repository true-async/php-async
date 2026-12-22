--TEST--
ThreadPool: a fatal error in the autoloader of a worker that loads a task settles that task, its neighbours and the queue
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

$marker = sys_get_temp_dir() . '/tp128_' . getmypid();
$boot = static function (): void {
    spl_autoload_register(static function (string $class): void {
        eval("class $class { abstract function missing(); }");
    });
};
// Classes only this thread knows
eval('class First {} class Second {}');

foreach (['argument', 'captured object'] as $place) {
    foreach ([true, false] as $coroutine) {
        echo "-- $place, ", $coroutine ? 'coroutine mode' : 'one task at a time', "\n";
        $pool = new ThreadPool(1, 16, bootloader: $boot, coroutine: $coroutine);
        $tasks = [];

        if ($coroutine) {
            $tasks['neighbour'] = $pool->submit(static function () use ($marker): string {
                delay(300);
                file_put_contents($marker, 'x');
                return 'done';
            });

            while ($pool->getRunningCount() < 1) {
                delay(5);
            }
        } else {
            // Keeps the worker busy until the queue is filled
            $tasks['before'] = $pool->submit(static function (): string { delay(100); return 'done'; });
        }

        $first = new First();
        $tasks['loaded'] = $place === 'argument'
            ? $pool->submit(static fn($object) => 'done', $first)
            : $pool->submit(static function () use ($first) { return 'done'; });

        try {
            $tasks['queued'] = $pool->submit(static fn($object) => 'done', new Second());
        } catch (Async\ThreadPoolException) {
            // The worker was faster
        }

        foreach ($tasks as $name => $task) {
            try {
                $answer = await($task, timeout(10000));
            } catch (Throwable $e) {
                $answer = str_contains($e->getMessage(), 'Class First') ? 'the fatal error' : (string) $e;
            }

            $expected = ['before' => 'done', 'queued' => 'the fatal error'][$name] ?? null;

            if ($answer !== $expected) {
                echo "$name: $answer\n";
            }
        }

        while ($pool->getWorkerCount() > 0) {
            delay(5);
        }

        delay(400);
        echo $pool->getRunningCount(), ' running, ', $pool->getPendingCount(), ' pending, ',
            is_file($marker) ? 'the neighbour ran on' : 'nobody ran on', "\n";
        @unlink($marker);
    }
}
?>
--EXPECTF--
-- argument, coroutine mode
%AFatal error: Class First %s
%Aneighbour: the fatal error
loaded: the fatal error
0 running, 0 pending, nobody ran on
-- argument, one task at a time
%AFatal error: Class First %s
%Aloaded: the fatal error
0 running, 0 pending, nobody ran on
-- captured object, coroutine mode
%AFatal error: Class First %s
%Aneighbour: the fatal error
loaded: the fatal error
0 running, 0 pending, nobody ran on
-- captured object, one task at a time
%AFatal error: Class First %s
%Aloaded: the fatal error
0 running, 0 pending, nobody ran on
