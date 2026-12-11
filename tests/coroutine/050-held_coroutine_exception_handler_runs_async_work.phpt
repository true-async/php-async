--TEST--
A user exception handler that reports a kept coroutine's exception at shutdown can run async work
--FILE--
<?php

use function Async\spawn;
use function Async\delay;

set_exception_handler(function (Throwable $e) {
    delay(5);
    echo "handler: ", $e->getMessage(), "\n";
    spawn(function () {
        delay(5);
        echo "spawned by the handler\n";
    });
});

$coroutines = [spawn(function () {
    throw new Error("boom");
})];

echo "main ends\n";
?>
--EXPECT--
main ends
handler: boom
spawned by the handler
