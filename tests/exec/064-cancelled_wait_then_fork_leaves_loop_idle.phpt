--TEST--
A forked child that holds a copy of the descriptor of a cancelled wait does not keep the parent busy
--EXTENSIONS--
pcntl
posix
--SKIPIF--
<?php
if (PHP_OS_FAMILY === "Windows") echo "skip Unix only";
?>
--FILE--
<?php

use function Async\spawn;
use function Async\await;
use function Async\delay;

function cpu_ms(): float
{
    $usage = getrusage();
    return ($usage['ru_utime.tv_sec'] + $usage['ru_stime.tv_sec']) * 1000
        + ($usage['ru_utime.tv_usec'] + $usage['ru_stime.tv_usec']) / 1000;
}

foreach (['proc_close', 'exec'] as $name) {
    $waiter = spawn(fn () => $name === 'exec' ? exec('sleep 0.2') : proc_close(proc_open(['sleep', '0.2'], [], $pipes)));
    delay(50);
    $waiter->cancel();
    try {
        await($waiter);
    } catch (Async\AsyncCancellation) {
    }

    $pid = pcntl_fork();
    if ($pid === 0) {
        // Busy, so that its copy of the loop does not run.
        for ($end = hrtime(true) + 10_000_000_000; hrtime(true) < $end;);
        posix_kill(getmypid(), SIGKILL);
    }

    delay(300);
    $start = cpu_ms();
    delay(400);
    echo "$name: ", cpu_ms() - $start < 200 ? "idle\n" : "busy\n";
    posix_kill($pid, SIGKILL);
    pcntl_waitpid($pid, $status);
}
?>
--EXPECT--
proc_close: idle
exec: idle
