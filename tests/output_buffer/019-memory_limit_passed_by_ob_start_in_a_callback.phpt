--TEST--
Output Buffer: ob_start() in a callback that passes memory_limit is one fatal error, and the buffer that runs is not freed under the callback
--INI--
memory_limit=64M
--FILE--
<?php

use function Async\delay;
use function Async\spawn;

register_shutdown_function(static function (): void {
    echo "shutdown function\n";
});

spawn(static function (): void {
    ob_start(static function (string $buffer): string {
        /* The chunk size is allocated at once. */
        ob_start(null, 70 * 1024 * 1024);

        return $buffer;
    });
    echo "text\n";
});
delay(3600000);
?>
--EXPECTF--
text

Fatal error: Allowed memory size of 67108864 bytes exhausted%s in %s on line %d
shutdown function
