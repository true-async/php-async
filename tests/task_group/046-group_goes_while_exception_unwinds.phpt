--TEST--
TaskGroup: a group that goes while an exception unwinds its coroutine leaves the exception as it is
--FILE--
<?php

use Async\AsyncCancellation;
use Async\Coroutine;
use Async\Scope;
use Async\TaskGroup;
use function Async\await;
use function Async\delay;

function show(string $name, Coroutine $coroutine): void
{
    try {
        await($coroutine);
        echo "$name: returned\n";
    } catch (Throwable $exception) {
        echo "$name: ", $exception::class, ' "', $exception->getMessage(), '", previous: ',
            get_debug_type($exception->getPrevious()), "\n";
    }
}

$scope = new Scope();
$coroutine = $scope->spawn(static function () use ($scope): void {
    $group = new TaskGroup(scope: $scope);
    delay(10000);
});
delay(5);
$coroutine->cancel(new AsyncCancellation('mine'));
delay(5);
show('group in the scope of the coroutine', $coroutine);

$scope = new Scope();
$coroutine = $scope->spawn(static function (): void {
    $group = new TaskGroup();
    $group->spawn(static fn() => throw new DomainException('from the task'));
    delay(10000);
});
delay(5);
$coroutine->cancel(new AsyncCancellation('mine'));
delay(5);
show('failed task', $coroutine);

$scope = new Scope();
show('all() throws', $scope->spawn(static function (): array {
    $group = new TaskGroup();
    $group->spawn(static fn() => throw new DomainException('from the task'));

    return await($group->all());
}));
?>
--EXPECT--
group in the scope of the coroutine: Async\AsyncCancellation "mine", previous: null
failed task: Async\AsyncCancellation "mine", previous: null
all() throws: Async\CompositeException "", previous: null
