--TEST--
A handler installed without restart_syscalls interrupts pcntl_waitpid(); a restarting one does not
--SKIPIF--
<?php
if (!function_exists("pcntl_waitpid")) echo "skip pcntl required";
?>
--FILE--
<?php

require __DIR__ . '/common.inc';

pcntl_async_signals(true);
pcntl_signal(SIGUSR1, fn ($signo, $info) => print("restarting handler\n"));
pcntl_signal(SIGUSR2, fn ($signo, $info) => print("interrupting handler\n"), false);

$self = getmypid();
// Signals come from outside: no coroutine of this process has to run for them.
[$process, $pid] = start_child(['sh', '-c', "sleep 0.1; kill -USR1 $self; sleep 0.2; kill -USR2 $self; sleep 0.3; exit 5"]);

[$result, $ticks] = ticks_during(function () use ($pid) {
    $first = pcntl_waitpid($pid, $status);
    $error = pcntl_get_last_error();
    $second = pcntl_waitpid($pid, $status);
    return [$first, $error === PCNTL_EINTR, $second === $pid, pcntl_wexitstatus($status)];
});
echo json_encode($result), "\n";
echo $ticks >= 5 ? "others ran\n" : "others stood still: $ticks\n";
?>
--EXPECT--
restarting handler
interrupting handler
[-1,true,true,5]
others ran
