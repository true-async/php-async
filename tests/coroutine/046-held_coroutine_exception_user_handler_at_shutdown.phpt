--TEST--
An unobserved exception of a kept coroutine reaches set_exception_handler() at shutdown
--FILE--
<?php

use function Async\spawn;

set_exception_handler(function (Throwable $e) {
    echo "handler: ", $e->getMessage(), "\n";
});

$coroutine = spawn(function () {
    throw new Error("boom");
});

echo "main ends\n";
?>
--EXPECT--
main ends
handler: boom
