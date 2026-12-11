--TEST--
An unobserved exception of a coroutine kept in an array is reported at shutdown
--FILE--
<?php

use function Async\spawn;

$coroutines = [spawn(function () {
    throw new Error("boom");
})];

echo "main ends\n";
?>
--EXPECTF--
main ends

Fatal error: Uncaught Error: boom in %s:%d
Stack trace:
#0 [internal function]: {closure:%s}()
#1 {main}
  thrown in %s on line %d
