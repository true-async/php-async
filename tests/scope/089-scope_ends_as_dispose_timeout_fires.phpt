--TEST--
Scope::disposeAfterTimeout(): a scope that ends in the tick in which the timer fires ends as it does without a timer
--FILE--
<?php

use Async\AsyncCancellation;
use Async\Scope;
use function Async\await;
use function Async\delay;
use function Async\spawn;
use function Async\suspend;

/* Holds the thread, so that every timer due meanwhile fires in one tick. */
function block(int $ms): void
{
    $end = hrtime(true) + $ms * 1000000;
    while (hrtime(true) < $end);
}

/* A coroutine that takes 20 ms to end after its cancellation. */
function ends_late(Scope $scope): void
{
    $scope->spawn(static function (): void { try { delay(10000); } finally { delay(20); } });
}

echo "a child and its parent\n";
$outer = new Scope();
$inner = Scope::inherit($outer);
ends_late($inner);
ends_late($outer);
suspend();
$outer->cancel();
suspend();
$inner->disposeAfterTimeout(20);
block(40);
delay(300);

echo "a new child for a parent that ends\n";
$outer = new Scope();
$outer->finally(static function (): void { echo "finally of the parent\n"; });
$inner = Scope::inherit($outer);
ends_late($inner);
suspend();
$outer->cancel();
suspend();
$other = new Scope();
$other->spawn(static function () use ($outer): void {
    delay(20);

    try {
        Scope::inherit($outer);
    } catch (Throwable $e) {
        echo $e->getMessage(), "\n";
    }
});
suspend();
$outer->disposeAfterTimeout(20);
block(40);
delay(300);
unset($inner, $outer);

echo "a parent whose object is gone\n";
$child = (static function (): Scope {
    $parent = new Scope();
    $parent->finally(static function (): void { echo "finally of the parent\n"; });
    $child = Scope::inherit($parent);
    $child->finally(static function (): void { echo "finally of the child\n"; });
    ends_late($child);
    suspend();
    $child->cancel();

    return $child;
})();
suspend();
$child->disposeAfterTimeout(20);
block(40);
delay(300);

echo "an awaiter of a scope cancelled twice\n";
$scope = new Scope();
$scope->finally(static function (): void { delay(10); echo "finally of the scope\n"; });
ends_late($scope);
suspend();
$scope->cancel();
$scope->cancel();
suspend();
$scope->disposeAfterTimeout(20);
block(40);
$scope->awaitAfterCancellation();
echo "awaited, closed: ";
var_dump($scope->isClosed());

echo "a scope dropped after its last coroutine\n";
$parent = new Scope();
$parent->spawn(static function (): void { delay(1000); echo "the parent goes on\n"; });
$scope = Scope::inherit($parent);
$scope->finally(static function (): void { delay(10); echo "finally of the scope\n"; });
$scope->spawn(static function (): void { delay(20); });
spawn(static function () use (&$scope): void { delay(20); $scope = null; });
suspend();
$scope->disposeAfterTimeout(20);
block(40);
delay(1500);

echo "a retry with a timeout of its own, from the exception handler of a dropped scope\n";
$scope = new Scope();
$scope->setExceptionHandler(static function (Scope $scope, $coroutine, Throwable $e): void {
    echo $e->getMessage(), "\n";
    $scope->spawn(static function (): void {
        try {
            delay(10000);
        } catch (AsyncCancellation $e) {
            echo $e->getMessage(), "\n";
        }
    });
    $scope->disposeAfterTimeout(20);
});
$scope->finally(static fn() => throw new RuntimeException('cleanup failed'));
await($scope->spawn(static fn() => suspend()));
unset($scope);
delay(500);
?>
--EXPECT--
a child and its parent
a new child for a parent that ends
finally of the parent
Cannot inherit a Scope from a parent Scope that has already been disposed.
a parent whose object is gone
finally of the child
finally of the parent
an awaiter of a scope cancelled twice
finally of the scope
awaited, closed: bool(true)
a scope dropped after its last coroutine
finally of the scope
the parent goes on
a retry with a timeout of its own, from the exception handler of a dropped scope
cleanup failed
Scope has been disposed due to timeout
