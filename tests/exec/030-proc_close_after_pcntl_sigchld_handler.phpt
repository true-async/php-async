--TEST--
proc_close() waits for a child after pcntl_signal(SIGCHLD) took over the reactor's SIGCHLD handler
--EXTENSIONS--
pcntl
posix
--SKIPIF--
<?php
if (PHP_OS_FAMILY === 'Windows') echo "skip Unix-only test";
?>
--FILE--
<?php

use function Async\spawn;
use function Async\await;
use function Async\delay;

// The first child runs until it is killed, so its wait is in progress when pcntl subscribes.
$process = proc_open(['sleep', '30'], [], $pipes);
$pid = proc_get_status($process)['pid'];

$first = spawn(function () use ($process) {
    echo "first: ", proc_close($process), "\n";
});

delay(10);
pcntl_signal(SIGCHLD, fn () => null);
posix_kill($pid, SIGKILL);
await($first);

$process = proc_open(['sleep', '0.1'], [], $pipes);
echo "second: ", proc_close($process), "\n";
?>
--EXPECT--
first: -9
second: 0
