--TEST--
An exception read with Coroutine::getException() is observed and not reported at shutdown
--FILE--
<?php

use function Async\spawn;
use function Async\suspend;

$coroutine = spawn(function () {
    throw new Error("boom");
});

suspend();
echo "read: ", $coroutine->getException()->getMessage(), "\n";
echo "main ends\n";
?>
--EXPECT--
read: boom
main ends
