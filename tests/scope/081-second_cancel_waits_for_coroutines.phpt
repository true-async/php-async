--TEST--
Scope: cancelling a cancelled scope once more does not close it while its coroutines still end
--FILE--
<?php

use Async\Scope;
use Async\TaskGroup;
use function Async\delay;
use function Async\protect;
use function Async\suspend;

function scope_with_slow_end(?Scope $parent = null): Scope
{
    $scope = $parent === null ? new Scope() : Scope::inherit($parent);
    $scope->finally(static function (): void {
        echo "finally of the scope\n";
    });
    $scope->spawn(static function (): void {
        try {
            delay(5000);
        } finally {
            delay(20);
            echo "coroutine is over\n";
        }
    });

    return $scope;
}

echo "-- twice\n";
$scope = scope_with_slow_end();
suspend();
$scope->cancel();
$scope->cancel();
var_dump($scope->isClosed());
$scope->awaitAfterCancellation();
echo "awaited\n";
delay(1);

echo "-- the child, then the parent\n";
$parent = new Scope();
$parent->finally(static function (): void {
    echo "finally of the parent\n";
});
$scope = scope_with_slow_end($parent);
suspend();
$scope->cancel();
$parent->cancel();
var_dump($parent->isClosed());
$parent->awaitAfterCancellation();
echo "awaited\n";
delay(1);

echo "-- an idle child whose object is alive\n";
$parent = new Scope();
$child = Scope::inherit($parent);
$parent->finally(static function (): void {
    echo "finally of the parent\n";
});
$child->finally(static function (): void {
    echo "finally of the child\n";
});
$child->dispose();
$parent->dispose();
delay(5);
var_dump($parent->isClosed());

echo "-- by force after disposeSafely()\n";
$scope = new Scope();
$scope->spawn(static function (): void {
    while (true) {
        delay(5000);
    }
});
suspend();
$scope->disposeSafely();
$scope->cancel();
$scope->awaitAfterCancellation();
echo "awaited\n";

echo "-- while a finally() handler runs\n";
$scope = new Scope();
$scope->finally(static function (): void {
    delay(20);
    echo "handler is over\n";
});
$scope->spawn(static fn() => delay(5000));
suspend();
$scope->cancel();
delay(5);
$scope->cancel();
$scope->awaitAfterCancellation();
echo "awaited\n";

echo "-- zombies of a child, cancelled through the parent\n";
$parent = new Scope();
$child = Scope::inherit($parent);
$child->spawn(static function (): void {
    while (true) {
        delay(5000);
    }
});
suspend();
$child->disposeSafely();
$parent->cancel();
$parent->awaitAfterCancellation();
echo "awaited\n";

echo "-- closed after the finally() handler\n";
$scope = new Scope();
$scope->finally(static function (): void {
    delay(20);
    echo "handler is over\n";
});
$scope->spawn(static fn() => delay(5000));
suspend();
$scope->cancel();
$scope->cancel();
delay(5);
var_dump($scope->isClosed());
$scope->awaitAfterCancellation();
var_dump($scope->isClosed());

echo "-- lent to a TaskGroup\n";
$scope = new Scope();
$scope->finally(static function (): void {
    echo "finally of the scope\n";
});
$group = new TaskGroup(0, 0, $scope);
$group->spawn(static fn() => delay(5000));
suspend();
$scope->cancel();
$scope->cancel();
delay(5);
echo "the group goes\n";
unset($group);
delay(5);

echo "-- the object goes after disposeSafely()\n";
(static function (): void {
    $scope = new Scope();
    $scope->spawn(static function (): void {
        delay(10);
        echo "zombie is over\n";
    });
    suspend();
    $scope->disposeSafely();
})();
delay(30);

echo "-- cleanup after protect()\n";
$scope = new Scope();
$scope->spawn(static function (): void {
    try {
        protect(static fn() => delay(10));
    } finally {
        delay(20);
        echo "rolled back\n";
    }
});
suspend();
$scope->cancel();
delay(15);
$scope->cancel();
$scope->awaitAfterCancellation();
?>
--EXPECT--
-- twice
bool(false)
coroutine is over
finally of the scope
awaited
-- the child, then the parent
bool(false)
coroutine is over
finally of the scope
finally of the parent
awaited
-- an idle child whose object is alive
finally of the child
finally of the parent
bool(true)
-- by force after disposeSafely()
awaited
-- while a finally() handler runs
handler is over
awaited
-- zombies of a child, cancelled through the parent
awaited
-- closed after the finally() handler
bool(false)
handler is over
bool(true)
-- lent to a TaskGroup
the group goes
finally of the scope
-- the object goes after disposeSafely()
zombie is over
-- cleanup after protect()
rolled back
