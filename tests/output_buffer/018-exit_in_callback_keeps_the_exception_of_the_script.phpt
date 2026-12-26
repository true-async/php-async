--TEST--
Output Buffer: an exit() in a callback does not hide the exception that has ended the script
--FILE--
<?php

use function Async\suspend;

register_shutdown_function(static function (): void {
    echo "shutdown function\n";
});

suspend();
ob_start(static fn() => exit(6));
echo "text\n";
throw new Exception('of the script');
?>
--EXPECTF--
text

Fatal error: Uncaught Exception: of the script in %s:%d
Stack trace:
#0 {main}
  thrown in %s on line %d
shutdown function
