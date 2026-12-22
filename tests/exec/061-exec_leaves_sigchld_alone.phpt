--TEST--
exec() and proc_close() neither need SIGCHLD nor change what the script has set for it
--EXTENSIONS--
pcntl
posix
--SKIPIF--
<?php
if (PHP_OS_FAMILY !== 'Linux') echo "skip Linux only";
?>
--FILE--
<?php

use function Async\spawn;
use function Async\await;
use function Async\delay;

pcntl_async_signals(true);

function run(): string
{
    exec('sleep 0.05; exit 3', $output, $code);
    $process = proc_open(['sh', '-c', 'sleep 0.05; exit 4'], [], $pipes);
    return "$code " . proc_close($process);
}

pcntl_sigprocmask(SIG_BLOCK, [SIGCHLD]);
echo "blocked: ", run(), "\n";
echo "still pending: ", json_encode(pcntl_sigtimedwait([SIGCHLD], $info, 1) === SIGCHLD), "\n";
pcntl_sigprocmask(SIG_UNBLOCK, [SIGCHLD]);

$pids = [];
$handler = function ($signo, $info) use (&$pids) {
    $pids[] = $info['pid'];
};
pcntl_signal(SIGCHLD, $handler);
echo "handler: ", run(), "\n";
$pids = [];
$process = proc_open(['true'], [], $pipes);
$pid = proc_get_status($process)['pid'];
delay(100);
echo "handler kept: ", json_encode($pids === [$pid]), "\n";
proc_close($process);

pcntl_signal(SIGCHLD, SIG_DFL);
$running = spawn(run(...));
delay(20);
pcntl_signal(SIGCHLD, $handler);
echo "handler set during the command: ", await($running), "\n";

// The kernel throws the status away.
pcntl_signal(SIGCHLD, SIG_IGN);
echo "ignored: ", run(), "\n";
echo "ignored after it: ", json_encode(pcntl_signal_get_handler(SIGCHLD) === SIG_IGN), "\n";
$process = proc_open(['true'], [], $pipes);
$pid = proc_get_status($process)['pid'];
delay(100);
echo "no zombie: ", json_encode(!file_exists("/proc/$pid")), "\n";
?>
--EXPECT--
blocked: 3 4
still pending: true
handler: 3 4
handler kept: true
handler set during the command: 3 4
ignored: -1 -1
ignored after it: true
no zombie: true
