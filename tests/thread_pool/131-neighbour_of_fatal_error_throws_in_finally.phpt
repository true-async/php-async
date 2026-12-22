--TEST--
ThreadPool: what a task throws from finally, cancelled by a fatal error in its worker, is reported as a warning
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

$pool = new ThreadPool(1, 16, bootloader: static function (): void {
    spl_autoload_register(static function (string $class): void {
        eval("class $class { abstract function missing(); }");
    });
}, coroutine: true);
// A class only this thread knows
eval('class Unloadable {}');

$tasks = [
    'throws' => $pool->submit(static function (): void {
        try {
            delay(60000);
        } finally {
            throw new RuntimeException('clean-up failed');
        }
    }),
    'cleans up' => $pool->submit(static function (): void {
        try {
            delay(60000);
        } finally {
            echo "cleaned up\n";
        }
    }),
];

while ($pool->getRunningCount() < 2) {
    delay(5);
}

$tasks['loaded'] = $pool->submit(static fn($object) => 'done', new Unloadable());

foreach ($tasks as $name => $task) {
    try {
        $answer = await($task, timeout(10000));
    } catch (Throwable $e) {
        $answer = str_contains($e->getMessage(), 'Class Unloadable') ? 'the fatal error' : (string) $e;
    }

    echo "$name: $answer\n";
}

while ($pool->getWorkerCount() > 0) {
    delay(5);
}
?>
--EXPECTREGEX--
(?=.*Warning: Uncaught .*RuntimeException: clean-up failed)(?=.*\ncleaned up(?:\n|$))(?!.*Termsig=).*throws: the fatal error.*cleans up: the fatal error.*loaded: the fatal error.*
