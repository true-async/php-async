--TEST--
Thread: the exception handler of the scope gets a coroutine when a finally() handler of a thread that has waited throws
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!function_exists('Async\spawn_thread')) die('skip spawn_thread not available');
?>
--FILE--
<?php

use Async\Coroutine;
use Async\Scope;
use function Async\await;
use function Async\delay;
use function Async\spawn_thread;

$done = new Async\FutureState();
$scope = new Scope();
$scope->setExceptionHandler(static function (Scope $scope, Coroutine $coroutine, Throwable $e) use ($done): void {
    echo $e::class, ': ', $e->getMessage(), "\n";
    $done->complete(null);
});
$scope->spawn(static function (): void {
    $thread = spawn_thread(static fn() => 1);
    $thread->finally(static function (): void {
        delay(1);
        throw new RuntimeException('from the handler');
    });
    await($thread);
});
await(new Async\Future($done));
echo "end\n";
?>
--EXPECT--
RuntimeException: from the handler
end
