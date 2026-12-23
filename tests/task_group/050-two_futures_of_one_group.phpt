--TEST--
TaskGroup: every all(), any() and foreach that waits for the end of the group gets its turn
--FILE--
<?php

use Async\TaskGroup;
use Async\TaskSet;
use function Async\await;
use function Async\await_all;
use function Async\delay;
use function Async\spawn;

function start(string $method, bool $fail, string $class = TaskGroup::class): array
{
    $group = new $class();
    $group->spawn(static function () use ($fail): string {
        delay(1);
        return $fail ? throw new RuntimeException('failed') : 'result';
    });

    return [$group->$method(), $group->$method(), $group->$method()];
}

foreach ([['all', false], ['all', true], ['any', true], ['joinAll', true, TaskSet::class]] as $case) {
    echo $case[0], "\n";

    foreach (start(...$case) as $future) {
        try {
            echo '  ' . implode(', ', await($future)) . "\n";
        } catch (Async\CompositeException $e) {
            echo '  ', $e->getExceptions()[0]->getMessage(), "\n";
        }
    }
}

$group = new TaskGroup();
$group->spawn(static fn() => null);
$loops = [];

foreach ([1, 2, 3] as $i) {
    $loops[] = spawn(static function () use ($group): void {
        foreach ($group as $item) {
        }
        echo "a loop ends\n";
    });
}

delay(1);
$group->close();

foreach ($loops as $loop) {
    await($loop);
}

/* The awaiter holds the last reference to the first Future. */
$slow = new TaskGroup();
$slow->spawn(static function (): string {
    delay(5);
    return 'slow';
});
$fast = new TaskGroup();
$fast->spawn(static fn() => 'fast');
[$results] = await_all((static function () use ($slow, $fast): Generator {
    foreach ([$slow, $fast] as $group) {
        $future = $group->all();
        $future->ignore();
        yield $future;
        unset($future);
    }
})(), preserveKeyOrder: true);
echo implode(', ', array_merge(...$results)), "\n";

?>
--EXPECT--
all
  result
  result
  result
all
  failed
  failed
  failed
any
  failed
  failed
  failed
joinAll
  failed
  failed
  failed
a loop ends
a loop ends
a loop ends
slow, fast
