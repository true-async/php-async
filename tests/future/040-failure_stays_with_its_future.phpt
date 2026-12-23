--TEST--
Future: the failure of a map() callback settles its own Future only, not the neighbours and not the scope
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use Async\Scope;
use function Async\await;
use function Async\suspend;

function settle(): void
{
    for ($i = 0; $i < 5; $i++) {
        suspend();
    }
}

function show(string $name, Future $future): void
{
    try {
        $value = await($future);
        echo "$name: $value\n";
    } catch (Throwable $e) {
        echo $name, ': ', get_class($e), ' ', $e->getMessage(), "\n";
    }
}

echo "Two callbacks of one Future\n";
$state = new FutureState();
$source = new Future($state);
$first = $source->map(static fn($value) => throw new RuntimeException('first failed'));
$second = $source->map(static fn($value) => "second got $value");
$state->complete('v');
settle();
show('first', $first);
show('second', $second);

echo "Three Futures rejected at once\n";
$states = $mapped = [];

for ($i = 1; $i <= 3; $i++) {
    $states[$i] = new FutureState();
    $mapped[$i] = (new Future($states[$i]))->map(static fn($value) => $value);
}

foreach ($states as $i => $state) {
    $state->error(new RuntimeException("e$i"));
}

settle();

foreach ($mapped as $i => $future) {
    show("mapped $i", $future);
}

echo "map() on a rejected Future\n";
$late = Future::failed(new RuntimeException('rejected before'))->map(static fn($value) => $value);
settle();
show('late', $late);

echo "The scope of map() goes on\n";
$scope = new Scope();
$scope->setExceptionHandler(static function (): void {
    echo "handler must not be called\n";
});
$state = new FutureState();
$coroutine = $scope->spawn(static function () use ($state): void {
    $failed = (new Future($state))->map(static fn($value) => throw new RuntimeException('in a scope'));
    $state->complete(1);
    settle();
    echo "still here\n";
    show('failed', $failed);
});
await($coroutine);

echo "end\n";

?>
--EXPECT--
Two callbacks of one Future
first: RuntimeException first failed
second: second got v
Three Futures rejected at once
mapped 1: RuntimeException e1
mapped 2: RuntimeException e2
mapped 3: RuntimeException e3
map() on a rejected Future
late: RuntimeException rejected before
The scope of map() goes on
still here
failed: RuntimeException in a scope
end
