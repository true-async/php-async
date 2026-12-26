--TEST--
Memory limit in the script itself ends the coroutines, as any fatal error of the script does
--SKIPIF--
<?php
if (getenv('USE_ZEND_ALLOC') === '0') die('skip Zend MM disabled');
?>
--INI--
memory_limit=16M
--FILE--
<?php

use function Async\delay;
use function Async\spawn;
use function Async\suspend;

register_shutdown_function(static function (): void {
    echo "shutdown function\n";
});

spawn(static function (): void {
    for ($i = 0; $i < 3; $i++) {
        delay(10);
        echo "must not go on\n";
    }
});
suspend();
str_repeat('x', 20 * 1024 * 1024);
echo "must not go on\n";
?>
--EXPECTF--
Fatal error: Allowed memory size of 16777216 bytes exhausted%s in %s on line %d
shutdown function
