--TEST--
A scope whose coroutine failed can still be closed: its zombies do not keep the process alive
--FILE--
<?php

use Async\Scope;
use function Async\await;
use function Async\delay;
use function Async\spawn;
use function Async\suspend;

$start = hrtime(true);

register_shutdown_function(function () use ($start) {
    echo "in time: ", (hrtime(true) - $start) / 1e9 < 5 ? "yes" : "no", "\n";
});

$close = [
    'cancel' => fn(Scope $scope) => $scope->cancel(),
    'dispose' => fn(Scope $scope) => $scope->dispose(),
    'disposeSafely' => fn(Scope $scope) => $scope->disposeSafely(),
    'disposeAfterTimeout' => fn(Scope $scope) => $scope->disposeAfterTimeout(20),
    'destructor' => fn(Scope $scope) => null,
];

foreach ($close as $name => $closeScope) {
    $scope = (new Scope())->allowZombies();
    $zombie = $scope->spawn(function () use ($name) {
        try {
            delay(10000);
            echo $name, ": slept\n";
        } catch (\Async\AsyncCancellation $e) {
            // Counted below: the order of the zombies is not fixed.
            $GLOBALS['cancelled'][] = $name;
        }
    });

    $failed = $scope->spawn(function () use ($zombie) {
        while (!$zombie->isStarted()) {
            suspend();
        }
        throw new \RuntimeException('boom');
    });

    // Nobody awaits the failure yet, so it cancels the scope.
    while (!$failed->isCompleted()) {
        delay(1);
    }

    if (!$scope->isCancelled()) {
        echo $name, ": the failure did not cancel the scope\n";
    }

    try {
        await($failed);
    } catch (\RuntimeException $e) {
    }

    $closeScope($scope);
    unset($scope);
}

register_shutdown_function(function () {
    sort($GLOBALS['cancelled']);
    echo implode(", ", $GLOBALS['cancelled']), "\n";
});

$failed = null;
$group = new \Async\TaskGroup();
$group->spawn(function () use (&$failed) {
    $zombie = spawn(function () {
        try {
            delay(10000);
            echo "TaskGroup: slept\n";
        } catch (\Async\AsyncCancellation $e) {
            $GLOBALS['cancelled'][] = 'TaskGroup destructor';
        }
    });

    $failed = spawn(function () use ($zombie) {
        while (!$zombie->isStarted()) {
            suspend();
        }
        throw new \RuntimeException('boom');
    });
});

while ($failed === null || !$failed->isCompleted()) {
    delay(1);
}

try {
    await($failed);
} catch (\RuntimeException $e) {
}

unset($group);

echo "main ends\n";
?>
--EXPECT--
main ends
in time: yes
TaskGroup destructor, cancel, destructor, dispose, disposeAfterTimeout, disposeSafely
