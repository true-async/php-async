--TEST--
A Future mapper that fails before anyone awaits it does not end the main script: nobody closed the scope
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use function Async\delay;
use function Async\spawn;
use function Async\suspend;

$state = new FutureState();
$failed = (new Future($state))->map(function () {
    throw new \RuntimeException('mapper failed');
});

$neighbour = spawn(function () {
    delay(100);
    echo "neighbour finished\n";
});

// A coroutine that has not started yet would be cancelled by the failure.
while (!$neighbour->isStarted()) {
    suspend();
}

spawn(function () use ($state) {
    $state->complete(1);
});

delay(50);

try {
    $failed->await();
} catch (\RuntimeException $e) {
    echo "caught: ", $e->getMessage(), "\n";
}

echo "main ends\n";
?>
--EXPECT--
caught: mapper failed
main ends
neighbour finished
