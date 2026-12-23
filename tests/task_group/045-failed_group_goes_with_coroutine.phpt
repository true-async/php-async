--TEST--
TaskGroup: a failure nobody asked for cancels the coroutine whose variables held the group
--FILE--
<?php

use Async\Scope;
use Async\TaskGroup;
use function Async\await;
use function Async\delay;

$scope = new Scope();
$coroutine = $scope->spawn(static function (): string {
    $group = new TaskGroup();
    $group->spawn(static fn() => throw new LogicException('from the task'));
    delay(5);

    return 'value';
});

try {
    var_dump(await($coroutine));
} catch (Async\AsyncCancellation $cancellation) {
    echo $cancellation->getMessage(), "\n";
}
?>
--EXPECT--
Coroutine cancelled
