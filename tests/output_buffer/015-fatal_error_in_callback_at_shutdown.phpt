--TEST--
Output Buffer: a fatal error in a callback that was the first to use coroutines ends them
--FILE--
<?php

use function Async\delay;
use function Async\spawn;

register_shutdown_function(function () {
    echo "shutdown function\n";
    ob_flush();
});

ob_start(function ($buffer, $phase) {
    if (!($phase & PHP_OUTPUT_HANDLER_FINAL)) {
        return $buffer;
    }

    /* It never ends by itself. */
    spawn(function () {
        while (true) {
            delay(1);
        }
    });

    delay(5);
    eval('class Duplicate {} class Duplicate {}');
});

echo "body\n";

?>
--XLEAK--
Fatal error path leaks due to zend_bailout() longjmp skipping cleanup
--EXPECT--
body
shutdown function
