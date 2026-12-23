--TEST--
await functions: a generator that its own timeout cuts off, one that yields a timeout, one that throws later
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use Async\OperationCanceledException;
use Async\Scope;
use function Async\await;
use function Async\await_all;
use function Async\await_all_or_fail;
use function Async\await_any_or_fail;
use function Async\delay;
use function Async\spawn;
use function Async\timeout;

/* The second page does not come in time: the first is not all there is. */
$pages = static function (): Generator {
    yield Future::completed('page 1')->ignore();
    await(new Future(new FutureState()), timeout(1));
    yield Future::completed('page 2');
};

foreach (['await_all' => await_all(...), 'await_all_or_fail' => await_all_or_fail(...)] as $name => $function) {
    try {
        $result = $function($pages());
        echo "$name: ", json_encode($result), "\n";
    } catch (OperationCanceledException $e) {
        echo "$name: ", $e->getMessage(), "\n";
    }
}

/* The timeout is one of the items. */
try {
    await_any_or_fail((static function (): Generator {
        yield spawn(static fn() => delay(60000));
        yield timeout(1);
    })());
} catch (Async\TimeoutException $e) {
    echo $e::class, "\n";
}

/* The exception that comes after the wait has nothing before it. */
$scope = new Scope();
$scope->setExceptionHandler(static function (Scope $scope, $coroutine, Throwable $e): void {
    echo $e->getMessage(), ', previous: ', json_encode($e->getPrevious()), "\n";
});
$scope->spawn(static function (): void {
    await_any_or_fail((static function (): Generator {
        yield spawn(static fn() => 'first');
        yield spawn(static fn() => null);
        delay(3);
        throw new RuntimeException('source failed');
    })());
});
delay(10);
exit(0);

?>
--EXPECT--
await_all: Operation has been cancelled
await_all_or_fail: Operation has been cancelled
Async\TimeoutException
source failed, previous: null
