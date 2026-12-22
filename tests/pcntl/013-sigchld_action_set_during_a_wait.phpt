--TEST--
A SIGCHLD handler or SIG_IGN set during a wait takes full effect after it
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

pcntl_async_signals(true);

function during_a_wait(Closure $set): void
{
    [$process, $pid] = start_child(['sleep', '0.2']);
    $waiter = spawn(fn () => proc_close($process));
    $setter = spawn(function () use ($set) {
        delay(50);
        $set();
    });
    await($waiter);
    await($setter);
}

/* A loaded machine may take long to run even "true": wait for the event, not for a fixed time. */
function wait_until(Closure $done): void
{
    for ($i = 0; $i < 1000 && !$done(); $i++) {
        delay(10);
    }
}

/* What a WNOHANG wait says once the child has ended: its pid, or -1 when the kernel kept no
 * status. 0: it still runs after 10 s. */
function status_of_ended_child(int $pid): int
{
    $result = 0;
    wait_until(function () use ($pid, &$result) {
        return ($result = pcntl_waitpid($pid, $status, WNOHANG)) !== 0;
    });
    return $result;
}

$from = null;
$handler = function ($signo, $info) use (&$from) {
    $from = $info['pid'];
};
during_a_wait(fn () => pcntl_signal(SIGCHLD, $handler));
[$process, $pid] = start_child(['true']);
wait_until(function () use (&$from, $pid) {
    return $from === $pid;
});
if ($from === $pid) {
    echo "handler got the pid\n";
} else {
    // 0: the child still runs; its pid: it has ended, but the handler did not get its pid.
    $state = pcntl_waitpid($pid, $status, WNOHANG);
    echo "handler got " . var_export($from, true) . ", child $pid: $state\n";
}
pcntl_waitpid($pid, $status);

pcntl_signal(SIGCHLD, SIG_DFL);
during_a_wait(fn () => pcntl_signal(SIGCHLD, SIG_IGN));
[$process, $pid] = start_child(['true']);
var_dump(status_of_ended_child($pid));
pcntl_signal(SIGCHLD, SIG_DFL);

// SIG_IGN, set while exec() runs too, outlives it. Elsewhere exec() uses kqueue, and libuv never
// reports the exit of a child whose status the kernel threw away.
$exec = spawn(fn () => PHP_OS_FAMILY === 'Linux' ? exec('sleep 0.4') : null);
during_a_wait(fn () => pcntl_signal(SIGCHLD, SIG_IGN));
await($exec);
[$process, $pid] = start_child(['true']);
var_dump(status_of_ended_child($pid));
pcntl_signal(SIGCHLD, SIG_DFL);

// exec() ends after another wait; a handler installed later survives the wait after it.
$exec = spawn(fn () => exec('sleep 0.3'));
$close = spawn(function () {
    delay(50);
    return proc_close(start_child(['sleep', '0.05'])[0]);
});
await($close);
await($exec);
$calls = 0;
pcntl_signal(SIGCHLD, function () use (&$calls) {
    $calls++;
});
proc_close(start_child(['sleep', '0.1'])[0]);
$calls = 0;
[$process, $pid] = start_child(['true']);
wait_until(function () use (&$calls) {
    return $calls > 0;
});
delay(200);
echo "handler calls: $calls\n";
?>
--EXPECT--
handler got the pid
int(-1)
int(-1)
handler calls: 1
