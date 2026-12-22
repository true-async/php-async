--TEST--
Async\protect() defers the cancellation of the last zombie coroutine to the end of the protected section
--FILE--
<?php

use Async\Scope;
use function Async\delay;
use function Async\protect;
use function Async\suspend;

$scope = (new Scope())->allowZombies();
$entered = false;
$zombie = $scope->spawn(function () use (&$entered) {
    delay(20);

    protect(function () use (&$entered) {
        $entered = true;
        delay(50);
        echo "committed\n";
    });

    delay(10000);
    echo "slept\n";
});

// Holds the process until the zombie has entered protect().
Async\spawn(function () use (&$entered) {
    while (!$entered) {
        delay(5);
    }
});

while (!$zombie->isStarted()) {
    suspend();
}

$scope->dispose();
echo "main ends\n";
?>
--EXPECT--
main ends
committed
