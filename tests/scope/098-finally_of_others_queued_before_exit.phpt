--TEST--
finally() handlers of a coroutine, a TaskGroup and a thread queued just before exit() run
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!function_exists('Async\spawn_thread')) die('skip spawn_thread() not available');
?>
--FILE--
<?php

use Async\TaskGroup;
use function Async\await;
use function Async\delay;
use function Async\spawn;
use function Async\spawn_thread;

$thread = spawn_thread(static fn() => 1);
$thread->finally(static function (): void {
    echo "thread\n";
});
await($thread);

$group = new TaskGroup();
$group->finally(static function (): void {
    echo "group\n";
});
$group->spawn(static fn() => 1);
$group->close();

$coroutine = spawn(static function () use (&$thread): void {
    unset($GLOBALS['thread']);
    $thread = null;
    exit("exit\n");
});
$coroutine->finally(static function (): void {
    echo "coroutine\n";
});
delay(1000);
echo "must not run\n";
?>
--EXPECT--
exit
coroutine
group
thread
