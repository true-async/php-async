--TEST--
Coroutine: an exception thrown during a graceful shutdown neither interrupts the finally blocks of others nor hides their exceptions
--FILE--
<?php

use function Async\delay;
use function Async\spawn;
use function Async\suspend;

foreach ([1, 2, 3] as $number) {
    spawn(static function () use ($number): void {
        try {
            delay(5000);
        } finally {
            delay(10 * $number);
            echo "cleanup $number is over\n";
            throw new Exception("error $number");
        }
    });
}

suspend();
throw new Exception('ends the script');
?>
--EXPECTF--
cleanup 1 is over
cleanup 2 is over
cleanup 3 is over

Fatal error: Uncaught Exception: ends the script in %s:%d
%AException: error 1 in %s:%d
%AException: error 2 in %s:%d
%AException: error 3 in %s:%d
%A
