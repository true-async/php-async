--TEST--
Scope: a Thread made in the callback of iterate() outlives the scope of it
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
?>
--FILE--
<?php

use function Async\delay;
use function Async\iterate;
use function Async\spawn_thread;

iterate([1], static function () use (&$thread): void {
    $thread = spawn_thread(static fn() => 1);
});
delay(50);
unset($thread);
echo "the handle is gone\n";
?>
--EXPECT--
the handle is gone
