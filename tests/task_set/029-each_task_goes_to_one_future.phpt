--TEST--
TaskSet: Futures of joinNext() and joinAny() taken at once get different tasks
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use Async\OperationCanceledException;
use Async\TaskSet;
use function Async\await;
use function Async\await_any_or_fail;
use function Async\suspend;
use function Async\timeout;

function show(string $name, Future $future): void
{
    try {
        $result = await($future);
        echo $name, ': ', $result, "\n";
    } catch (Throwable $e) {
        echo $name, ': ', get_class($e), ': ', $e->getMessage(), "\n";
    }
}

echo "One task each, in the order of the calls\n";
$set = new TaskSet();
foreach (['a', 'b', 'c', 'd'] as $value) {
    $set->spawn(static fn() => $value);
}
$futures = ['next 1' => $set->joinNext(), 'next 2' => $set->joinNext(), 'any' => $set->joinAny(), 'next 3' => $set->joinNext()];
array_walk($futures, static fn(Future $future, string $name) => show($name, $future));
echo 'left: ', count($set), "\n";

echo "joinAny() leaves the failure to joinNext() and takes its task out of the set\n";
$set = new TaskSet();
$set->spawn(static fn() => throw new RuntimeException('failed'));
$set->spawn(static fn() => 'b');
$any = $set->joinAny();
$next = $set->joinNext();
show('any', $any);
show('next', $next);
echo 'left: ', count($set), "\n";

echo "A Future dropped after a timeout does not take the task\n";
$set = new TaskSet();
$release = new FutureState();
$set->spawn(static function () use ($release): string {
    return await(new Future($release));
});
try {
    await($set->joinNext(), timeout(1));
} catch (OperationCanceledException) {
    echo "timeout\n";
}
$release->complete('slow');
show('asked again', $set->joinNext());

echo "More Futures than tasks\n";
$set = new TaskSet();
$set->spawn(static fn() => 'a');
$futures = [$set->joinNext(), $set->joinNext(), $set->joinNext(), $set->joinAny()];
show('first', $futures[0]);
$set->spawn(static fn() => 'spawned later');
show('second', $futures[1]);
$set->close();
show('third', $futures[2]);
show('fourth', $futures[3]);

echo "The Futures outlive the set\n";
function futures_of_a_dropped_set(): array
{
    $set = new TaskSet();
    $set->spawn(static fn() => 'a');

    return [$set->joinNext(), $set->joinNext()];
}
[$first, $second] = futures_of_a_dropped_set();
show('first', $first);
show('second', $second);

echo "Nobody waits for the second Future: its task stays\n";
$set = new TaskSet();
$set->spawn(static fn() => 'a');
$set->spawn(static fn() => 'b');
echo await_any_or_fail([$set->joinNext(), $set->joinNext()]), ', left: ', count($set), "\n";

echo "The set is closed and empty when the Future is awaited again\n";
foreach (['joinNext', 'joinAny'] as $method) {
    $set = new TaskSet();
    $release = new FutureState();
    $set->spawn(static fn() => await(new Future($release)));
    $future = $set->$method();
    try {
        await($future, timeout(1));
    } catch (OperationCanceledException) {
    }
    $release->complete('taken');
    show('another', $set->joinNext());
    $set->close();
    show($method, $future);
}

echo "A Future that is awaited again takes the task that ended meanwhile\n";
$again = [
    'await()' => static fn(Future $future) => await($future),
    'await_any_or_fail()' => static fn(Future $future) => await_any_or_fail([$future]),
    'generator' => static fn(Future $future) => await_any_or_fail((static fn() => yield $future)()),
    'map()' => static fn(Future $future) => await($future->map(static fn(string $value) => $value)),
];
foreach (['joinNext', 'joinAny'] as $method) {
    foreach ($again as $name => $wait) {
        $set = new TaskSet();
        $release = new FutureState();
        $set->spawn(static fn() => await(new Future($release)));
        $future = $set->$method();
        try {
            await($future, timeout(1));
        } catch (OperationCanceledException) {
        }
        $release->complete('late');
        for ($i = 0; $i < 5; $i++) {
            suspend();
        }
        echo $method, ', ', $name, ', left: ', count($set), ', ', $wait($future), ', left: ', count($set), "\n";
    }
}
?>
--EXPECT--
One task each, in the order of the calls
next 1: a
next 2: b
any: c
next 3: d
left: 0
joinAny() leaves the failure to joinNext() and takes its task out of the set
any: b
next: RuntimeException: failed
left: 0
A Future dropped after a timeout does not take the task
timeout
asked again: slow
More Futures than tasks
first: a
second: spawned later
third: Async\AsyncException: The TaskSet is closed and has no tasks left
fourth: Async\AsyncException: The TaskSet is closed and has no tasks left
The Futures outlive the set
first: a
second: Async\AsyncException: The TaskSet is closed and has no tasks left
Nobody waits for the second Future: its task stays
a, left: 1
The set is closed and empty when the Future is awaited again
another: taken
joinNext: Async\AsyncException: The TaskSet is closed and has no tasks left
another: taken
joinAny: Async\AsyncException: The TaskSet is closed and has no tasks left
A Future that is awaited again takes the task that ended meanwhile
joinNext, await(), left: 1, late, left: 0
joinNext, await_any_or_fail(), left: 1, late, left: 0
joinNext, generator, left: 1, late, left: 0
joinNext, map(), left: 1, late, left: 0
joinAny, await(), left: 1, late, left: 0
joinAny, await_any_or_fail(), left: 1, late, left: 0
joinAny, generator, left: 1, late, left: 0
joinAny, map(), left: 1, late, left: 0
