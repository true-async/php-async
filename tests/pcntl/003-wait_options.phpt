--TEST--
WNOHANG returns at once; WUNTRACED and WCONTINUED report a child in a suspended wait
--SKIPIF--
<?php
if (!function_exists("pcntl_waitpid")) echo "skip pcntl required";
if (!function_exists("posix_kill")) echo "skip posix required";
if (!function_exists("pcntl_wifcontinued")) echo "skip WCONTINUED required";
?>
--FILE--
<?php

require __DIR__ . '/common.inc';

if (!defined('WCONTINUED')) {
    define('WCONTINUED', 8);
}

[$process, $pid] = start_child(['sleep', '30']);

$start = hrtime(true);
var_dump(pcntl_waitpid($pid, $status, WNOHANG));
echo hrtime(true) - $start < 100_000_000 ? "at once\n" : "waited\n";

$signal = function (int $signal) use ($pid) {
    Async\spawn(function () use ($pid, $signal) {
        Async\delay(100);
        posix_kill($pid, $signal);
    });
};

$signal(SIGSTOP);
[$result, $ticks] = ticks_during(function () use ($pid) {
    return pcntl_waitpid($pid, $status, WUNTRACED) === $pid && pcntl_wifstopped($status)
        && pcntl_wstopsig($status) === SIGSTOP;
});
var_dump($result, $ticks >= 3);

$signal(SIGCONT);
[$result, $ticks] = ticks_during(function () use ($pid) {
    return pcntl_waitpid($pid, $status, WCONTINUED) === $pid && pcntl_wifcontinued($status);
});
var_dump($result, $ticks >= 3);

$signal(SIGKILL);
[$result, $ticks] = ticks_during(function () use ($pid) {
    return pcntl_waitpid($pid, $status) === $pid && pcntl_wifsignaled($status) && pcntl_wtermsig($status) === SIGKILL;
});
var_dump($result, $ticks >= 3);
?>
--EXPECT--
int(0)
at once
bool(true)
bool(true)
bool(true)
bool(true)
bool(true)
bool(true)
