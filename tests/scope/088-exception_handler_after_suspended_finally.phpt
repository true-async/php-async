--TEST--
Scope: the exception handler gets a coroutine when a finally() handler that has waited throws
--FILE--
<?php

use Async\Coroutine;
use Async\Scope;
use Async\TaskGroup;
use function Async\current_coroutine;
use function Async\delay;

function scope_that_reports(): Scope
{
    $scope = new Scope();
    $scope->setExceptionHandler(static function (Scope $scope, Coroutine $coroutine, Throwable $e): void {
        echo $e::class, ': ', $e->getMessage(), "\n";
    });

    return $scope;
}

$throw = static function (): void {
    delay(1);
    throw new RuntimeException('from the handler');
};

echo "-- of a scope\n";
$scope = scope_that_reports();
$scope->finally($throw);
$scope->cancel();
delay(10);

echo "-- two of a scope\n";
$scope = scope_that_reports();
$scope->finally($throw);
$scope->finally($throw);
$scope->cancel();
delay(10);

echo "-- of a TaskGroup\n";
$scope = scope_that_reports();
$group = new TaskGroup(0, 0, $scope);
$group->finally($throw);
$group->spawn(static fn() => 1);
$group->close();
delay(10);

echo "-- of a coroutine\n";
$scope = scope_that_reports();
$scope->spawn(static function () use ($throw): void {
    current_coroutine()->finally($throw);
});
delay(10);
echo "end\n";
?>
--EXPECT--
-- of a scope
RuntimeException: from the handler
-- two of a scope
Async\CompositeException: 
-- of a TaskGroup
RuntimeException: from the handler
-- of a coroutine
RuntimeException: from the handler
end
