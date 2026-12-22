--TEST--
A suspended fiber of a zombie coroutine is not handed the cancellation of the zombie
--FILE--
<?php

use Async\Scope;
use function Async\delay;
use function Async\suspend;

$scope = (new Scope())->allowZombies();
$fiberStarted = false;
$scope->spawn(function () use (&$fiberStarted) {
    $fiber = new Fiber(function () {
        try {
            echo "fiber got " . Fiber::suspend() . "\n";
        } catch (\Throwable $e) {
            echo "fiber caught ", $e->getMessage(), "\n";
        }
    });
    $fiber->start();
    $fiberStarted = true;

    try {
        delay(10000);
    } finally {
        $fiber->resume("a value");
    }
});

while (!$fiberStarted) {
    suspend();
}

$scope->dispose();
echo "main ends\n";
?>
--EXPECT--
main ends
fiber got a value
