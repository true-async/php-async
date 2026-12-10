--TEST--
A kept coroutine's exception that cancels its scope is reported, not only the sibling's cancellation
--FILE--
<?php

use function Async\spawn;
use function Async\await;

$coroutine = spawn(function () {
    throw new Error("boom");
});

try {
    await(spawn(fn () => 1));
} catch (Async\AsyncCancellation $e) {
    echo "sibling: ", $e->getMessage(), "\n";
}

echo "main ends\n";
?>
--EXPECTF--
sibling: Coroutine cancelled
main ends

Fatal error: Uncaught Error: boom in %s:%d
Stack trace:
#0 [internal function]: {closure:%s}()
#1 {main}
  thrown in %s on line %d
