--TEST--
Future: a mapped Future whose callback is cancelled before it is called is cancelled too, not left pending
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use Async\Scope;
use function Async\await;
use function Async\suspend;
use function Async\timeout;

function show(string $name, Future $future): void
{
    try {
        $value = await($future, timeout(1000));
        echo "$name: $value\n";
    } catch (Throwable $e) {
        echo $name, ': ', get_class($e), ', ', $future->isCancelled() ? 'cancelled' : 'not cancelled', "\n";
    }
}

$callback = static function ($value) {
    echo "callback must not run\n";
    return $value;
};

echo "The source settles, then the scope is cancelled\n";
$state = new FutureState();
$scope = new Scope();
[$first, $chained] = await($scope->spawn(static function () use ($state, $callback): array {
    $first = (new Future($state))->map($callback);
    return [$first, $first->finally(static function (): void {
        echo "finally of the first\n";
    })];
}));
$state->complete(1);
$scope->cancel();
show('first', $first);
show('chained', $chained);

echo "The source was settled already\n";
$scope = new Scope();
$holder = new stdClass();
$scope->spawn(static function () use ($scope, $holder, $callback): void {
    $holder->mapped = Future::completed(1)->map($callback);
    $holder->chained = $holder->mapped->finally(static function (): void {
        echo "finally of the mapped\n";
    });
    $scope->cancel();
});
suspend();
show('mapped', $holder->mapped);
show('chained', $holder->chained);

echo "map() has nothing to call for a failed source\n";
$state = new FutureState();
$scope = new Scope();
$mapped = await($scope->spawn(static fn() => (new Future($state))->map($callback)));
$state->error(new RuntimeException('source failed'));
$scope->cancel();
show('mapped', $mapped);

echo "catch() has nothing to call for a value, but the cancelled scope does not work on with it\n";
$state = new FutureState();
$scope = new Scope();
$mapped = await($scope->spawn(static fn() => (new Future($state))->catch($callback)->map($callback)));
$state->complete(1);
$scope->cancel();
show('mapped', $mapped);

echo "end\n";

?>
--EXPECT--
The source settles, then the scope is cancelled
first: Async\AsyncCancellation, cancelled
finally of the first
chained: Async\AsyncCancellation, cancelled
The source was settled already
mapped: Async\AsyncCancellation, cancelled
finally of the mapped
chained: Async\AsyncCancellation, cancelled
map() has nothing to call for a failed source
mapped: RuntimeException, not cancelled
catch() has nothing to call for a value, but the cancelled scope does not work on with it
mapped: Async\AsyncCancellation, cancelled
end
