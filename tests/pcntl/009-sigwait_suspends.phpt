--TEST--
pcntl_sigwaitinfo() and pcntl_sigtimedwait() suspend only their coroutine
--SKIPIF--
<?php
if (!function_exists("pcntl_sigtimedwait")) echo "skip pcntl_sigtimedwait() required";
?>
--FILE--
<?php

require __DIR__ . '/common.inc';

pcntl_sigprocmask(SIG_BLOCK, [SIGUSR1]);
$self = getmypid();

[$process, $pid] = start_child(['sh', '-c', "sleep 0.2; kill -USR1 $self"]);
[$result, $ticks] = ticks_during(function () {
    return pcntl_sigwaitinfo([SIGUSR1], $info) === SIGUSR1 && $info['signo'] === SIGUSR1 && $info['pid'] > 0;
});
var_dump($result, $ticks >= 5);

[$process, $pid] = start_child(['sh', '-c', "sleep 0.2; kill -USR1 $self"]);
[$result, $ticks] = ticks_during(fn () => pcntl_sigtimedwait([SIGUSR1], $info, 10) === SIGUSR1);
var_dump($result, $ticks >= 5);

$start = hrtime(true);
[$result, $ticks] = ticks_during(fn () => pcntl_sigtimedwait([SIGUSR1], $info, 0, 200_000_000));
$ms = (hrtime(true) - $start) / 1e6;
var_dump($result, $ticks >= 5, $ms >= 200 && $ms < 2000);
?>
--EXPECT--
bool(true)
bool(true)
bool(true)
bool(true)
bool(false)
bool(true)
bool(true)
