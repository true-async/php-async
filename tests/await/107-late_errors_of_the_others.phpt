--TEST--
await_first_success() and await_any_of() over an array: an error that another coroutine ends with later is handled
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use Async\Scope;
use function Async\await;
use function Async\await_any_of;
use function Async\await_first_success;
use function Async\delay;
use function Async\spawn;

$quick = static function (): string {
    delay(1);

    return 'quick';
};

// Fails when the gate opens, after the await function has returned.
$failing = static function () use (&$gate): void {
    await($gate);

    throw new RuntimeException('late');
};

$sources = [
    'array, waited' => static fn() => [spawn($quick), spawn($failing)],
    'array, ready first' => static fn() => [Future::completed('ready'), spawn($failing)],
    'array, ready last' => static fn() => [spawn($failing), Future::completed('ready')],
];

foreach ($sources as $name => $source) {
    foreach (['await_first_success', 'await_any_of'] as $function) {
        // In a scope of its own an unhandled error would cancel the coroutine that awaited.
        $scope = new Scope();
        await($scope->spawn(static function () use ($name, $source, $function, &$gate): void {
            $state = new FutureState();
            $gate = new Future($state);
            $items = $source();
            [$result] = $function === 'await_any_of' ? await_any_of(1, $items) : await_first_success($items);
            unset($items);
            $state->complete(null);
            delay(1);
            echo "$name, $function: ", implode((array) $result), "\n";
        }));
    }
}

// Whoever awaits the coroutine itself still gets the error.
$state = new FutureState();
$gate = new Future($state);
$late = spawn($failing);
await_first_success([$late, Future::completed('ready')]);
$state->complete(null);

try {
    await($late);
} catch (RuntimeException $e) {
    echo 'caught: ', $e->getMessage(), "\n";
}

// A wait that is cancelled after its result has come throws: the late error is reported.
$scope = new Scope();
$scope->setExceptionHandler(static function ($scope, $coroutine, Throwable $e): void {
    echo 'reported: ', $e->getMessage(), "\n";
});
$first = new FutureState();
$firstDone = new Future($first);
$state = new FutureState();
$gate = new Future($state);
$items = [spawn(static fn() => await($firstDone)), $scope->spawn($failing)];
$waiter = spawn(static fn() => await_first_success($items));
delay(1);
$first->complete('first');
$waiter->cancel();

try {
    await($waiter);
} catch (Async\AsyncCancellation) {
    echo "cancelled\n";
}

unset($items);
$state->complete(null);
delay(1);

?>
--EXPECT--
array, waited, await_first_success: quick
array, waited, await_any_of: quick
array, ready first, await_first_success: ready
array, ready first, await_any_of: ready
array, ready last, await_first_success: ready
array, ready last, await_any_of: ready
caught: late
cancelled
reported: late
