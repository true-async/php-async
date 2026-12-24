--TEST--
Future: an exception that nobody has taken goes to the scope of the Future when the Future is destroyed
--INI--
zend.exception_ignore_args=0
--FILE--
<?php

use Async\AsyncCancellation;
use Async\Future;
use Async\FutureState;
use Async\Scope;
use function Async\await;
use function Async\suspend;

function settle(): void
{
    for ($i = 0; $i < 10; $i++) {
        suspend();
    }
}

function scope(string $name, ?Scope $parent = null): Scope
{
    $scope = $parent === null ? new Scope() : Scope::inherit($parent);
    $scope->setExceptionHandler(static function (Scope $scope, $coroutine, Throwable $e) use ($name): void {
        echo "$name: ", get_class($e), ', ', $e->getMessage(), ', line ', $e->getLine(), ', ',
            $e->getTrace()[0]['function'] ?? 'no trace', "\n";
    });

    return $scope;
}

function fail(string $message): never
{
    throw new RuntimeException($message);
}

echo "Nothing happens when a callback throws, all is left to the end of the Future\n";
$scope = scope('scope');
$kept = [];
$job = $scope->spawn(static function () use (&$kept): void {
    $state = new FutureState();
    $source = new Future($state);
    $kept[] = $source->map(static fn() => fail('of map()'));
    $kept[] = $source->finally(static fn() => fail('of finally()'));
    $state->complete(1);
    $kept[] = Future::failed(new LogicException('cause'))->catch(static fn() => fail('of catch()'));
    $kept[] = Future::completed(1)->map(static fn() => fail('of a settled source'));

    // By hand
    $state = new FutureState();
    $kept[] = (new Future($state));
    $state->error(new RuntimeException('of a FutureState'));
    settle();
    echo "the scope goes on\n";
});
await($job);
unset($job);

while ($kept !== []) {
    array_shift($kept);
    echo "dropped\n";
    settle();
}

echo "The callback fails when its Future is over already\n";
await($scope->spawn(static function (): void {
    $gate = new FutureState();
    $opened = new Future($gate);
    $future = Future::completed(1)->map(static function () use ($opened): void {
        await($opened);
        fail('too late for its Future');
    });
    suspend();
    $future->cancel();

    try {
        await($future);
    } catch (AsyncCancellation) {
    }

    $gate->complete(null);
    settle();
}));

echo "The scope is cancelled or gone by then: the next one gets it\n";
$parent = scope('parent');

foreach (['cancelled', 'gone'] as $case) {
    $child = Scope::inherit($parent);
    $child->spawn(static function () use (&$kept, $case): void {
        $kept[] = Future::failed(new RuntimeException($case));
    });
    settle();
    $case === 'cancelled' ? $child->cancel() : null;
    unset($child);
    settle();
    $kept = [];
    settle();
}

echo "Taken, or no failure: silence\n";
await($scope->spawn(static function (): void {
    try {
        await(Future::failed(new RuntimeException('awaited')));
    } catch (RuntimeException) {
    }

    Future::failed(new RuntimeException('ignored'))->ignore();
    await(Future::failed(new RuntimeException('caught'))->catch(static fn() => null));
    Future::completed(1)->map(static fn() => throw new AsyncCancellation('cancelled'))->ignore();
    $cancelled = Future::completed(1)->map(static fn() => throw new AsyncCancellation('cancelled'))
        ->finally(static fn() => null);
    settle();
    unset($cancelled);
    settle();
}));

echo "end\n";

?>
--EXPECTF--
Nothing happens when a callback throws, all is left to the end of the Future
the scope goes on
dropped
scope: RuntimeException, of map(), line 30, fail
dropped
scope: RuntimeException, of finally(), line 30, fail
dropped
scope: RuntimeException, of catch(), line 30, fail
dropped
scope: RuntimeException, of a settled source, line 30, fail
dropped
scope: RuntimeException, of a FutureState, line %d, {closure:%s}
The callback fails when its Future is over already
scope: RuntimeException, too late for its Future, line 30, fail
The scope is cancelled or gone by then: the next one gets it
parent: RuntimeException, cancelled, line %d, {closure:%s}
parent: RuntimeException, gone, line %d, {closure:%s}
Taken, or no failure: silence

Warning: Future was never used; %s
end
