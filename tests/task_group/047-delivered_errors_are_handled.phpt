--TEST--
TaskGroup: an error that the script was given is not reported again when the group goes
--FILE--
<?php

use Async\CompositeException;
use Async\OperationCanceledException;
use Async\Scope;
use Async\TaskGroup;
use Async\TaskSet;
use function Async\await;
use function Async\delay;
use function Async\iterate;
use function Async\spawn;
use function Async\timeout;

function group(string $class = TaskGroup::class, int $failures = 1): TaskGroup|TaskSet
{
    $group = new $class();

    for ($i = 1; $i <= $failures; $i++) {
        $group->spawn(static fn() => throw new RuntimeException("task $i"));
    }

    return $group;
}

$cases = [
    'all()' => static function (): void {
        $group = group();
        await($group->all());
    },
    'all() of a settled group' => static function (): void {
        $group = group();
        delay(1);
        await($group->all());
    },
    'any()' => static function (): void {
        $group = group(failures: 2);
        await($group->any());
    },
    'any() of a settled group' => static function (): void {
        $group = group(failures: 2);
        delay(1);
        await($group->any());
    },
    'race()' => static function (): void {
        $group = group();
        await($group->race());
    },
    'race() of a settled group' => static function (): void {
        $group = group();
        delay(1);
        await($group->race());
    },
    'two joinNext() of a TaskSet' => static function (): void {
        $set = group(TaskSet::class, failures: 2);
        foreach ([$set->joinNext(), $set->joinNext()] as $future) {
            try {
                await($future);
            } catch (RuntimeException $e) {
                echo '  caught: ', $e->getMessage(), "\n";
            }
        }
    },
    'foreach' => static function (): void {
        $group = group();
        $group->close();
        foreach ($group as [$result, $error]) {
            throw $error;
        }
    },
    'race(), another task failed' => static function (): void {
        $group = group(failures: 2);
        try {
            await($group->race());
        } catch (RuntimeException $e) {
            echo '  caught: ', $e->getMessage(), "\n";
        }
    },
    'suppressErrors(), a task failed later' => static function (): void {
        $group = group();
        delay(1);
        $group->suppressErrors();
        $group->spawn(static fn() => throw new RuntimeException('the later one'));
        delay(1);
    },
    'cancel() after a failure' => static function (): void {
        $group = group();
        $group->spawn(static fn() => delay(1000));
        delay(1);
        $group->cancel();
        $group->awaitCompletion();
    },
    'foreach left at the first error' => static function (): void {
        $group = group(failures: 2);
        $group->spawn(static fn() => delay(3));
        $group->close();
        delay(1);
        foreach ($group as [$result, $error]) {
            echo '  got: ', $error->getMessage(), "\n";
            break;
        }
        delay(5);
    },
    'foreach over a finished group left at the first error' => static function (): void {
        $group = group(failures: 2);
        $group->close();
        delay(1);
        foreach ($group as [$result, $error]) {
            throw $error;
        }
    },
    'iterate() left at the first error' => static function (): void {
        $group = group(failures: 2);
        $group->spawn(static fn() => delay(3));
        $group->close();
        delay(1);
        iterate($group, static function (array $item): bool {
            echo '  got: ', $item[1]->getMessage(), "\n";
            return false;
        });
        delay(5);
    },
    'iterate() stopped before it passed the second error' => static function (): void {
        $group = group(failures: 2);
        $group->spawn(static fn() => delay(3));
        $group->close();
        try {
            iterate($group, static function (array $item): void {
                delay(1);
                throw $item[1];
            });
        } catch (RuntimeException $e) {
            echo '  caught: ', $e->getMessage(), "\n";
        }
        delay(5);
    },
    'await() timed out' => static function (): void {
        $group = new TaskGroup();
        $group->spawn(static function (): void {
            delay(5);
            throw new RuntimeException('late');
        });
        $all = $group->all();
        try {
            await($all, timeout(1));
        } catch (OperationCanceledException) {
        }
        delay(10);
    },
    'await() timed out, getErrors()' => static function (): void {
        $group = new TaskGroup();
        $group->spawn(static function (): void {
            delay(5);
            throw new RuntimeException('late');
        });
        $group->close();
        $all = $group->all();
        try {
            await($all, timeout(1));
        } catch (OperationCanceledException) {
        }
        $group->awaitCompletion();
        $group->getErrors();
    },
    'Future::cancel()' => static function (): void {
        $group = group();
        $all = $group->all();
        $all->ignore();
        $all->cancel();
        delay(1);
    },
    'a task timed out' => static function (): void {
        $group = new TaskGroup();
        $group->spawn(static fn() => await(spawn(static fn() => delay(1000)), timeout(1)));
        $group->close();
        $group->awaitCompletion();
    },
    'a task timed out after a safe cancel()' => static function (): void {
        $group = new TaskGroup(scope: Scope::inherit()->allowZombies());
        $group->spawn(static function (): void {
            delay(3);
            await(spawn(static fn() => delay(1000)), timeout(1));
        });
        delay(1);
        $group->cancel();
        $group->awaitCompletion();
    },
    'nobody asked' => static function (): void {
        $group = group();
        delay(1);
    },
];

foreach ($cases as $name => $case) {
    echo $name, "\n";
    $scope = new Scope();
    $scope->setExceptionHandler(static function (Scope $scope, $coroutine, Throwable $e): void {
        $errors = $e instanceof CompositeException ? $e->getExceptions() : [$e];
        echo '  reported: ', implode(', ', array_map(static fn($e) => $e->getMessage(), $errors)), "\n";
    });
    $coroutine = $scope->spawn(static function () use ($case): void {
        try {
            $case();
        } catch (Throwable $e) {
            echo '  caught: ', $e::class, "\n";
        }
    });
    await($coroutine);
    delay(1);
}

?>
--EXPECT--
all()
  caught: Async\CompositeException
all() of a settled group
  caught: Async\CompositeException
any()
  caught: Async\CompositeException
any() of a settled group
  caught: Async\CompositeException
race()
  caught: RuntimeException
race() of a settled group
  caught: RuntimeException
two joinNext() of a TaskSet
  caught: task 1
  caught: task 2
foreach
  caught: RuntimeException
race(), another task failed
  caught: task 1
  reported: task 2
suppressErrors(), a task failed later
  reported: the later one
cancel() after a failure
  reported: task 1
foreach left at the first error
  got: task 1
  reported: task 2
foreach over a finished group left at the first error
  caught: RuntimeException
iterate() left at the first error
  got: task 1
  reported: task 2
iterate() stopped before it passed the second error
  caught: task 1
  reported: task 2
await() timed out
  reported: late
await() timed out, getErrors()
Future::cancel()
  reported: task 1
a task timed out
  reported: Operation has been cancelled
a task timed out after a safe cancel()
  reported: Operation has been cancelled
nobody asked
  reported: task 1
