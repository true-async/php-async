--TEST--
The last zombie coroutine keeps its cleanup when it was cancelled before the process ran out of active coroutines
--FILE--
<?php

use Async\Scope;
use function Async\delay;
use function Async\suspend;

$scope = (new Scope())->allowZombies();
$zombie = $scope->spawn(function () {
    try {
        delay(10000);
    } finally {
        delay(100);
        echo "cleaned up\n";
    }
});

while (!$zombie->isStarted()) {
    suspend();
}

$scope->dispose();
$zombie->cancel();
delay(1);
echo "main ends\n";
?>
--EXPECT--
main ends
cleaned up
