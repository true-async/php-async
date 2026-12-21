<?php

/* Starts a child that has no stdio in common with the test. */
function start_child(array $command): array
{
    $null = ['file', '/dev/null', 'w'];
    $process = proc_open($command, [0 => ['file', '/dev/null', 'r'], 1 => $null, 2 => $null], $pipes);

    return [$process, proc_get_status($process)['pid']];
}

/* Counts the 10 ms ticks another coroutine gets while $wait runs in its own. */
function ticks_during(Closure $wait): array
{
    $done = false;
    $waiter = Async\spawn(function () use ($wait, &$done) {
        try {
            return $wait();
        } finally {
            $done = true;
        }
    });
    $ticker = Async\spawn(function () use (&$done) {
        for ($ticks = 0; !$done; $ticks++) {
            Async\delay(10);
        }
        return $ticks;
    });

    return [Async\await($waiter), Async\await($ticker)];
}
