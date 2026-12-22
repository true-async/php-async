--TEST--
TaskGroup, TaskSet: null for $concurrency means no limit, as the signature says
--FILE--
<?php
declare(strict_types=1);

use Async\Scope;
use Async\TaskGroup;
use Async\TaskSet;
use function Async\await;

foreach ([TaskGroup::class, TaskSet::class] as $class) {
    foreach ([new $class(null), new $class(scope: new Scope())] as $group) {
        $group->spawn(static fn() => 'done');
        echo $class, ': ', json_encode(array_values((array) await($group instanceof TaskSet ? $group->joinAll() : $group->all()))), "\n";
    }
}
?>
--EXPECT--
Async\TaskGroup: ["done"]
Async\TaskGroup: ["done"]
Async\TaskSet: ["done"]
Async\TaskSet: ["done"]
