--TEST--
A user handler reporting a kept coroutine's exception at shutdown that fails itself does not leave the coroutine it has started
--FILE--
<?php

use function Async\spawn;
use function Async\delay;

/* The handler ends with a bailout, and its coroutine has a timer that outlives the script. */

set_exception_handler(function (Throwable $e) {
    echo "handler: ", $e->getMessage(), "\n";
    spawn(function () {
        delay(3600000);
        echo "must not run\n";
    });
    delay(1);
    throw new LogicException("log failed");
});

$coroutines = [spawn(function () {
    throw new Error("boom");
})];

echo "main ends\n";
?>
--EXPECTF--
main ends
handler: boom

Fatal error: Uncaught LogicException: log failed in %s:%d
Stack trace:
#0 [internal function]: {closure:%s}(Object(Error))
#1 {main}
  thrown in %s on line %d
