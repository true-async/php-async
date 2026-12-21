--TEST--
Dropping a process handle does not wait for its child while another coroutine is in proc_close()
--SKIPIF--
<?php
if (!function_exists("proc_open")) echo "skip proc_open() is not available";
if (getenv('TEST_PHP_EXECUTABLE') === false) echo "skip no php executable defined";
?>
--FILE--
<?php

use function Async\spawn;
use function Async\await_all;
use function Async\delay;

/* Only proc_close() waits for the child; a handle that is just released does not. */
$php = getenv('TEST_PHP_EXECUTABLE');
$closed = proc_open([$php, '-n', '-r', 'usleep(700000);'], [], $pipes);
$dropped = proc_open([$php, '-n', '-r', 'sleep(3);'], [], $pipes);

$closer = spawn(function () use (&$closed) {
    echo "proc_close: " . proc_close($closed) . "\n";
});

$dropper = spawn(function () use (&$dropped) {
    delay(50);
    $dropped = null;
    echo "handle dropped\n";
});

await_all([$closer, $dropper]);

?>
--EXPECT--
handle dropped
proc_close: 0
