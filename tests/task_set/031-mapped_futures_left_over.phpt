--TEST--
TaskSet: Futures of map() that no task is left for harm neither the scope nor the code that closes the set
--FILE--
<?php

use Async\Scope;
use Async\TaskSet;
use function Async\await;
use function Async\spawn;
use function Async\suspend;

function settle(): void
{
    for ($i = 0; $i < 10; $i++) {
        suspend();
    }
}

$identity = static fn(string $value): string => $value;

echo "The scope of map() goes on\n";
$scope = new Scope();
$scope->spawn(static function (): void {
    settle();
    echo "neighbour done\n";
});
await($scope->spawn(static function () use ($identity): void {
    $set = new TaskSet();
    $set->spawn(static fn() => 'a');
    $first = $set->joinNext();
    $left = $set->joinNext()->map($identity);
    echo await($first), "\n";
    $set->close();
    settle();
    echo "still here\n";
}));
settle();

echo "Each of them is told\n";
$set = new TaskSet();
$set->spawn(static fn() => 'a');
$futures = [];
for ($i = 0; $i < 3; $i++) {
    $futures[] = $set->joinNext()->map($identity);
}
echo await($futures[0]), "\n";
$set->close();
foreach ([1, 2] as $i) {
    try {
        await($futures[$i]);
    } catch (Throwable $e) {
        echo $e->getMessage(), "\n";
    }
}

echo "The scope of map() is closed before the set\n";
$scope = new Scope();
[$set, $left] = await($scope->spawn(static function () use ($identity): array {
    $set = new TaskSet();
    $set->spawn(static fn() => 'a');
    $first = $set->joinNext();
    $left = $set->joinNext()->map($identity);
    await($first);

    return [$set, $left];
}));
$scope->dispose();
$set->close();
try {
    await($left);
} catch (Throwable $e) {
    echo $e->getMessage(), "\n";
}
echo "end\n";
?>
--EXPECT--
The scope of map() goes on
a
neighbour done
still here
Each of them is told
a
The TaskSet is closed and has no tasks left
The TaskSet is closed and has no tasks left
The scope of map() is closed before the set
The TaskSet is closed and has no tasks left
end
