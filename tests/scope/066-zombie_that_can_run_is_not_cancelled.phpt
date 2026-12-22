--TEST--
The last zombie coroutine is not cancelled while it can run without waiting for an event
--FILE--
<?php

use Async\Scope;
use function Async\delay;
use function Async\suspend;

$scope = (new Scope())->allowZombies();
$zombie = $scope->spawn(function () {
    for ($i = 0; $i < 1000; $i++) {
        suspend();
    }

    echo "zombie finished\n";
});

while (!$zombie->isStarted()) {
    suspend();
}

$scope->dispose();
echo "main ends\n";
?>
--EXPECT--
main ends
zombie finished
