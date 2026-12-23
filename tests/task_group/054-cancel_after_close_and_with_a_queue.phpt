--TEST--
TaskGroup: cancel() works after close() and ends the queued tasks without starting them
--FILE--
<?php

use Async\AsyncCancellation;
use Async\Future;
use Async\Scope;
use Async\TaskGroup;
use Async\TaskSet;
use function Async\await;
use function Async\delay;
use function Async\suspend;

// Releasing the argument of a queued task runs code that uses the group.
final class Argument
{
    public function __construct(private TaskGroup $group)
    {
    }

    public function __destruct()
    {
        echo 'argument released, errors: ', count($this->group->getErrors()), "\n";
    }
}

function show(string $name, Future $future): void
{
    try {
        $result = json_encode(await($future));
        echo $name, ': ', $result, "\n";
    } catch (Throwable $e) {
        echo $name, ': ', get_class($e), ': ', $e->getMessage(), "\n";
    }
}

$task = static function (string $name): string {
    echo $name, " started\n";

    try {
        delay(10_000);
    } catch (AsyncCancellation $e) {
        echo $name, ': ', $e->getMessage(), "\n";
        delay(1);
        echo $name, " cleaned up\n";
    }

    return $name;
};

echo "cancel() after close(), then again\n";
$group = new TaskGroup(scope: new Scope());
$group->spawn($task, 'a');
suspend();
$group->close();
$group->cancel(new AsyncCancellation('stop'));
suspend();
$group->cancel();
$group->awaitCompletion();

echo "cancel() with a queue\n";
$group = new TaskGroup(concurrency: 1, scope: new Scope());
$group->spawn($task, 'a');
$group->spawn($task, 'b', new Argument($group));
suspend();
$group->cancel();
$group->awaitCompletion();
echo implode(', ', $group->getResults()), "\n";
echo implode(', ', array_map(static fn(Throwable $e) => $e->getMessage(), $group->getErrors())), "\n";

echo "Futures of a cancelled TaskSet\n";
$set = new TaskSet(concurrency: 1, scope: new Scope());
$set->spawn($task, 'a');
$set->spawn($task, 'b');
$futures = [$set->joinNext(), $set->joinNext(), $set->joinNext()];
suspend();
$set->cancel();
array_walk($futures, static fn(Future $future, int $i) => show('next ' . $i, $future));
?>
--EXPECT--
cancel() after close(), then again
a started
a: stop
a cleaned up
cancel() with a queue
a started
argument released, errors: 1
a: TaskGroup cancelled
a cleaned up
a
TaskGroup cancelled
Futures of a cancelled TaskSet
a started
next 0: Async\AsyncCancellation: TaskGroup cancelled
a: TaskGroup cancelled
a cleaned up
next 1: "a"
next 2: Async\AsyncException: The TaskSet is closed and has no tasks left
