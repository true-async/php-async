--TEST--
TaskGroup: a scope cancelled while its coroutine awaits a group is not a failure
--FILE--
<?php

use Async\AsyncCancellation;
use Async\Scope;
use Async\TaskGroup;
use Async\TaskSet;
use function Async\await;
use function Async\delay;

$wait = [
    'all' => static fn($group) => await($group->all()),
    'any' => static fn($group) => await($group->any()),
    'race' => static fn($group) => await($group->race()),
    'joinAll' => static fn($group) => await($group->joinAll()),
    'foreach' => static fn($group) => iterator_to_array($group),
    'delay' => static fn() => delay(1000),
];
$end = [
    'cancel' => static fn(Scope $scope) => $scope->cancel(),
    'dispose' => static fn(Scope $scope) => $scope->dispose(),
    'timeout' => static fn(Scope $scope) => $scope->disposeAfterTimeout(1),
];
$kept = [];

foreach ($end as $how => $stop) {
    foreach ($wait as $name => $body) {
        foreach ([false, true] as $keep) {
            $scope = new Scope();
            $scope->setExceptionHandler(static function (Scope $scope, $coroutine, Throwable $e): void {
                echo 'reported: ', $e::class, "\n";
            });
            $coroutine = $scope->spawn(static function () use ($name, $body, $keep, &$kept): void {
                $group = $name === 'joinAll' ? new TaskSet() : new TaskGroup();
                $group->spawn(static fn() => delay(1000));
                $group->spawn(static fn() => delay(1000));

                if ($keep) {
                    $kept[] = $group;
                }

                $body($group);
            });
            delay(1);
            $stop($scope);

            try {
                await($coroutine);
            } catch (AsyncCancellation) {
                continue;
            } catch (Throwable $e) {
                echo "$how, $name: ", $e::class, "\n";
            }
        }
    }
}

/* The same without a handler, where a failure would end the script. */
$scope = new Scope();
$scope->spawn(static function (): void {
    $group = new TaskGroup();
    $group->spawn(static fn() => delay(1000));
    await($group->all());
});
$scope->disposeAfterTimeout(1);
delay(20);

$scope = new Scope();
$coroutine = $scope->spawn(static function (): void {
    $group = new TaskGroup();
    $group->spawn(static fn() => delay(1000));

    try {
        delay(1000);
    } finally {
        await($group->all());
    }
});
delay(1);
$scope->cancel();

try {
    await($coroutine);
} catch (AsyncCancellation) {
    echo "cancelled\n";
}

echo "done\n";

?>
--EXPECT--
cancelled
done
