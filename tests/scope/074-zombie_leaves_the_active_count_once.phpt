--TEST--
A zombie coroutine leaves the active coroutine count once, however many of its neighbours fail
--FILE--
<?php

use Async\Scope;
use function Async\await;
use function Async\delay;
use function Async\spawn;

for ($i = 0; $i < 3; $i++) {
    spawn(fn() => delay(200));
}

$scope = (new Scope())->allowZombies();
$scope->spawn(fn() => delay(200));

$failed = [];

for ($i = 0; $i < 3; $i++) {
    $failed[] = $scope->spawn(function () {
        delay(1);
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
