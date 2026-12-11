--TEST--
An unobserved exception of a coroutine kept in a static property reaches set_exception_handler() at shutdown
--FILE--
<?php

use function Async\spawn;

final class Holder
{
    public static $coroutine;
}

set_exception_handler(function (Throwable $e) {
    echo "handler: ", $e->getMessage(), "\n";
});

Holder::$coroutine = spawn(function () {
    throw new Error("boom");
});

echo "main ends\n";
?>
--EXPECT--
main ends
handler: boom
