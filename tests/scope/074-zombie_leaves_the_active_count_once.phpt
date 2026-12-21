--TEST--
A zombie coroutine leaves the active coroutine count once, however many of its neighbours fail
--FILE--
<?php

use Async\Scope;
use function Async\await;
use function Async\delay;
use function Async\spawn;
use function Async\suspend;

for ($i = 0; $i < 3; $i++) {
    spawn(fn() => delay(200));
}

$scope = (new Scope())->allowZombies();
$zombie = $scope->spawn(fn() => delay(200));

$started = 0;
$failed = [];

for ($i = 0; $i < 3; $i++) {
    $failed[] = $scope->spawn(function () use (&$started, $zombie) {
        // A coroutine that has not started yet would be cancelled by the first failure.
        $started++;

        while ($started < 3 || !$zombie->isStarted()) {
            suspend();
        }

        throw new \RuntimeException('boom');
    });
}

foreach ($failed as $coroutine) {
    try {
        await($coroutine);
    } catch (\RuntimeException $e) {
        echo $e->getMessage(), "\n";
    }
}

// The main coroutine and the three outside the scope.
echo "active: ", Async\runtime_stats()['coroutines_active'], "\n";
?>
--EXPECT--
boom
boom
boom
active: 4
