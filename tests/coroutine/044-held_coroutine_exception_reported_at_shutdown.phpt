--TEST--
An exception of a coroutine whose handle is kept and never awaited is reported at shutdown
--FILE--
<?php

use function Async\spawn;

$coroutine = spawn(function () {
    throw new Error("boom");
});

echo "main ends\n";
?>
--EXPECTF--
main ends

Fatal error: Uncaught Error: boom in %s:%d
Stack trace:
#0 [internal function]: {closure:%s}()
#1 {main}
  thrown in %s on line %d
