--TEST--
Output Buffer: exit() in a coroutine while the main script is suspended in the callback of its last flush
--FILE--
<?php

use function Async\delay;
use function Async\spawn;
use function Async\suspend;

/* The callback is cancelled, and the buffer goes out as it is. */
final class Sync
{
    public static bool $flushing = false;
}

ob_start(function ($buffer) {
    Sync::$flushing = true;
    delay(1000);

    return "not reached";
});

spawn(function () {
    while (!Sync::$flushing) {
        suspend();
    }

    exit(0);
});

delay(1);
echo "body\n";

?>
--EXPECT--
body
