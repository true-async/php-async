--TEST--
An exception that appears while a kept coroutine's exception is reported at shutdown is fatal, not handed back to the handler
--FILE--
<?php

use function Async\spawn;

set_exception_handler(function (Throwable $e) {
    echo "handler: ", $e->getMessage(), "\n";
    $GLOBALS['kept'][] = spawn(function () {
        throw new Error("from the handler");
    });
});

$coroutines = [spawn(function () {
    throw new Error("boom");
})];

echo "main ends\n";
?>
--EXPECTF--
main ends
handler: boom

Fatal error: Uncaught Error: from the handler in %s:%d
Stack trace:
#0 [internal function]: {closure:%s}()
#1 {main}
  thrown in %s on line %d
