--TEST--
A fatal error while another coroutine is in exec() ends the script at once
--SKIPIF--
<?php
if (PHP_OS_FAMILY === "Windows") echo "skip POSIX shell required";
?>
--FILE--
<?php

use function Async\spawn;
use function Async\delay;

$start = hrtime(true);
register_shutdown_function(function () use ($start) {
    delay(50);
    echo hrtime(true) - $start < 2e9 ? "ended at once\n" : "waited\n";
});

spawn(function () {
    exec('while :; do echo line; sleep 0.001; done', $output);
});
delay(30);
trigger_error('stop', E_USER_ERROR);
?>
--EXPECTF--
%AFatal error: stop in %s on line %d
ended at once
