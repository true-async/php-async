--TEST--
A coroutine whose neighbour failed is not cancelled when the main script ends: nobody closed its scope
--FILE--
<?php

use function Async\delay;
use function Async\spawn;
use function Async\suspend;

$neighbour = spawn(function () {
    delay(50);
    echo "neighbour finished\n";
});

spawn(function () use ($neighbour) {
    // A coroutine that has not started yet would be cancelled by the failure.
    while (!$neighbour->isStarted()) {
        suspend();
    }

    // The handle is kept, so the exception waits for an await() instead of ending the script.
    $failed = spawn(function () {
        throw new \RuntimeException('boom');
    });

    delay(100);

    try {
        Async\await($failed);
    } catch (\RuntimeException $e) {
        echo "work done after ", $e->getMessage(), "\n";
    }
});

echo "main ends\n";
?>
--EXPECT--
main ends
neighbour finished
work done after boom
