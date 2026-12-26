--TEST--
A user handler reporting a kept coroutine's exception at shutdown that fails while its async work runs ends the process cleanly
--FILE--
<?php

use function Async\spawn;
use function Async\delay;

set_exception_handler(function (Throwable $e) {
    echo "handler: ", $e->getMessage(), "\n";
    spawn(function () {
        delay(1);
        throw new RuntimeException("log failed");
    });
    delay(20);
    echo "handler not resumed\n";
});

$coroutines = [spawn(function () {
    throw new Error("boom");
})];

echo "main ends\n";
?>
--EXPECTF--
main ends
handler: boom

Fatal error: Uncaught RuntimeException: log failed in %s:%d
Stack trace:
#0 [internal function]: {closure:%s}()
#1 {main}
  thrown in %s on line %d
