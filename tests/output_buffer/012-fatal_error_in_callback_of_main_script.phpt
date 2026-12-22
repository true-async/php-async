--TEST--
Output Buffer: a fatal error in the last callback of the main script ends the other coroutines
--FILE--
<?php

use function Async\delay;
use function Async\spawn;

register_shutdown_function(function () {
    echo "shutdown function\n";
});

ob_start(function ($buffer) {
    eval('class Duplicate {} class Duplicate {}');
});

/* It never ends by itself. */
spawn(function () {
    while (true) {
        delay(1);
    }
});

delay(5);
echo "body\n";

?>
--XLEAK--
Fatal error path leaks due to zend_bailout() longjmp skipping cleanup
--EXPECT--
shutdown function
