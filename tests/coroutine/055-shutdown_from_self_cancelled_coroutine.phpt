--TEST--
Coroutine: a graceful shutdown started by a coroutine that has cancelled itself does not leak its cancellation
--FILE--
<?php

use function Async\current_coroutine;
use function Async\delay;
use function Async\graceful_shutdown;
use function Async\spawn;

spawn(static function (): void {
    current_coroutine()->cancel();
    graceful_shutdown();
    echo "the coroutine goes on\n";
});
delay(10);
?>
--EXPECT--
the coroutine goes on
