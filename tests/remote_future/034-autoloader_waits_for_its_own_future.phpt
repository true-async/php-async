--TEST--
RemoteFuture: an autoloader that waits for the very Future it is called for is a deadlock, not a hang
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!function_exists('Async\spawn_thread')) die('skip spawn_thread not available');
?>
--FILE--
<?php

use Async\AsyncCancellation;
use Async\Future;
use Async\FutureState;
use function Async\await;
use function Async\spawn_thread;

ini_set('async.debug_deadlock', '0');
$future = null;

spl_autoload_register(static function (string $class) use (&$future): void {
    try {
        await($future);
    } catch (AsyncCancellation $e) {
        echo 'autoloader: ', $e->getMessage(), "\n";
        throw $e;
    }
});

$state = new FutureState();
$future = new Future($state);
$thread = spawn_thread(static function () use ($state): void {
    eval('class Payment { }');
    $state->complete(new Payment());
});

try {
    await($future);
} catch (AsyncCancellation $e) {
    echo 'main: ', $e->getMessage(), "\n";
}

?>
--EXPECTF--
main: Deadlock detected
autoloader: Deadlock detected

Fatal error: Uncaught Async\DeadlockError: Deadlock detected: no active coroutines, 2 coroutines in waiting in %a
