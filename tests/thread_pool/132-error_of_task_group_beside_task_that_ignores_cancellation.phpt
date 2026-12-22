--TEST--
ThreadPool: a worker cancelled by the unread error of a task's TaskGroup ends beside a task that ignores cancellation
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
?>
--INI--
async.shutdown_grace=200
--FILE--
<?php

use Async\TaskGroup;
use Async\ThreadPool;
use function Async\await;
use function Async\delay;

$pool = new ThreadPool(1, 0, null, true);

$stubborn = $pool->submit(static function (): void {
    while (true) {
        try {
            delay(20);
        } catch (Throwable) {
        }
    }
});

$pool->submit(static function (): void {
    delay(20);
    $group = new TaskGroup();
    $group->spawn(static function (): void {
        throw new Exception('unread');
    });
    delay(5);
    unset($group);
    delay(5000);
})->ignore();

try {
    await($stubborn);
} catch (Throwable $e) {
    echo get_class($e), ': ', $e->getMessage(), "\n";
}
?>
--EXPECTF--
%AWarning: 1 coroutine(s) did not end within async.shutdown_grace after the shutdown cancellation and are terminated in %s on line %d
Async\AsyncCancellation: Coroutine terminated
