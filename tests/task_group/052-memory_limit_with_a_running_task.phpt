--TEST--
TaskGroup with a running task when the memory limit ends the script
--SKIPIF--
<?php
if (getenv("USE_ZEND_ALLOC") === "0") die("skip Zend MM disabled");
?>
--INI--
memory_limit=16M
--FILE--
<?php

use Async\TaskGroup;
use function Async\delay;

$group = new TaskGroup();
$group->spawn(static function (): void {
    delay(500);
});
delay(1);
$weak = WeakReference::create($group);

str_repeat('x', 100_000_000);
?>
--EXPECTF--
Fatal error: Allowed memory size of 16777216 bytes exhausted%A
