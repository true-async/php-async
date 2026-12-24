--TEST--
TaskSet: a task stays in the set when the map() of its Future was cancelled, and goes to the next who asks
--FILE--
<?php

use Async\TaskSet;
use function Async\await;
use function Async\suspend;
use function Async\timeout;

foreach (['await', 'map'] as $kind) {
    $set = new TaskSet();
    $set->spawn(static function (): string {
        suspend();
        return 'task';
    });
    $future = $set->joinNext();
    $future->map(static fn($value) => $value)->ignore()->cancel();

    for ($i = 0; $i < 5; $i++) {
        suspend();
    }

    echo 'left: ', count($set), "\n";
    echo $kind, ': ', await($kind === 'map' ? $future->map(strtoupper(...)) : $future, timeout(1000)), "\n";
    echo 'left: ', count($set), "\n";
}

?>
--EXPECT--
left: 1
await: task
left: 0
left: 1
map: TASK
left: 0
