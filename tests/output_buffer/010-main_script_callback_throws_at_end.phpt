--TEST--
Output Buffer: the output of the main script is kept when its callback throws at the end of the script
--FILE--
<?php

use function Async\delay;

register_shutdown_function(function () {
    echo "\nshutdown function\n";
});

ob_start(function ($buffer) {
    throw new Exception('from the callback');
});

delay(1);
echo 'body';

?>
--EXPECTF--
body
Fatal error: Uncaught Exception: from the callback in %s:%d
Stack trace:
#0 [internal function]: {closure:%s:%d}('body', %d)
#1 {main}
  thrown in %s on line %d

shutdown function
