--TEST--
TaskGroup: a Future that nobody awaits warns only of errors that nobody was given
--FILE--
<?php

use Async\CompositeException;
use Async\OperationCanceledException;
use Async\Scope;
use Async\TaskGroup;
use function Async\await;
use function Async\delay;
use function Async\spawn;
use function Async\timeout;

function scope(): Scope
{
    $scope = new Scope();
    $scope->setExceptionHandler(static function ($scope, $coroutine, Throwable $e): void {
        echo 'scope: ', $e::class, ', ', $e->getMessage(), "\n";
    });

    return $scope;
}

/* Never awaited: the Future names the errors. */
$scope = scope();
await($scope->spawn(static function (): void {
    $group = new TaskGroup();

    foreach (['one', 'two'] as $name) {
        $group->spawn(static fn() => throw new RuntimeException($name));
    }

    $all = $group->all();
    delay(1);
}));
delay(1);

/* Nothing to warn of: the tasks are cancelled, or their errors go to another await(). */
$scope = scope();
await($scope->spawn(static function (): void {
    foreach (['cancel', 'await'] as $then) {
        $group = new TaskGroup();
        $group->spawn(static function (): void {
            delay(20);
            throw new RuntimeException('failed');
        });
        $all = $group->all();
        $race = $group->race();

        foreach ([$all, $race] as $future) {
            try {
                await($future, timeout(1));
            } catch (OperationCanceledException) {
            }
        }

        if ($then === 'cancel') {
            $group->cancel();
            $group->awaitCompletion();
            continue;
        }

        $other = spawn(static function () use ($group): void {
            try {
                await($group->race());
            } catch (RuntimeException $e) {
                echo $e::class, "\n";
            }
        });

        try {
            await($group->all());
        } catch (CompositeException $e) {
            echo $e::class, "\n";
        }

        await($other);
    }
}));

echo "done\n";

?>
--EXPECT--
scope: Async\CompositeException, one, two
RuntimeException
Async\CompositeException
done
