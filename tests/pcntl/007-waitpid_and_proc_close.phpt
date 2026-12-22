--TEST--
pcntl_waitpid() and proc_close() wait for children side by side, and a stolen child ends proc_close()
--SKIPIF--
<?php
if (!function_exists("pcntl_waitpid")) echo "skip pcntl required";
?>
--FILE--
<?php

require __DIR__ . '/common.inc';

use function Async\spawn;
use function Async\await;
use function Async\delay;

// The same child: one of the two gets the status, the other learns that the child is gone.
[$process, $pid] = start_child(['sh', '-c', 'sleep 0.2; exit 8']);
$close = spawn(fn () => proc_close($process));
$wait = spawn(fn () => pcntl_waitpid($pid, $status));
$both = [await($close), await($wait)];
echo in_array($both, [[8, -1], [-1, $pid]], true) ? "one got it\n" : json_encode($both) . "\n";

// Another child, reaped by pcntl_waitpid(-1) before the reactor looks: proc_close() reports it as lost.
[$process, $pid] = start_child(['sh', '-c', 'sleep 0.2; exit 9']);
$close = spawn(fn () => proc_close($process));
$thief = spawn(function () use ($pid) {
    delay(50);
    // Block the thread past the exit, then reap before the reactor runs.
    $end = hrtime(true) + 400_000_000;
    while (hrtime(true) < $end);
    return pcntl_waitpid(-1, $status, WNOHANG) === $pid;
});
echo json_encode([await($thief), await($close)]), "\n";
?>
--EXPECT--
one got it
[true,-1]
