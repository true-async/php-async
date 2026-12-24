--TEST--
RemoteFuture: nobody takes the exception of a FutureState that the other thread dropped, or of a Future in a thread
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!function_exists('Async\spawn_thread')) die('skip spawn_thread not available');
?>
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use Async\Scope;
use function Async\await;
use function Async\delay;
use function Async\spawn_thread;
use function Async\suspend;

echo "In the script\n";
$scope = new Scope();
$scope->setExceptionHandler(static function ($scope, $coroutine, Throwable $e): void {
    echo 'scope: ', get_class($e), ', ', $e->getMessage(), "\n";
});
await($scope->spawn(static function (): void {
    $state = new FutureState();
    $future = new Future($state);
    $thread = spawn_thread(static function () use ($state): void {
    });
    await($thread);

    for ($i = 0; !$future->isCompleted() && $i < 10000; $i++) {
        delay(1);
    }

    unset($future, $state);
    suspend();
    echo "dropped\n";
}));

echo "In a thread\n";
$result = await(spawn_thread(static function (): string {
    $scope = new Async\Scope();
    $reported = [];
    $scope->setExceptionHandler(static function ($scope, $coroutine, Throwable $e) use (&$reported): void {
        $reported[] = $e->getMessage();
    });
    Async\await($scope->spawn(static function (): void {
        Async\Future::failed(new RuntimeException('dropped in the thread'));
    }));

    for ($i = 0; $reported === [] && $i < 10000; $i++) {
        Async\delay(1);
    }

    return implode(', ', $reported);
}));
echo "$result\nend\n";

?>
--EXPECT--
In the script
scope: Async\AsyncException, The FutureState given to another thread was dropped without being completed
dropped
In a thread
dropped in the thread
end
