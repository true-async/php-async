--TEST--
Scope: the finally handlers of a coroutine run when its exception cancels the scope before they start
--FILE--
<?php

use Async\Scope;
use function Async\await;
use function Async\delay;

$parent = new Scope();
$parent->finally(static function (): void { echo "finally of the parent scope\n"; });
$child = Scope::inherit($parent);
$child->finally(static function (): void { echo "finally of the scope\n"; });

/* Nobody awaits it yet: the exception cancels both scopes. */
$coroutine = $child->spawn(static function (): void { throw new Exception('of the coroutine'); });

foreach ([1, 2, 3] as $number) {
    $coroutine->finally(static function () use ($number): void {
        if ($number === 2) {
            delay(5);
        }

        echo "handler $number\n";
    });
}

$ended = false;
$parent->finally(static function () use (&$ended): void { $ended = true; });

while (!$ended) {
    delay(1);
}

try {
    await($coroutine);
} catch (Exception $exception) {
    echo $exception->getMessage(), "\n";
}

/* A cancellation that comes when the coroutine has ended and its handler has not started */
$scope = new Scope();
$scope->setExceptionHandler(static function (Scope $scope): void {
    echo "cancel\n";
    $scope->cancel();
});
$coroutine = $scope->spawn(static function (): void { throw new Exception(); });
$ended = false;
$coroutine->finally(static function () use (&$ended): void {
    echo "handler after cancel()\n";
    $ended = true;
});

while (!$ended) {
    delay(1);
}

/* One that has started is cancelled as before */
$scope = new Scope();
$coroutine = $scope->spawn(static fn() => 1);
$is_waiting = $ended = false;
$coroutine->finally(static function () use (&$is_waiting, &$ended): void {
    try {
        $is_waiting = true;
        delay(60000);
    } finally {
        echo "handler cancelled\n";
        $ended = true;
    }
});

while (!$is_waiting) {
    delay(1);
}

$scope->cancel();

while (!$ended) {
    delay(1);
}

?>
--EXPECT--
handler 1
handler 3
handler 2
finally of the scope
finally of the parent scope
of the coroutine
cancel
handler after cancel()
handler cancelled
