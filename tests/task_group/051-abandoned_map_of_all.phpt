--TEST--
TaskGroup: an error is reported when the await() on a map() of all() has timed out
--FILE--
<?php

use Async\CompositeException;
use Async\OperationCanceledException;
use Async\Scope;
use Async\TaskGroup;
use function Async\await;
use function Async\delay;
use function Async\timeout;

$scope = new Scope();
$scope->setExceptionHandler(static function (Scope $scope, $coroutine, Throwable $e): void {
    if ($e instanceof CompositeException) {
        echo 'reported: ', $e->getExceptions()[0]->getMessage(), "\n";
    }
});
$scope->spawn(static function (): void {
    $group = new TaskGroup();
    $group->spawn(static function (): void {
        delay(300);
        throw new RuntimeException('late');
    });

    try {
        await($group->all()->map(static fn(array $results): int => count($results)), timeout(1));
    } catch (OperationCanceledException) {
        echo "timeout\n";
    }

    delay(600);
});
delay(1500);
echo "end\n";

?>
--EXPECT--
timeout
reported: late
end
