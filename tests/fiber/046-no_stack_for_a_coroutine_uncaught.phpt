--TEST--
A coroutine that gets no stack ends the script like any other whose exception nobody catches
--FILE--
<?php

use function Async\delay;
use function Async\spawn;
use function Async\suspend;

for ($i = 0; $i < 6; $i++) {
    spawn(function () {
        try {
            delay(60000);
        } finally {
            echo "finally\n";
        }
    });
}

suspend();
ini_set('fiber.stack_size', '1K');
spawn(fn() => 'never');
delay(60000);
echo "never\n";

?>
--EXPECTF--
finally
finally
finally
finally
finally
finally

Fatal error: Uncaught Exception: Fiber stack size is too small, it needs to be at least %d bytes in %s:%d
Stack trace:
#0 {main}
  thrown in %s on line 19
