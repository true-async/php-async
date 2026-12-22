--TEST--
A fatal error while another coroutine is in pcntl_waitpid() ends the script at once
--SKIPIF--
<?php
if (!function_exists("pcntl_waitpid")) echo "skip pcntl required";
?>
--FILE--
<?php

require __DIR__ . '/common.inc';

[$process, $pid] = start_child(['sleep', '3']);
$start = hrtime(true);
register_shutdown_function(function () use ($start) {
    echo hrtime(true) - $start < 1_500_000_000 ? "at once\n" : "waited\n";
});

Async\spawn(function () use ($pid) {
    pcntl_waitpid($pid, $status);
    echo "not reached\n";
});
Async\spawn(function () {
    Async\delay(50);
    trigger_error('fatal', E_USER_ERROR);
});
?>
--EXPECTF--
%AFatal error: fatal in %s on line %d
%Aat once
