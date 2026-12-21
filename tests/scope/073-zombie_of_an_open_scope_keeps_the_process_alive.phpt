--TEST--
A coroutine whose neighbour failed is not cancelled when the main script ends: nobody closed its scope
--FILE--
<?php

use function Async\delay;
use function Async\spawn;

spawn(function () {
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

spawn(function () {
    delay(50);
    echo "neighbour finished\n";
});

echo "main ends\n";
?>
--EXPECT--
main ends
neighbour finished
work done after boom
