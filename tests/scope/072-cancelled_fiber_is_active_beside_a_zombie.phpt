--TEST--
A cancelled fiber that waits in its finally block counts as active: the zombie beside it finishes
--FILE--
<?php

use Async\Scope;
use function Async\delay;
use function Async\suspend;

$fiber = new Fiber(function () {
    try {
        Fiber::suspend();
    } finally {
        delay(200);
        echo "fiber finished\n";
    }
});
$fiber->start();

$scope = (new Scope())->allowZombies();
$zombie = $scope->spawn(function () {
    delay(50);
    echo "zombie finished\n";
});

while (!$zombie->isStarted()) {
    suspend();
}

$scope->dispose();
unset($fiber);
echo "main ends\n";
?>
--EXPECT--
main ends
zombie finished
fiber finished
