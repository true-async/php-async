--TEST--
A pcntl SIGCHLD handler gets its siginfo while pcntl_waitpid() is suspended; an ignored SIGCHLD ends the wait with ECHILD
--SKIPIF--
<?php
if (!function_exists("pcntl_waitpid")) echo "skip pcntl required";
if (!function_exists("posix_kill")) echo "skip posix required";
?>
--FILE--
<?php

require __DIR__ . '/common.inc';

pcntl_async_signals(true);
$from = null;
pcntl_signal(SIGCHLD, function ($signo, $info) use (&$from) {
    $from = $info['pid'] ?? null;
});

[$process, $pid] = start_child(['sh', '-c', 'sleep 0.2; exit 6']);
[$result] = ticks_during(fn () => pcntl_waitpid($pid, $status) === $pid && pcntl_wexitstatus($status) === 6);
var_dump($result, $from === $pid);

pcntl_signal(SIGCHLD, SIG_IGN);
[$process, $pid] = start_child(['sleep', '0.2']);
[$result, $ticks] = ticks_during(fn () => [pcntl_waitpid($pid, $status), pcntl_get_last_error() === PCNTL_ECHILD]);
echo json_encode($result), "\n";
var_dump($ticks >= 5);

// Called in a signal handler, which runs with every signal blocked: the wait must not suspend.
pcntl_signal(SIGUSR1, function () use (&$pid) {
    var_dump(pcntl_waitpid($pid, $status) === $pid);
});
pcntl_signal(SIGCHLD, SIG_DFL);
[$process, $pid] = start_child(['sleep', '0.1']);
Async\await(Async\spawn(fn () => posix_kill(getmypid(), SIGUSR1)));
?>
--EXPECT--
bool(true)
bool(true)
[-1,true]
bool(true)
bool(true)
