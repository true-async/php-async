--TEST--
await functions: a generator yields awaitables that have ended already
--FILE--
<?php

use Async\Future;
use Async\TaskGroup;
use function Async\await_all;
use function Async\await_all_or_fail;
use function Async\await_any_of_or_fail;
use function Async\await_any_or_fail;
use function Async\await_first_success;
use function Async\delay;

function failed(): Generator
{
    yield Future::failed(new RuntimeException('one'));
    yield Future::completed(2)->ignore();
}

function completed(): Generator
{
    yield Future::completed(1);
    yield Future::completed(2)->ignore();
}

function group(): Generator
{
    $group = new TaskGroup();
    $group->spawn(static fn() => throw new RuntimeException('task'));
    delay(1);
    yield $group->race();
}

$functions = [
    'await_all_or_fail' => await_all_or_fail(...),
    'await_any_or_fail' => await_any_or_fail(...),
    'await_any_of_or_fail' => static fn(iterable $items) => await_any_of_or_fail(1, $items),
    'await_all' => await_all(...),
    'await_first_success' => await_first_success(...),
];

foreach ($functions as $name => $function) {
    echo $name, "\n";

    foreach (['failed', 'completed', 'group'] as $source) {
        try {
            $result = [$function($source())];
            array_walk_recursive($result, static function (mixed &$value): void {
                $value = $value instanceof Throwable ? $value->getMessage() : $value;
            });
            echo "  $source: ", json_encode($result), "\n";
        } catch (RuntimeException $e) {
            echo "  $source: caught ", $e->getMessage(), "\n";
        }
    }
}

?>
--EXPECT--
await_all_or_fail
  failed: caught one
  completed: [[1,2]]
  group: caught task
await_any_or_fail
  failed: caught one
  completed: [1]
  group: caught task
await_any_of_or_fail
  failed: caught one
  completed: [[1]]
  group: caught task
await_all
  failed: [[{"1":2},["one"]]]
  completed: [[[1,2],[]]]
  group: [[[],["task"]]]
await_first_success
  failed: [[2,["one"]]]
  completed: [[1,[]]]
  group: [[null,["task"]]]
