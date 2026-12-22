--TEST--
A zombie coroutine is not cancelled while an active coroutine is left, even one that only awaits the zombie
--FILE--
<?php

use Async\Scope;
use function Async\await;
use function Async\delay;
use function Async\spawn;
use function Async\suspend;

$scope = (new Scope())->allowZombies();
$zombie = $scope->spawn(function () {
    delay(100);
    return "zombie finished";
});

while (!$zombie->isStarted()) {
    suspend();
}

$scope->dispose();

spawn(function () use ($zombie) {
    echo await($zombie), "\n";
});

echo "main ends\n";
?>
--EXPECT--
main ends
zombie finished
