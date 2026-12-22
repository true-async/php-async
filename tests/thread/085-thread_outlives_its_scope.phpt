--TEST--
Thread: an object kept after the scope of spawn_thread() is gone is still valid
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!function_exists('Async\spawn_thread')) die('skip spawn_thread() not available');
?>
--FILE--
<?php
/* A Thread does not keep the scope it was made in. Its finally handlers run in that scope, or in the
 * new child of the nearest one around it that is left. */

use Async\Scope;
use function Async\await;
use function Async\current_context;
use function Async\delay;
use function Async\spawn_thread;

echo "the thread cancels its scope\n";
$scope = new Scope();
$kept = null;
$scope->spawn(static function () use (&$kept, $scope): void {
    $thread = spawn_thread(static fn() => 1);
    $thread->finally(static function ($thread) use (&$kept, $scope): void {
        $kept = $thread;
        $scope->cancel();
    });
    await($thread);
});
delay(200);
unset($scope);
var_dump($kept::class);
$kept = null;

echo "the scope is cancelled and waited for, the thread goes meanwhile\n";
$scope = new Scope();
$scope->spawn(static function () use (&$kept): void {
    $kept = spawn_thread(static fn() => 1);
    $kept->finally(static function (): void {
        delay(20);
        echo "finally of the thread\n";
    });
    await($kept);
    delay(5000);
});
delay(200);
$scope->cancel();
delay(5);
$kept = null;
$scope->awaitAfterCancellation();
unset($scope);
delay(50);

echo "both scopes go before the thread\n";
$outer = new Scope();
$outer->finally(static function (): void {
    delay(20);
    echo "finally of the outer scope\n";
});
$inner = Scope::inherit($outer);
$inner->spawn(static function () use (&$kept): void {
    $kept = spawn_thread(static fn() => 1);
    $kept->finally(static function (): void {
        echo "finally of the thread\n";
    });
    await($kept);
});
delay(200);
unset($inner);
unset($outer);
delay(50);
$kept = null;
delay(20);

echo "the inner scope goes, the outer one is left\n";
$outer = new Scope();
$outer->setExceptionHandler(static function ($scope, $coroutine, $exception): void {
    echo "the outer scope got: ", $exception->getMessage(), "\n";
});
$inner = Scope::inherit($outer);
$inner->spawn(static function () use (&$kept): void {
    $kept = spawn_thread(static fn() => 1);
    $kept->finally(static function (): void {
        throw new RuntimeException('thrown by finally');
    });
    await($kept);
});
delay(200);
$inner->cancel();
unset($inner);
delay(5);
$kept = null;
delay(20);

echo "the outer scope handles the failures of its children\n";
$outer = new Scope();
$outer->setChildScopeExceptionHandler(static function ($scope, $coroutine, $exception): void {
    echo "a child failed: ", $exception->getMessage(), "\n";
});
$inner = Scope::inherit($outer);
$inner->spawn(static function () use (&$kept): void {
    $kept = spawn_thread(static fn() => 1);
    $kept->finally(static function (): void {
        throw new RuntimeException('thrown by finally');
    });
    await($kept);
});
delay(200);
unset($inner);
$kept = null;
delay(20);
var_dump($outer->isCancelled());

echo "the thread goes with an exception\n";

function fail(): void
{
    $thread = spawn_thread(static fn() => 1);
    $thread->finally(static function (): void {
        echo "finally of the thread\n";
    });
    await($thread);
    throw new RuntimeException('failed');
}

try {
    fail();
} catch (RuntimeException $exception) {
    echo $exception->getMessage(), "\n";
}

delay(20);

/* These two outlive the main scope. */
$inContext = spawn_thread(static fn() => 1);
$inContext->finally(static function (): void {
    echo "finally of the thread in the context\n";
});
await($inContext);
current_context()->set('thread', $inContext);
unset($inContext);

$last = spawn_thread(static fn() => 1);
$last->finally(static function (): void {
    delay(20);
    echo "finally of the last thread\n";
});
await($last);

echo "end\n";
?>
--EXPECT--
the thread cancels its scope
string(12) "Async\Thread"
the scope is cancelled and waited for, the thread goes meanwhile
finally of the thread
both scopes go before the thread
finally of the outer scope
finally of the thread
the inner scope goes, the outer one is left
the outer scope got: thrown by finally
the outer scope handles the failures of its children
a child failed: thrown by finally
bool(false)
the thread goes with an exception
failed
finally of the thread
end
finally of the thread in the context
finally of the last thread
