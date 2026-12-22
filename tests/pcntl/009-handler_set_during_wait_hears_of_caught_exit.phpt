--TEST--
A SIGCHLD handler set during a wait hears of an exit that the reactor caught before the wait was cancelled
--EXTENSIONS--
pcntl
posix
--SKIPIF--
<?php
if (!function_exists("pcntl_waitid")) echo "skip pcntl_waitid() required";
?>
--FILE--
<?php

require __DIR__ . '/common.inc';

use function Async\spawn;
use function Async\await;
use function Async\delay;

pcntl_async_signals(true);

[$waited, $waited_pid] = start_child(['sleep', '60']);
[$other, $other_pid] = start_child(['sleep', '60']);
$calls = 0;

$waiter = spawn(fn () => pcntl_waitpid($waited_pid, $status));
delay(20);
pcntl_signal(SIGCHLD, function () use (&$calls) {
    $calls++;
});

// The thread is busy until the child has ended, so the reactor has not seen the signal yet.
posix_kill($other_pid, SIGKILL);
do {
    pcntl_waitid(P_PID, $other_pid, $info, WEXITED | WNOHANG | WNOWAIT);
} while (empty($info['pid']));

$waiter->cancel();
try {
    await($waiter);
} catch (Async\AsyncCancellation) {
}
delay(200);
echo $calls > 0 ? "handler called\n" : "handler not called\n";

// The reactor had to keep the signal for that. A new pcntl_signal() takes it back, with its siginfo.
$from = null;
pcntl_signal(SIGCHLD, function ($signo, $info) use (&$from) {
    $from = $info['pid'];
});
[$next, $next_pid] = start_child(['true']);
delay(200);
echo $from === $next_pid ? "handler got the pid\n" : "handler got " . var_export($from, true) . "\n";
pcntl_signal(SIGCHLD, SIG_DFL);

posix_kill($waited_pid, SIGKILL);
?>
--EXPECT--
handler called
handler got the pid
