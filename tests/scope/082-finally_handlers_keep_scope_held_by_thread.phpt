--TEST--
Scope: finally handlers do not free a scope that a Thread handle still refers to
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
?>
--FILE--
<?php

use Async\Scope;
use function Async\delay;
use function Async\spawn_thread;

$scope = new Scope();
$scope->finally(static function (): void {
    echo "finally of the scope\n";
});
$scope->spawn(static function () use (&$thread): void {
    $thread = spawn_thread(static fn() => 1);
    delay(5000);
});
delay(50);
$scope->cancel();
$scope->cancel();
delay(5);
unset($thread);
echo "the handle is gone\n";
?>
--EXPECT--
finally of the scope
the handle is gone
